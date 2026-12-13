#include "aac_decoder.h"
#include <esp_aac_dec.h>
#include <esp_heap_caps.h>
#include <esp32-hal-psram.h>
#include <limits.h>

namespace {
constexpr size_t pcmCapacity = 2048 * 2 * sizeof(int16_t);
constexpr uint32_t coreRates[] = {
    96000, 88200, 64000, 48000, 44100, 32000, 24000,
    22050, 16000, 12000, 11025, 8000, 7350
};

void* decoder = nullptr;
esp_aac_dec_cfg_t config = ESP_AAC_DEC_CONFIG_DEFAULT();
esp_audio_dec_info_t info{};
unsigned samples = 0;
unsigned bitrate = 0;
uint8_t mpegId = 0;
uint8_t profile = 1;
bool sbr = false;
bool parametricStereo = false;
bool appliedPs = false;

uint32_t allocationCaps(size_t bytes) {
    // Limit internal heap consumption to the decoder's small control allocations.
    return bytes >= 1024 && psramFound() ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
                                        : MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
}

bool openDecoder(const esp_aac_dec_cfg_t& requested) {
    auto settings = requested;
    void* next = nullptr;
    if(esp_aac_dec_open(&settings, sizeof(settings), &next) != ESP_AUDIO_ERR_OK)
        return false;
    AACDecoder_FreeBuffers();
    decoder = next;
    config = requested;
    return true;
}

bool adtsSync(const uint8_t* input) {
    return input[0] == 0xff && (input[1] & 0xf6) == 0xf0;
}
}

// The pinned decoder passes seven 32-bit Xtensa arguments to its PS synthesis
// routine. Observe that call and forward its arguments without inspecting them.
extern "C" void le_aac_ps_applied(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                  uintptr_t, uintptr_t, uintptr_t);
extern "C" void le_aac_observe_ps(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d,
                                  uintptr_t e, uintptr_t f, uintptr_t g) {
    appliedPs = true;
    le_aac_ps_applied(a, b, c, d, e, f, g);
}

extern "C" void* le_aac_malloc(size_t bytes) {
    return heap_caps_malloc(bytes, allocationCaps(bytes));
}

extern "C" void* le_aac_calloc(size_t count, size_t bytes) {
    if(bytes && count > SIZE_MAX / bytes) return nullptr;
    return heap_caps_calloc(count, bytes, allocationCaps(count * bytes));
}

extern "C" void* le_aac_realloc(void* ptr, size_t bytes) {
    return heap_caps_realloc(ptr, bytes, allocationCaps(bytes));
}

bool AACDecoder_AllocateBuffers() {
    if(decoder) return true;
    esp_aac_dec_cfg_t settings = ESP_AAC_DEC_CONFIG_DEFAULT();
    settings.aac_plus_enable = true;
    return openDecoder(settings);
}

void AACDecoder_FreeBuffers() {
    if(decoder) esp_aac_dec_close(decoder);
    decoder = nullptr;
    info = {};
    samples = bitrate = 0;
    sbr = parametricStereo = false;
}

bool AACDecoder_IsInit() { return decoder != nullptr; }

int AACFlushCodec() {
    info = {};
    samples = bitrate = 0;
    sbr = parametricStereo = false;
    return decoder && esp_aac_dec_reset(decoder) == ESP_AUDIO_ERR_OK
        ? ERR_AAC_NONE : ERR_AAC_INVALID_FRAME;
}

int AACFindSyncWord(uint8_t* input, int length) {
    for(int i = 0; i + 1 < length; ++i) {
        if(adtsSync(input + i)) return i;
    }
    return -1;
}

int AACSetRawBlockParams(int copyLast, int channels, int rate, int rawProfile) {
    if(copyLast && decoder && config.no_adts_header) return ERR_AAC_NONE;
    if(channels < 1 || channels > 2 || rate <= 0 || rawProfile != 1)
        return ERR_AAC_RAWBLOCK_PARAMS;
    if(decoder && config.no_adts_header && config.sample_rate == rate && config.channel == channels)
        return ERR_AAC_NONE;
    esp_aac_dec_cfg_t settings = ESP_AAC_DEC_CONFIG_DEFAULT();
    settings.sample_rate = rate;
    settings.channel = channels;
    settings.no_adts_header = true;
    settings.aac_plus_enable = true;
    return openDecoder(settings) ? ERR_AAC_NONE : ERR_AAC_OUT_OF_MEMORY;
}

