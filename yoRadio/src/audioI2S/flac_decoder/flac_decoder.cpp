/*
 * flac_decoder.cpp
 * Java source code from https://www.nayuki.io/page/simple-flac-implementation
 * adapted to ESP32
 *
 * Created on: Jul 03,2020
 * Updated on: Jul 03,2021
 *
 * Author: Wolle
 *
 *
 */
#include "flac_decoder.h"
#include "vector"
using namespace std;


FLACFrameHeader_t   *FLACFrameHeader;
FLACMetadataBlock_t *FLACMetadataBlock;
FLACsubFramesBuff_t *FLACsubFramesBuff;

vector<int32_t>coefs;
const uint16_t outBuffSize = 2048;
uint16_t m_blockSize=0;
uint16_t m_blockSizeLeft = 0;
uint16_t m_outputOffset = 0;
uint16_t m_validSamples = 0;
uint8_t  m_status = 0;
uint8_t* m_inptr;
int32_t  m_bytesAvail;
int32_t  m_bytesDecoded = 0;
float    m_compressionRatio = 0;
uint32_t m_rIndex=0;
uint64_t m_bitBuffer = 0;
uint8_t  m_bitBufferLen = 0;
bool     m_f_OggS_found = false;
bool     m_inputUnderflow = false;

//----------------------------------------------------------------------------------------------------------------------
//          FLAC INI SECTION
//----------------------------------------------------------------------------------------------------------------------
namespace {
bool ensureFlacSamples(uint16_t blockSize, uint8_t channels) {
    if (!FLACsubFramesBuff || !blockSize || blockSize > MAX_BLOCKSIZE ||
        !channels || channels > MAX_CHANNELS) return false;
    auto& buffer = *FLACsubFramesBuff;
    if (buffer.storage && buffer.blockCapacity >= blockSize &&
        buffer.channelCapacity >= channels) return true;
    // Grow only when necessary; no shrink/reallocation on every frame.
    const uint16_t blocks = buffer.blockCapacity > blockSize ? buffer.blockCapacity : blockSize;
    const uint8_t count = buffer.channelCapacity > channels ? buffer.channelCapacity : channels;
    const size_t elements = size_t(blocks) * count;
    int32_t* storage = static_cast<int32_t*>(psramFound() ?
        ps_calloc(elements, sizeof(int32_t)) : calloc(elements, sizeof(int32_t)));
    if (!storage) return false; // Keep the old allocation valid on failure.
    free(buffer.storage);
    buffer.storage = storage;
    buffer.blockCapacity = blocks;
    buffer.channelCapacity = count;
    buffer.samplesBuffer[0] = storage;
    buffer.samplesBuffer[1] = count == 2 ? storage + blocks : nullptr;
    return true;
}
}

