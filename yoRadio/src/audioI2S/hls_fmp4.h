#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Hls {
namespace Mp4 {
constexpr uint32_t tag(const char* p) {
    return uint32_t(uint8_t(p[0]))<<24 | uint32_t(uint8_t(p[1]))<<16 |
           uint32_t(uint8_t(p[2]))<<8 | uint8_t(p[3]);
}
struct Box {
    const uint8_t* data=nullptr;
    size_t size=0;
    uint32_t type=0;
    uint32_t word(size_t pos) const {
        return size>=4 && pos<=size-4 ? tag(reinterpret_cast<const char*>(data+pos)) : 0;
    }
    bool next(size_t& pos, Box& out) const {
        if(pos>size || size-pos<8)return false;
        uint64_t n=word(pos);
        size_t header=8;
        if(n==1){
            if(size-pos<16)return false;
            n=(uint64_t(word(pos+8))<<32)|word(pos+12);
            header=16;
        }
        if(!n)n=size-pos;
        if(n<header||n>size-pos)return false;
        out={data+pos+header,size_t(n)-header,word(pos+4)};
        pos+=size_t(n);
        return true;
    }
    Box child(uint32_t wanted,size_t start=0) const {
        Box out;
        while(next(start,out))if(out.type==wanted)return out;
        return {};
    }
};
struct Config {
    uint32_t track=0, defaultSize=0;
    uint8_t rate=0,channels=0;
    bool descriptor(Box box,unsigned depth=0) {
        if(depth>3)return false;
        size_t pos=0;
        while(pos<box.size){
            uint8_t type=box.data[pos++];
            size_t length=0;
            uint8_t byte=0;
            unsigned count=0;
            do {
                if(pos==box.size || count++==4)return false;
                byte=box.data[pos++];
                length=(length<<7)|(byte&127);
            }while(byte&128);
            if(length>box.size-pos)return false;
            Box value{box.data+pos,length};
            if(type==5 && length>=2){
                unsigned object=value.data[0]>>3;
                rate=((value.data[0]&7)<<1)|(value.data[1]>>7);
                channels=(value.data[1]>>3)&15;
                // ADTS cannot carry explicit SBR configuration. Implicit
                // SBR remains detectable by the existing AAC decoder.
                return object==2 && rate<13 && channels>=1 && channels<=2 &&
                       !(value.data[1]&7);
            }
            size_t skip=0;
            if(type==3 && length>=3){
                skip=3;
                const auto flags=value.data[2];
                if(flags&128)skip+=2;
                if(flags&64){if(skip>=length)return false;skip+=1+value.data[skip];}
                if(flags&32)skip+=2;
            }else if(type==4 && length>=13){
                if(value.data[0]!=0x40)return false;
                skip=13;
            }
            if(skip && skip<=length && descriptor({value.data+skip,length-skip},depth+1))return true;
            pos+=length;
        }
        return false;
    }
    bool init(Box file) {
        *this={};
        const Box moov=file.child(tag("moov"));
        size_t pos=0;
        Box trak;
        while(moov.next(pos,trak)){
            if(trak.type!=tag("trak"))continue;
            const auto mdia=trak.child(tag("mdia"));
            if(mdia.child(tag("hdlr")).word(8)!=tag("soun"))continue;
            const auto tkhd=trak.child(tag("tkhd"));
            const auto stsd=mdia.child(tag("minf")).child(tag("stbl")).child(tag("stsd"));
            const auto mp4a=stsd.child(tag("mp4a"),8);
            const auto esds=mp4a.child(tag("esds"),28);
            if(stsd.word(4)!=1 || mp4a.size<28 || mp4a.data[8] || mp4a.data[9] ||
               !tkhd.size || tkhd.data[0]>1 || esds.size<4 ||
               !descriptor({esds.data+4,esds.size-4}))continue;
            track=tkhd.word(tkhd.data[0]?20:12);
            if(track)break;
        }
        if(!track)return false;
        const auto mvex=moov.child(tag("mvex"));
        Box trex;
        pos=0;
        while(mvex.next(pos,trex)){
            if(trex.type!=tag("trex")||trex.word(4)!=track)continue;
            if(trex.word(8)!=1)return false;
            defaultSize=trex.word(16);
            break;
        }
        return true;
    }
    void adts(uint8_t* out,size_t payload) const {
        const size_t n=payload+7;
        out[0]=255;out[1]=0xf1;
        out[2]=0x40|(rate<<2)|(channels>>2);
        out[3]=((channels&3)<<6)|(n>>11);
        out[4]=(n>>3)&255;
        out[5]=((n&7)<<5)|31;
        out[6]=252;
    }
};
struct Sample {uint32_t offset,size;};
struct Fragment {
    static constexpr size_t LIMIT=4096, MAX_AAC=1600-7;
    Sample samples[LIMIT];
    size_t count=0,cursor=0;
    bool parse(Box file,const Config& config) {
        count=cursor=0;
        size_t pos=0;
        Box moof;
        while(pos<file.size){
            const size_t base=pos;
            if(!file.next(pos,moof))return false;
            if(moof.type!=tag("moof"))continue;
            size_t following=pos;
            Box mdat;
            while(file.next(following,mdat)&&mdat.type!=tag("mdat")) {
                if(mdat.type==tag("moof"))return false;
            }
            if(mdat.type!=tag("mdat"))return false;
            const size_t begin=mdat.data-file.data,end=begin+mdat.size;
            size_t child=0;
            Box traf;
            while(moof.next(child,traf)){
                if(traf.type!=tag("traf"))continue;
                const auto tfhd=traf.child(tag("tfhd"));
                if(tfhd.word(4)!=config.track)continue;
                if(traf.child(tag("senc")).data || traf.child(tag("saiz")).data || traf.child(tag("saio")).data)return false;
                const uint32_t flags=tfhd.word(0);
                if(flags&1)return false; // Explicit absolute base offsets are outside this profile.
                size_t field=8;
                if(flags&2){if(tfhd.word(field)!=1)return false;field+=4;}
                if(flags&8)field+=4;
                uint32_t defaultSize=config.defaultSize;
                if(flags&16){defaultSize=tfhd.word(field);field+=4;}
                if(flags&32)field+=4;
                if(field>tfhd.size)return false;
                size_t run=0,offset=0;
                Box trun;
                while(traf.next(run,trun)){
                    if(trun.type!=tag("trun"))continue;
                    const uint32_t f=trun.word(0),n=trun.word(4);
                    field=8;
                    if(trun.size<8 || n>LIMIT-count)return false;
                    if(f&1){
                        if(trun.size<12)return false;
                        const int64_t absolute=int64_t(base)+int32_t(trun.word(field));
                        if(absolute<0||uint64_t(absolute)>end)return false;
                        offset=size_t(absolute);
                        field+=4;
                    }
                    if(f&4)field+=4;
                    for(uint32_t i=0;i<n;++i){
                        if(f&0x100)field+=4;
                        uint32_t size=defaultSize;
                        if(f&0x200){size=trun.word(field);field+=4;}
                        if(f&0x400)field+=4;
                        if(f&0x800)field+=4;
                        if(field>trun.size||!size||size>MAX_AAC||offset<begin||
                           offset>end||size>end-offset)return false;
                        samples[count++]={uint32_t(offset),size};
                        offset+=size;
                    }
                }
            }
        }
        return count!=0;
    }
};
}
}