int AACDecode(uint8_t* input, int* bytesLeft, short* output) {
    samples = 0;
    if(!decoder || !input || !bytesLeft || !output) return ERR_AAC_NULL_POINTER;
    if(*bytesLeft <= 0) return ERR_AAC_INDATA_UNDERFLOW;
    uint32_t length = *bytesLeft;
    uint32_t coreRate = config.sample_rate;
    unsigned coreChannels = config.channel;
    if(!config.no_adts_header) {
        if(length < 7) return ERR_AAC_INDATA_UNDERFLOW;
        if(!adtsSync(input)) return ERR_AAC_INVALID_ADTS_HEADER;
        const unsigned rateIndex = (input[2] >> 2) & 15;
        if(rateIndex >= sizeof(coreRates) / sizeof(*coreRates))
            return ERR_AAC_INVALID_ADTS_HEADER;
        coreRate = coreRates[rateIndex];
        coreChannels = ((input[2] & 1) << 2) | (input[3] >> 6);
        if(coreChannels > 2) return ERR_AAC_NCHANS_TOO_HIGH;
        const unsigned headerLength = input[1] & 1 ? 7 : 9;
        const unsigned frameLength = ((input[3] & 3) << 11) | (input[4] << 3) | (input[5] >> 5);
        if(frameLength <= headerLength) return ERR_AAC_INVALID_ADTS_HEADER;
        if(frameLength > length) return ERR_AAC_INDATA_UNDERFLOW;
        length = frameLength;
        mpegId = (input[1] >> 3) & 1;
        profile = input[2] >> 6;
    }
    esp_audio_dec_in_raw_t raw{};
    raw.buffer = input;
    raw.len = length;
    esp_audio_dec_out_frame_t frame{};
    frame.buffer = reinterpret_cast<uint8_t*>(output);
    frame.len = pcmCapacity;
    esp_audio_dec_info_t decoded{};
    appliedPs = false;
    const auto status = esp_aac_dec_decode(decoder, &raw, &frame, &decoded);
    if(status == ESP_AUDIO_ERR_MEM_LACK) return ERR_AAC_OUT_OF_MEMORY;
    if(config.no_adts_header && status == ESP_AUDIO_ERR_DATA_LACK)
        return ERR_AAC_INDATA_UNDERFLOW;
    if(raw.consumed > length) return ERR_AAC_INVALID_FRAME;
    if(!config.no_adts_header) *bytesLeft -= length;
    else *bytesLeft -= raw.consumed;
    if(status != ESP_AUDIO_ERR_OK) return ERR_AAC_INVALID_FRAME;
    if(!frame.decoded_size) return ERR_AAC_NONE;
    if(frame.decoded_size > pcmCapacity || !decoded.sample_rate ||
       decoded.channel < 1 || decoded.channel > 2 ||
       decoded.bits_per_sample != 16 || frame.decoded_size % (2 * decoded.channel))
        return ERR_AAC_INVALID_FRAME;
    samples = frame.decoded_size / sizeof(int16_t);
    info = decoded;
    parametricStereo = appliedPs && decoded.channel == 2;
    sbr = parametricStereo || decoded.sample_rate > coreRate || samples / decoded.channel > 1024;
    const unsigned consumed = config.no_adts_header ? raw.consumed : length;
    bitrate = uint64_t(consumed) * 8 * decoded.sample_rate * decoded.channel / samples;
    return ERR_AAC_NONE;
}

bool AACGetSBR() { return sbr; }
bool AACGetParametricStereo() { return parametricStereo; }
int AACGetSampRate() { return info.sample_rate; }
int AACGetChannels() { return info.channel; }
int AACGetBitsPerSample() { return 16; }
int AACGetID() { return mpegId; }
uint8_t AACGetProfile() { return profile; }
uint8_t AACGetFormat() { return config.no_adts_header ? AAC_FF_RAW : AAC_FF_ADTS; }
int AACGetOutputSamps() { return samples; }
int AACGetBitrate() { return bitrate; }
