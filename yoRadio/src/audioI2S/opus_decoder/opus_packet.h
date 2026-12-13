#pragma once
#include <stddef.h>
#include <stdint.h>
namespace LEOpus {
struct FramePlan {
    uint8_t toc=0,count=0;
    uint16_t samples=0,offsets[48]{},lengths[48]{};
    uint32_t totalFrames=0;
};
constexpr bool frameLength(const uint8_t* p,size_t end,size_t& pos,size_t& value) {
    if(pos>=end) return false;
    value=p[pos++];
    if(value>=252){if(pos>=end) return false;value+=4*p[pos++];}
    return true;
}
// RFC 6716 section 3: all four packet packing codes, bounded to 120 ms.
constexpr int parsePacket(const uint8_t* p,size_t size,FramePlan& s) {
    // Caller supplies a readable buffer of size bytes.
    if(!size || size>65535) return -1;
    s.toc=p[0];s.count=1;
    const unsigned config=p[0]>>3;
    s.samples=config>=16?(120<<((p[0]>>3)&3)):config>=12?((p[0]&8)?960:480):((config&3)==3?2880:480<<(config&3));
    size_t pos=1,end=size,first=0;
    const unsigned code=p[0]&3;
    bool vbr=false;
    if(code==1) s.count=2;
    if(code==2){s.count=2;vbr=true;if(!frameLength(p,end,pos,first)) return -1;s.lengths[0]=first;}
    if(code==3){
        if(pos>=end) return -1;
        const unsigned control=p[pos++];s.count=control&63;vbr=control&128;
        if(!s.count || s.count>48) return -1;
        if(control&64){
            size_t padding=0;unsigned n=0;
            do{if(pos>=end) return -1;n=p[pos++];padding+=n==255?254:n;}while(n==255);
            if(padding>end-pos) return -1;end-=padding;
        }
        if(vbr) for(unsigned i=0;i+1<s.count;++i){size_t n=0;if(!frameLength(p,end,pos,n)) return -1;s.lengths[i]=n;}
    }
    if(unsigned(s.samples)*s.count>5760 || pos>end) return -1;
    if(!vbr){if((end-pos)%s.count) return -1;for(unsigned i=0;i<s.count;++i)s.lengths[i]=(end-pos)/s.count;}
    size_t payload=pos;
    for(unsigned i=0;i<s.count;++i){
        size_t n=vbr && i+1==s.count?end-payload:s.lengths[i];
        if(n>1275 || n>end-payload) return -1;
        s.offsets[i]=payload;s.lengths[i]=n;payload+=n;
    }
    if(payload!=end) return -1;
    s.totalFrames=unsigned(s.samples)*s.count;
    return 0;
}
}