bool FLACDecoder_AllocateBuffers(uint16_t blockSize, uint8_t channels){
    const bool psram = psramFound();
    if (!FLACFrameHeader)
        FLACFrameHeader = static_cast<FLACFrameHeader_t*>(psram ?
            ps_malloc(sizeof(FLACFrameHeader_t)) : malloc(sizeof(FLACFrameHeader_t)));
    if (!FLACMetadataBlock)
        FLACMetadataBlock = static_cast<FLACMetadataBlock_t*>(psram ?
            ps_malloc(sizeof(FLACMetadataBlock_t)) : malloc(sizeof(FLACMetadataBlock_t)));
    if (!FLACsubFramesBuff)
        FLACsubFramesBuff = static_cast<FLACsubFramesBuff_t*>(psram ?
            ps_calloc(1, sizeof(FLACsubFramesBuff_t)) : calloc(1, sizeof(FLACsubFramesBuff_t)));
    if (!FLACFrameHeader || !FLACMetadataBlock || !FLACsubFramesBuff ||
        ((blockSize || channels) && !ensureFlacSamples(blockSize, channels))) {
        FLACDecoder_FreeBuffers();
        return false;
    }
    FLACDecoder_ClearBuffer();
    return true;
}
//----------------------------------------------------------------------------------------------------------------------
void FLACDecoder_ClearBuffer(){
    if (FLACFrameHeader) memset(FLACFrameHeader, 0, sizeof(FLACFrameHeader_t));
    if (FLACMetadataBlock) memset(FLACMetadataBlock, 0, sizeof(FLACMetadataBlock_t));
    // Samples are fully reconstructed before use. Preserve allocation pointers
    // and avoid clearing a large working buffer on every decoder reset.
    m_status = DECODE_FRAME;
    m_outputOffset = m_validSamples = 0;
    m_inputUnderflow = false;
}
//----------------------------------------------------------------------------------------------------------------------
void FLACDecoder_FreeBuffers(){
    if (FLACsubFramesBuff) free(FLACsubFramesBuff->storage);
    free(FLACsubFramesBuff); FLACsubFramesBuff = nullptr;
    free(FLACFrameHeader); FLACFrameHeader = nullptr;
    free(FLACMetadataBlock); FLACMetadataBlock = nullptr;
}
//----------------------------------------------------------------------------------------------------------------------
//            B I T R E A D E R
//----------------------------------------------------------------------------------------------------------------------
uint32_t readUint(uint8_t nBits){
    while (m_bitBufferLen < nBits){
        if (m_bytesAvail <= 0) {
            m_inputUnderflow = true;
            return nBits < 32 ? ((uint32_t(1) << nBits) - 1) : UINT32_MAX;
        }
        uint8_t temp = *(m_inptr + m_rIndex);
        m_rIndex++;
        m_bytesAvail--;
        if(m_bytesAvail < 0) { (void)0; }
        m_bitBuffer = (m_bitBuffer << 8) | temp;
        m_bitBufferLen += 8;
    }
    m_bitBufferLen -= nBits;
    uint32_t result = m_bitBuffer >> m_bitBufferLen;
    if (nBits < 32)
        result &= (1u << nBits) - 1;
    return result;
}

int32_t readSignedInt(int nBits){
    if (!nBits) return 0; // Legal zero-width escaped residual; avoid shifts by 32.
    int32_t temp = readUint(nBits) << (32 - nBits);
    temp = temp >> (32 - nBits); // The C++ compiler uses the sign bit to fill vacated bit positions
    return temp;
}

int64_t readRiceSignedInt(uint8_t param){
    uint32_t quotient = 0;
    // readUint leaves at most seven bits. Count a whole unread prefix at once
    // with the CPU's leading-zero operation, rather than calling readUint(1)
    // for every unary zero. Only nonzero values are passed to clz.
    for (;;) {
        if (!m_bitBufferLen) {
            if (m_bytesAvail <= 0) { m_inputUnderflow = true; return 0; }
            m_bitBuffer = m_inptr[m_rIndex++];
            --m_bytesAvail;
            m_bitBufferLen = 8;
        }
        const uint32_t unread = uint32_t(m_bitBuffer) & ((1u << m_bitBufferLen) - 1);
        if (!unread) {
            quotient += m_bitBufferLen;
            m_bitBufferLen = 0;
            continue;
        }
        const uint8_t zeros = __builtin_clz(unread) - (32 - m_bitBufferLen);
        quotient += zeros;
        m_bitBufferLen -= zeros + 1; // Consume the zeros and terminating one.
        break;
    }
    // FLAC residuals are signed 32-bit values; keep the fold in unsigned
    // 32-bit arithmetic to avoid an expensive variable 64-bit shift.
    const uint32_t value = (quotient << param) | readUint(param);
    return int32_t((value >> 1) ^ (0u - (value & 1)));
}

