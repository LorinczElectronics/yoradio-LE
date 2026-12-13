#pragma once
#include <stdint.h>
#include <stddef.h>

namespace NeoPixelColor {
struct Record { uint8_t bytes[10]{}; };
constexpr uint32_t MASK=0xffffffu;
constexpr int hex(char c) {
    return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;
}
constexpr bool parse(const char* text,uint32_t& result) {
    if(!text)return false;
    if(*text=='#')++text;
    uint32_t value=0;
    for(unsigned i=0;i<6;++i){const int digit=hex(text[i]);if(digit<0)return false;value=(value<<4)|unsigned(digit);}
    if(text[6])return false;
    result=value;return true;
}
constexpr Record encode(uint32_t color) {
    Record r{};r.bytes[0]='N';r.bytes[1]='P';r.bytes[2]=1;
    r.bytes[3]=color>>16;r.bytes[4]=color>>8;r.bytes[5]=color;
    r.bytes[6]=uint8_t(0xa7^r.bytes[3]^r.bytes[4]^r.bytes[5]);r.bytes[7]=0x5c;
    return r;
}
constexpr bool valid(const Record& r) {
    return r.bytes[0]=='N' && r.bytes[1]=='P' && r.bytes[2]==1 &&
        r.bytes[6]==uint8_t(0xa7^r.bytes[3]^r.bytes[4]^r.bytes[5]) &&
        r.bytes[7]==0x5c && !r.bytes[8] && !r.bytes[9];
}
constexpr uint32_t decode(const Record& r) {
    return uint32_t(r.bytes[3])<<16|uint32_t(r.bytes[4])<<8|r.bytes[5];
}
constexpr bool saveDue(uint32_t now,uint32_t changed,uint32_t desired,uint32_t saved) {
    return desired!=saved && uint32_t(now-changed)>=1500;
}
static_assert(sizeof(Record)==10,"NeoPixel color record must fit its reserved EEPROM slot");
}
