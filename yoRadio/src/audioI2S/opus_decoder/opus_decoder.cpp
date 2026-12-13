// Packet adapter for the locally bundled Xiph CELT / Skype SILK kernels.
// Ogg framing and comments are handled by Audio's shared incremental reader.
#include "opus_decoder.h"
#include "celt.h"
#include "silk.h"
#include "opus_packet.h"
namespace LEOpus {
extern silk_ptr_obj<silk_DecControlStruct_t> s_silk_DecControlStruct;
namespace {
struct State : FramePlan {
    uint8_t channels=0,index=0,previousMode=0;
    uint16_t skip=0,initialSkip=0;
    uint8_t* packet=nullptr;
    std::unique_ptr<int16_t[],PsramDeleter> pcm,hybrid;
    size_t pcmCapacity=0,hybridCapacity=0,available=0,cursor=0;
    float gain=1;
    bool silkReady=false;
};
State* state=nullptr;
void ensure(std::unique_ptr<int16_t[],PsramDeleter>& p,size_t& capacity,size_t n) {
    if(n>capacity){p.reset(static_cast<int16_t*>(allocate(n*sizeof(int16_t))));capacity=n;}
}
int decodeFrame(uint8_t* data,size_t bytes,int16_t* out) {
    State& s=*state;
    const unsigned config=s.toc>>3;
    const int mode=config>=16?3:(config>=12?2:1);
    const unsigned streamChannels=(s.toc&4)?2:1;
    const int endBand=config>=28?21:config>=24?19:config>=20?17:config>=16?13:config>=14?21:19;
    // The local CELT kernel has no PLC entry point. Empty / one-byte DTX
    // frames produce timed silence, rather than passing invalid entropy data.
    if(bytes<=1){memset(out,0,s.samples*s.channels*sizeof(int16_t));return s.samples;}
    if(s.previousMode!=mode) celt_decoder_ctl(OPUS_RESET_STATE);
    celt_decoder_ctl(10008,streamChannels);
    celt_decoder_ctl(10010,mode==2?17:0);
    celt_decoder_ctl(10012,endBand);
    ec_dec_init(data,bytes);
    if(mode==3) {
        int n=celt_decode_with_ec(out,s.samples);
        s.previousMode=mode;
        return n;
    }
    // Speech state is allocated only if a SILK or hybrid packet needs it.
    if(!s.silkReady){
        SILKDecoder_AllocateBuffers();SILKDecoder_ClearBuffers();silk_InitDecoder();s.silkReady=true;
    } else if(s.previousMode==3) silk_InitDecoder();
    const unsigned rate=mode==2?16000:config<4?8000:config<8?12000:16000;
    silk_setRawParams(streamChannels,s.channels,s.samples/48,rate,48000);
    s_silk_DecControlStruct->nChannelsInternal=streamChannels;
    s_silk_DecControlStruct->nChannelsAPI=s.channels;
    s_silk_DecControlStruct->API_sampleRate=48000;
    int16_t* silkOut=out;
    if(mode==2){ensure(s.hybrid,s.hybridCapacity,s.samples*s.channels);silkOut=s.hybrid.get();}
    int decoded=0;
    while(decoded<s.samples){
        int32_t n=0;
        const int ret=silk_Decode(0,decoded==0,silkOut+decoded*s.channels,&n);
        if(ret<0 || n<=0 || n>s.samples-decoded) return OPUS_ERR;
        decoded+=n;
    }
    if(mode==2){
        // Consume hybrid redundancy signalling before the shared CELT range
        // decode. Redundant transition audio is not used by this kernel port.
        if(ec_tell()+37<=8*bytes && ec_dec_bit_logp(12)) {
            ec_dec_bit_logp(1);
            const unsigned redundant=ec_dec_uint(256)+2;
            if(redundant>bytes || int((bytes-redundant)*8)<ec_tell()) return OPUS_ERR;
            s_ec.storage-=redundant;
        }
        const int ret=celt_decode_with_ec(out,s.samples);
        if(ret<0) return ret;
        for(unsigned i=0;i<s.samples*s.channels;++i){
            const int v=int(out[i])+silkOut[i];out[i]=v>32767?32767:v<-32768?-32768:v;
        }
    }
    s.previousMode=mode;
    return decoded;
}
}
void resetPacketDecoder(){
    CELTDecoder_FreeBuffers();SILKDecoder_FreeBuffers();
    if(state){state->~State();PsramDeleter{}(state);state=nullptr;}
}
int packetHeader(const uint8_t* p,size_t size){
    resetPacketDecoder();
    if(size<19 || memcmp(p,"OpusHead",8) || p[8]!=1 || p[9]<1 || p[9]>2 || p[18]!=0) return OPUS_ERR;
    try{
        state=new(allocate(sizeof(State))) State();
        state->channels=p[9];state->initialSkip=state->skip=p[10]|uint16_t(p[11])<<8;
        const int16_t gain=p[16]|uint16_t(p[17])<<8;
        state->gain=powf(10.0f,float(gain)/(20.0f*256));
        CELTDecoder_AllocateBuffers();CELTDecoder_ClearBuffer();
        if(celt_decoder_init(state->channels)<0){resetPacketDecoder();return OPUS_ERR;}
        celt_decoder_ctl(10016,0);
        return 0;
    }catch(const std::bad_alloc&){resetPacketDecoder();return OPUS_ERR;}
}
int beginPacket(uint8_t* p,size_t size){
    if(!state || !p || !size || size>65535 || pcmPending()) return OPUS_ERR;
    State& s=*state;
    if(parsePacket(p,size,s)<0) return OPUS_ERR;
    s.index=0;s.packet=p;s.available=s.cursor=0;
    return 0;
}
bool pcmPending(){return state && (state->index<state->count || state->cursor<state->available);}
int readPcm(int16_t* out,size_t capacity){
    if(!state || !out || !capacity) return OPUS_ERR;
    State& s=*state;
    try{
        while(s.cursor==s.available && s.index<s.count){
            ensure(s.pcm,s.pcmCapacity,s.samples*s.channels);
            int n=decodeFrame(s.packet+s.offsets[s.index],s.lengths[s.index],s.pcm.get());
            if(n!=s.samples) return OPUS_ERR;
            ++s.index;s.available=n;s.cursor=std::min<unsigned>(s.skip,n);s.skip-=s.cursor;
        }
        const size_t n=std::min(capacity,s.available-s.cursor);
        const int16_t* src=s.pcm.get()+s.cursor*s.channels;
        if(s.gain==1) memcpy(out,src,n*s.channels*sizeof(int16_t));
        else for(size_t i=0;i<n*s.channels;++i){float v=src[i]*s.gain;out[i]=v>32767?32767:v<-32768?-32768:int16_t(v);}
        s.cursor+=n;return n;
    }catch(const std::bad_alloc&){return OPUS_ERR;}
}
uint8_t channels(){return state?state->channels:0;}
uint16_t preSkip(){return state?state->initialSkip:0;}
uint32_t packetFrames(){return state?state->totalFrames:0;}
}