void alignToByte() {
    m_bitBufferLen -= m_bitBufferLen % 8;
}
//----------------------------------------------------------------------------------------------------------------------
//              F L A C - D E C O D E R
//----------------------------------------------------------------------------------------------------------------------
void FLACSetRawBlockParams(uint8_t Chans, uint32_t SampRate, uint8_t BPS, uint32_t tsis, uint32_t AuDaLength){
    FLACMetadataBlock->numChannels = Chans;
    FLACMetadataBlock->sampleRate = SampRate;
    FLACMetadataBlock->bitsPerSample = BPS;
    FLACMetadataBlock->totalSamples = tsis;  // total samples in stream
    FLACMetadataBlock->audioDataLength = AuDaLength;
}
//----------------------------------------------------------------------------------------------------------------------
void FLACDecoderReset(){ // set var to default
    m_outputOffset = m_validSamples = 0;
    m_inputUnderflow = false;
    m_status = DECODE_FRAME;
    m_bitBuffer = 0;
    m_bitBufferLen = 0;
}
//----------------------------------------------------------------------------------------------------------------------
int FLACFindSyncWord(unsigned char *buf, int nBytes) {
    int i;

    /* find byte-aligned syncword - need 13 matching bits */
    for (i = 0; i < nBytes - 1; i++) {
        if ((buf[i + 0] & 0xFF) == 0xFF  && (buf[i + 1] & 0xF8) == 0xF8) {
            FLACDecoderReset();
            return i;
        }
    }
    return -1;
}
//----------------------------------------------------------------------------------------------------------------------
int FLACFindOggSyncWord(unsigned char *buf, int nBytes){
    int i;

    /* find byte-aligned syncword - need 13 matching bits */
    for (i = 0; i < nBytes - 1; i++) {
        if ((buf[i + 0] & 0xFF) == 0xFF  && (buf[i + 1] & 0xF8) == 0xF8) {
            FLACDecoderReset();
            return i;
        }
    }
    /* find byte-aligned OGG Magic - OggS */
    for (i = 0; i < nBytes - 1; i++) {
        if ((buf[i + 0] == 'O') && (buf[i + 1] == 'g') && (buf[i + 2] == 'g') && (buf[i + 3] == 'S')) {
            FLACDecoderReset();
            m_f_OggS_found = true;
            return i;
        }
    }
    return -1;
}
//----------------------------------------------------------------------------------------------------------------------
int FLACparseOggHeader(unsigned char *buf){
    uint8_t i = 0;
    uint8_t ssv = *(buf + i);                  // stream_structure_version
    (void)ssv;
    i++;
    uint8_t htf = *(buf + i);                  // header_type_flag
    (void)htf;
    i++;
    uint32_t tmp = 0;                         // absolute granule position
    for (int j = 0; j < 4; j++) {
        tmp += *(buf + j + i) << (4 -j - 1) * 8;
    }
    i += 4;
    uint64_t agp = (uint64_t) tmp << 32;
    for (int j = 0; j < 4; j++) {
        agp += *(buf + j + i) << (4 -j - 1) * 8;
    }
    i += 4;
    uint32_t ssnr = 0;                        // stream serial number
    for (int j = 0; j < 4; j++) {
        ssnr += *(buf + j + i) << (4 -j - 1) * 8;
    }
    i += 4;
    uint32_t psnr = 0;                        // page sequence no
    for (int j = 0; j < 4; j++) {
        psnr += *(buf + j + i) << (4 -j - 1) * 8;
    }
    i += 4;
    uint32_t pchk = 0;                        // page checksum
    for (int j = 0; j < 4; j++) {
        pchk += *(buf + j + i) << (4 -j - 1) * 8;
    }
    i += 4;
    uint8_t psegm = *(buf + i);
    i++;
    uint8_t psegmBuff[256];
    uint32_t pageLen = 0;
    for(uint8_t j = 0; j < psegm; j++){
        psegmBuff[j] = *(buf + i);
        pageLen += psegmBuff[j];
        i++;
    }
    return i;
}
//----------------------------------------------------------------------------------------------------------------------
static int8_t decodeFlac(uint8_t *inbuf, int *bytesLeft, int16_t *outbuf, int32_t *wide){

    if(m_f_OggS_found == true){
        m_f_OggS_found = false;
        *bytesLeft -= FLACparseOggHeader(inbuf);
        return ERR_FLAC_NONE;
    }

    if(m_status != OUT_SAMPLES){
        m_rIndex = 0;
        m_bytesAvail = (*bytesLeft);
        m_inptr = inbuf;
    }

    if(m_status == DECODE_FRAME){  // Read a ton of header fields, and ignore most of them

        if ((inbuf[0] == 'O') && (inbuf[1] == 'g') && (inbuf[2] == 'g') && (inbuf[3] == 'S')){
            *bytesLeft -= 4;
            m_f_OggS_found = true;
            return ERR_FLAC_NONE;
        }

        uint32_t temp = readUint(8);
        uint16_t sync = temp << 6 |readUint(6);
        if (sync != 0x3FFE){
            return ERR_FLAC_SYNC_CODE_NOT_FOUND;
        }

        readUint(1);
        FLACFrameHeader->blockingStrategy = readUint(1);
        FLACFrameHeader->blockSizeCode = readUint(4);
        FLACFrameHeader->sampleRateCode = readUint(4);
        FLACFrameHeader->chanAsgn = readUint(4);
        FLACFrameHeader->sampleSizeCode = readUint(3);

        if(!FLACMetadataBlock->numChannels){
            if(FLACFrameHeader->chanAsgn == 0) FLACMetadataBlock->numChannels = 1;
            if(FLACFrameHeader->chanAsgn == 1) FLACMetadataBlock->numChannels = 2;
            if(FLACFrameHeader->chanAsgn > 7)  FLACMetadataBlock->numChannels = 2;
        }
        if(FLACMetadataBlock->numChannels < 1 || FLACMetadataBlock->numChannels > MAX_CHANNELS)
            return ERR_FLAC_UNKNOWN_CHANNEL_ASSIGNMENT;
        if (FLACFrameHeader->chanAsgn >= 8 && FLACMetadataBlock->numChannels != 2)
            return ERR_FLAC_UNKNOWN_CHANNEL_ASSIGNMENT;

        constexpr uint8_t sampleDepths[] = {0, 8, 12, 0, 16, 20, 24};
        const uint8_t sampleSizeCode = FLACFrameHeader->sampleSizeCode;
        if(sampleSizeCode == 7) return ERR_FLAC_BITS_PER_SAMPLE_TOO_BIG;
        if(sampleSizeCode == 3) return ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN;
        const uint8_t streamDepth = FLACMetadataBlock->bitsPerSample;
        const uint8_t frameDepth = sampleDepths[sampleSizeCode];
        if(streamDepth > 24 || (!wide && (streamDepth > 16 || frameDepth > 16)))
            return ERR_FLAC_BITS_PER_SAMPLE_TOO_BIG;
        if(frameDepth && streamDepth && frameDepth != streamDepth)
            return ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN;
        if(!streamDepth) FLACMetadataBlock->bitsPerSample = frameDepth;
        if(FLACMetadataBlock->bitsPerSample < 8) return ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN;

        readUint(1);
        temp = (readUint(8) << 24);
        temp = ~temp;

        uint32_t shift = 0x80000000; // Number of leading zeros
        int8_t count = 0;
        for(int i=0; i<32; i++){
            if((temp & shift) == 0) {count++; shift >>= 1;}
            else break;
        }
        count--;
        for (int i = 0; i < count; i++) readUint(8);
        m_blockSize = 0;

        if (FLACFrameHeader->blockSizeCode == 1)
            m_blockSize = 192;
        else if (2 <= FLACFrameHeader->blockSizeCode && FLACFrameHeader->blockSizeCode <= 5)
            m_blockSize = 576 << (FLACFrameHeader->blockSizeCode - 2);
        else if (FLACFrameHeader->blockSizeCode == 6)
            m_blockSize = readUint(8) + 1;
        else if (FLACFrameHeader->blockSizeCode == 7)
            m_blockSize = readUint(16) + 1;
        else if (8 <= FLACFrameHeader->blockSizeCode && FLACFrameHeader->blockSizeCode <= 15)
            m_blockSize = 256 << (FLACFrameHeader->blockSizeCode - 8);
        else{
            return ERR_FLAC_RESERVED_BLOCKSIZE_UNSUPPORTED;
        }

        if(m_blockSize > 8192){
            return ERR_FLAC_BLOCKSIZE_TOO_BIG;
        }

        constexpr uint16_t standardRates[] = {8000, 16000, 22050, 24000, 32000, 44100, 48000};
        const uint8_t rateCode = FLACFrameHeader->sampleRateCode;
        uint32_t rate = FLACMetadataBlock->sampleRate;
        if(rateCode >= 4 && rateCode <= 10) rate = standardRates[rateCode - 4];
        else if(rateCode == 12) rate = readUint(8) * 1000U;
        else if(rateCode == 13) rate = readUint(16);
        else if(rateCode == 14) rate = readUint(16) * 10U;
        else if(rateCode != 0) return ERR_FLAC_SAMPLE_RATE_UNSUPPORTED;
        readUint(8);
        if (m_inputUnderflow) return ERR_FLAC_INPUT_UNDERFLOW;
        if(!FLACSampleRateSupported(rate) ||
           (FLACMetadataBlock->sampleRate && rate != FLACMetadataBlock->sampleRate))
            return ERR_FLAC_SAMPLE_RATE_UNSUPPORTED;
        FLACMetadataBlock->sampleRate = rate;
        if (!ensureFlacSamples(m_blockSize, FLACMetadataBlock->numChannels))
            return ERR_FLAC_ALLOCATION_FAILED;
        m_status = DECODE_SUBFRAMES;
        *bytesLeft = m_bytesAvail;
        m_blockSizeLeft = m_blockSize;

        return ERR_FLAC_NONE;
    }

    if(m_status == DECODE_SUBFRAMES){

        // Decode each channel's subframe, then skip footer
        int ret = decodeSubframes();
        if(ret != 0) return ret;
        if (m_inputUnderflow) return ERR_FLAC_INPUT_UNDERFLOW;
        m_status = OUT_SAMPLES;
    }

    if(m_status == OUT_SAMPLES){  // Write the decoded samples
        // blocksize can be much greater than outbuff, so we can't stuff all in once
        // therefore we need often more than one loop (split outputblock into pieces)
        uint16_t blockSize;
        if(m_blockSize < outBuffSize + m_outputOffset) blockSize = m_blockSize - m_outputOffset;
        else blockSize = outBuffSize;


        for (int i = 0; i < blockSize; i++) {
            for (int j = 0; j < FLACMetadataBlock->numChannels; j++) {
                int val = FLACsubFramesBuff->samplesBuffer[j][i + m_outputOffset];
                if(wide) {
                    if(val < -8388608 || val > 8388607) return ERR_FLAC_PREDICTION_OVERFLOW;
                    wide[i*FLACMetadataBlock->numChannels+j] = val;
                }
                else {
                    if (FLACMetadataBlock->bitsPerSample == 8) val += 128;
                    outbuf[i*FLACMetadataBlock->numChannels+j] = val;
                }
            }
        }

        m_validSamples = blockSize * FLACMetadataBlock->numChannels;
        m_outputOffset += blockSize;

        if(m_outputOffset != m_blockSize) return GIVE_NEXT_LOOP;
        m_outputOffset = 0;
        if(m_outputOffset > m_blockSize) { (void)0; }
    }

    alignToByte();
    readUint(16);
    if (m_inputUnderflow) return ERR_FLAC_INPUT_UNDERFLOW;
    m_bytesDecoded = *bytesLeft - m_bytesAvail;
//    log_i("m_bytesDecoded %i", m_bytesDecoded);
//    m_compressionRatio = (float)m_bytesDecoded / (float)m_blockSize * FLACMetadataBlock->numChannels * (16/8);
//    log_i("m_compressionRatio % f", m_compressionRatio);
    *bytesLeft = m_bytesAvail;
    m_status = DECODE_FRAME;
    return ERR_FLAC_NONE;
}
//----------------------------------------------------------------------------------------------------------------------
uint16_t FLACGetOutputSamps(){
    int vs = m_validSamples;
    m_validSamples=0;
    return vs;
}
//----------------------------------------------------------------------------------------------------------------------
uint64_t FLACGetTotoalSamplesInStream(){
    return FLACMetadataBlock->totalSamples;
}
//----------------------------------------------------------------------------------------------------------------------
uint8_t FLACGetBitsPerSample(){
    return FLACMetadataBlock->bitsPerSample;
}
//----------------------------------------------------------------------------------------------------------------------
uint8_t FLACGetChannels(){
    return FLACMetadataBlock->numChannels;
}
//----------------------------------------------------------------------------------------------------------------------
uint32_t FLACGetSampRate(){
    return FLACMetadataBlock->sampleRate;
}
//----------------------------------------------------------------------------------------------------------------------
uint32_t FLACGetBitRate(){
    if(FLACMetadataBlock->totalSamples){
        float BitsPerSamp = (float)FLACMetadataBlock->audioDataLength / (float)FLACMetadataBlock->totalSamples * 8;
        return ((uint32_t)BitsPerSamp * FLACMetadataBlock->sampleRate);
    }
    return 0;
}
//----------------------------------------------------------------------------------------------------------------------
uint32_t FLACGetAudioFileDuration() {
    if(FLACGetSampRate()){
        uint32_t afd = FLACGetTotoalSamplesInStream()/ FLACGetSampRate(); // AudioFileDuration
        return afd;
    }
    return 0;
}
//----------------------------------------------------------------------------------------------------------------------
int8_t decodeSubframes(){
    if(FLACFrameHeader->chanAsgn <= 7) {
        for (int ch = 0; ch < FLACMetadataBlock->numChannels; ch++) {
            const int8_t result = decodeSubframe(FLACMetadataBlock->bitsPerSample, ch);
            if (result) return result;
        }
    }
    else if (8 <= FLACFrameHeader->chanAsgn && FLACFrameHeader->chanAsgn <= 10) {
        int8_t result = decodeSubframe(FLACMetadataBlock->bitsPerSample + (FLACFrameHeader->chanAsgn == 9 ? 1 : 0), 0);
        if (result) return result;
        result = decodeSubframe(FLACMetadataBlock->bitsPerSample + (FLACFrameHeader->chanAsgn == 9 ? 0 : 1), 1);
        if (result) return result;
        if(FLACFrameHeader->chanAsgn == 8) {
            for (int i = 0; i < m_blockSize; i++)
                FLACsubFramesBuff->samplesBuffer[1][i] = (
                        FLACsubFramesBuff->samplesBuffer[0][i] -
                        FLACsubFramesBuff->samplesBuffer[1][i]);
        }
        else if (FLACFrameHeader->chanAsgn == 9) {
            for (int i = 0; i < m_blockSize; i++)
                FLACsubFramesBuff->samplesBuffer[0][i] += FLACsubFramesBuff->samplesBuffer[1][i];
        }
        else if (FLACFrameHeader->chanAsgn == 10) {
            for (int i = 0; i < m_blockSize; i++) {
                long side =  FLACsubFramesBuff->samplesBuffer[1][i];
                long right = FLACsubFramesBuff->samplesBuffer[0][i] - (side >> 1);
                FLACsubFramesBuff->samplesBuffer[1][i] = right;
                FLACsubFramesBuff->samplesBuffer[0][i] = right + side;
            }
        }
        else {
            return ERR_FLAC_UNKNOWN_CHANNEL_ASSIGNMENT;
        }
    }
    else{
        return ERR_FLAC_RESERVED_CHANNEL_ASSIGNMENT;
    }
    return ERR_FLAC_NONE;
}
//----------------------------------------------------------------------------------------------------------------------
int8_t decodeSubframe(uint8_t sampleDepth, uint8_t ch) {
    const uint8_t fullDepth=sampleDepth;
    int8_t ret = 0;
    readUint(1);
    uint8_t type = readUint(6);
    int shift = readUint(1);
    if (shift == 1) {
        while (readUint(1) == 0) {
            if(m_inputUnderflow || ++shift >= sampleDepth) return ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN;
        }
    }
    sampleDepth -= shift;
    if (!sampleDepth || sampleDepth > 25) return ERR_FLAG_BITS_PER_SAMPLE_UNKNOWN;

    if(type == 0){  // Constant coding
        int32_t s= readSignedInt(sampleDepth); // Side channels can require 17 bits.
        for(int i=0; i < m_blockSize; i++){
            FLACsubFramesBuff->samplesBuffer[ch][i] = s;
        }
    }
    else if (type == 1) {  // Verbatim coding
        for (int i = 0; i < m_blockSize; i++)
            FLACsubFramesBuff->samplesBuffer[ch][i] = readSignedInt(sampleDepth);
    }
    else if (8 <= type && type <= 12){
        ret = decodeFixedPredictionSubframe(type - 8, sampleDepth, ch);
        if(ret) return ret;
    }
    else if (32 <= type && type <= 63){
        ret = decodeLinearPredictiveCodingSubframe(type - 31, sampleDepth, ch);
        if(ret) return ret;
    }
    else{
        return ERR_FLAC_RESERVED_SUB_TYPE;
    }
    if(shift>0){
        for (int i = 0; i < m_blockSize; i++){
            const int64_t value=int64_t(FLACsubFramesBuff->samplesBuffer[ch][i]) * (int64_t(1)<<shift);
            if(value<INT32_MIN || value>INT32_MAX) return ERR_FLAC_PREDICTION_OVERFLOW;
            FLACsubFramesBuff->samplesBuffer[ch][i] = int32_t(value);
        }
    }
    if(fullDepth>17) {
        const int32_t limit=int32_t(1)<<(fullDepth-1);
        for(unsigned i=0;i<m_blockSize;++i) {
            const int32_t value=FLACsubFramesBuff->samplesBuffer[ch][i];
            if(value < -limit || value >= limit) return ERR_FLAC_PREDICTION_OVERFLOW;
        }
    }
    return ERR_FLAC_NONE;
}
//----------------------------------------------------------------------------------------------------------------------
int8_t decodeFixedPredictionSubframe(uint8_t predOrder, uint8_t sampleDepth, uint8_t ch) {
    if (predOrder > 4 || predOrder > m_blockSize) return ERR_FLAC_PREORDER_TOO_BIG;
    uint8_t ret = 0;
    for(uint8_t i = 0; i < predOrder; i++)
        FLACsubFramesBuff->samplesBuffer[ch][i] = readSignedInt(sampleDepth);
    ret = decodeResiduals(predOrder, ch);
    if(ret) return ret;
    coefs.clear();
    if(predOrder == 0) coefs.resize(0);
    if(predOrder == 1) coefs.push_back(1);  // FIXED_PREDICTION_COEFFICIENTS
    if(predOrder == 2){coefs.push_back(2); coefs.push_back(-1);}
    if(predOrder == 3){coefs.push_back(3); coefs.push_back(-3); coefs.push_back(1);}
    if(predOrder == 4){coefs.push_back(4); coefs.push_back(-6); coefs.push_back(4); coefs.push_back(-1);}
    if(predOrder > 4) return ERR_FLAC_PREORDER_TOO_BIG; // Error: preorder > 4"
    return restoreLinearPrediction(ch, 0, sampleDepth);
}
//----------------------------------------------------------------------------------------------------------------------
int8_t decodeLinearPredictiveCodingSubframe(int lpcOrder, int sampleDepth, uint8_t ch){
    if (lpcOrder < 1 || lpcOrder > 32 || lpcOrder > m_blockSize)
        return ERR_FLAC_PREORDER_TOO_BIG;
    int8_t ret = 0;
    for (int i = 0; i < lpcOrder; i++)
        FLACsubFramesBuff->samplesBuffer[ch][i] = readSignedInt(sampleDepth);
    int precision = readUint(4) + 1;
    int shift = readSignedInt(5);
    coefs.resize(lpcOrder);
    for (uint8_t i = 0; i < lpcOrder; i++)
        coefs[i] = readSignedInt(precision);
    ret = decodeResiduals(lpcOrder, ch);
    if(ret) return ret;
    return restoreLinearPrediction(ch, shift, sampleDepth);
}
//----------------------------------------------------------------------------------------------------------------------
int8_t decodeResiduals(uint8_t warmup, uint8_t ch) {

    int method = readUint(2);
    if (method >= 2)
        return ERR_FLAC_RESERVED_RESIDUAL_CODING; // Reserved residual coding method
    uint8_t paramBits = method == 0 ? 4 : 5;
    int escapeParam = (method == 0 ? 0xF : 0x1F);
    int partitionOrder = readUint(4);

    int numPartitions = 1 << partitionOrder;
    if (m_blockSize % numPartitions != 0)
        return ERR_FLAC_WRONG_RICE_PARTITION_NR; //Error: Block size not divisible by number of Rice partitions
    int partitionSize = m_blockSize/ numPartitions;
    if (partitionSize < warmup) return ERR_FLAC_WRONG_RICE_PARTITION_NR;

    for (int i = 0; i < numPartitions; i++) {
        int start = i * partitionSize + (i == 0 ? warmup : 0);
        int end = (i + 1) * partitionSize;

        int param = readUint(paramBits);
        if (param < escapeParam) {
            for (int j = start; j < end; j++){
                FLACsubFramesBuff->samplesBuffer[ch][j] = readRiceSignedInt(param);
            }
        } else {
            int numBits = readUint(5);
            for (int j = start; j < end; j++){
                FLACsubFramesBuff->samplesBuffer[ch][j] = readSignedInt(numBits);
            }
        }
    }
    return ERR_FLAC_NONE;
}
//----------------------------------------------------------------------------------------------------------------------
int8_t restoreLinearPrediction(uint8_t ch, int8_t shift, uint8_t sampleDepth) {
    const int order = coefs.size();
    const int32_t* coefficients = coefs.data();
    int32_t* samples = FLACsubFramesBuff->samplesBuffer[ch];
    if (!order) return ERR_FLAC_NONE;
    int64_t sumAbs = 0;
    for (int j = 0; j < order; ++j)
        sumAbs += coefficients[j] < 0 ? -int64_t(coefficients[j]) : int64_t(coefficients[j]);
    // One bound calculation per subframe, outside the per-sample hot loop.
    const bool fits32 = sampleDepth >= 1 && sampleDepth <= 25 && shift >= 0 &&
                        sumAbs <= (INT32_MAX >> (sampleDepth - 1));
    if (fits32) {
        for (int i = order; i < m_blockSize; ++i) {
            uint32_t sum = 0;
            const int32_t* past = samples + i - 1;
            for (int j = 0; j < order; ++j)
                sum += uint32_t(past[-j]) * uint32_t(coefficients[j]);
            // Unsigned intermediates avoid C++ signed-overflow assumptions.
            samples[i] = int32_t(uint32_t(samples[i]) + uint32_t(int32_t(sum) >> shift));
        }
    } else {
        for (int i = order; i < m_blockSize; ++i) {
            int64_t sum = 0;
            const int32_t* past = samples + i - 1;
            for (int j = 0; j < order; ++j)
                sum += int64_t(past[-j]) * coefficients[j];
            int64_t prediction;
            if (shift >= 0) prediction = sum >> shift;
            else {
                const int64_t scale = int64_t(1) << -shift;
                if (sum > INT64_MAX / scale || sum < INT64_MIN / scale)
                    return ERR_FLAC_PREDICTION_OVERFLOW;
                prediction = sum * scale;
            }
            if (prediction > int64_t(INT32_MAX) - samples[i] ||
                prediction < int64_t(INT32_MIN) - samples[i])
                return ERR_FLAC_PREDICTION_OVERFLOW;
            samples[i] = int32_t(prediction + samples[i]);
        }
    }
    return ERR_FLAC_NONE;
}
//----------------------------------------------------------------------------------------------------------------------

// Wide PCM stays signed and right aligned; Audio applies EQ and slot alignment.
int8_t FLACDecode(uint8_t* in,int* left,short* out){return decodeFlac(in,left,out,nullptr);}
int8_t FLACDecode24(uint8_t* in,int* left,int32_t* out){return decodeFlac(in,left,nullptr,out);}
