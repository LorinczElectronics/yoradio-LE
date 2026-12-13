#include "options.h"
#include "neopixels.h"
#include "neopixel_color.h"
#include "config.h"
#include "netserver.h"
#include <atomic>
#include <new>
#include <cstring>
#include <esp_heap_caps.h>
#if NEOPIXEL_PIN!=255
#include <Adafruit_NeoPixel.h>
#include <driver/gpio.h>
#endif

namespace NeoPixels {
namespace {
constexpr uint32_t initial=NEOPIXEL_INITIAL_COLOR;
static_assert(initial<=NeoPixelColor::MASK,"NEOPIXEL_INITIAL_COLOR must be 0xRRGGBB");
static_assert(NEOPIXEL_COUNT>=1 && NEOPIXEL_COUNT<=1024,"NEOPIXEL_COUNT must be 1..1024");
static_assert(sizeof(NeoPixelColor::Record)==sizeof(config.store._unusedText1),"Reserved EEPROM record size changed");
static_assert(EEPROM_START+offsetof(config_t,_unusedText1)+sizeof(NeoPixelColor::Record)<=EEPROM_SIZE,"NeoPixel EEPROM record out of bounds");
enum Status : uint8_t {UNCONFIGURED,READY,INVALID_PIN,LOW_MEMORY,INIT_FAILED};
std::atomic<uint32_t> requested{initial},saved{UINT32_MAX},changedAt{0};
std::atomic<uint8_t> status{UNCONFIGURED};
std::atomic<bool> notify{false};
// One nibble per ring: 0..7 selects a pixel, bit 3 means all pixels lit.
std::atomic<uint8_t> rings{0x88};
std::atomic<uint8_t> ringTicks[2]{};
uint8_t appliedRings=0x88;
bool startup=false;
uint32_t startupAt=0;
uint32_t applied=UINT32_MAX,lastNotify=0,lastSaveAttempt=0;
#if NEOPIXEL_PIN!=255
Adafruit_NeoPixel* strip=nullptr;
#endif
const char* statusName(uint8_t value) {
    switch(value){case READY:return "ready";case INVALID_PIN:return "invalid-pin";
        case LOW_MEMORY:return "low-memory";case INIT_FAILED:return "init-failed";default:return "unconfigured";}
}
void publish(uint32_t color) {
    if(requested.exchange(color)==color)return;
    changedAt.store(millis());notify.store(true);
}
uint32_t outputColor(uint32_t color, bool dimmed = false) {
#if DSP_MODEL==DSP_SSD1322
    const uint32_t percent = config.neoPixelBrightness();
#else
    constexpr uint32_t percent = 100;
#endif
    const uint32_t divisor = dimmed ? 400 : 100;
    if (percent == divisor) return color;
    const auto scale = [percent, divisor](uint32_t value) {
        return (value * percent + divisor / 2) / divisor;
    };
    return (scale((color >> 16) & 0xFF) << 16) |
           (scale((color >> 8) & 0xFF) << 8) | scale(color & 0xFF);
}
void apply(uint32_t color, uint8_t ringState=0x88) {
#if NEOPIXEL_PIN!=255
    if(strip && status.load()==READY){
        strip->fill(color);
        for(unsigned ring=0;ring<2;++ring) {
            const unsigned selected=(ringState>>(ring*4))&15;
            if(selected<8)
                for(unsigned i=0;i<8 && ring*8+i<NEOPIXEL_COUNT;++i)
                    strip->setPixelColor(ring*8+i,i==selected?color:0);
        }
        strip->show();
    }
#endif
    applied=color;
    appliedRings=ringState;
}
}
void begin() {
    NeoPixelColor::Record record{};
    memcpy(&record,config.store._unusedText1,sizeof(record));
    const uint32_t color=NeoPixelColor::valid(record)?NeoPixelColor::decode(record):initial;
    requested.store(color);saved.store(NeoPixelColor::valid(record)?color:UINT32_MAX);
    changedAt.store(millis());
#if NEOPIXEL_PIN!=255
    if(!GPIO_IS_VALID_OUTPUT_GPIO(NEOPIXEL_PIN))status.store(INVALID_PIN);
    else {
        // Adafruit 1.15.6's IDF5 backend keeps up to 96 symbol bytes per RGB
        // LED in internal RAM. Keep a web/UI reserve before allocating it.
        size_t required=NEOPIXEL_COUNT*3u+4096u;
#if defined(ESP_ARDUINO_3)
        required+=NEOPIXEL_COUNT*96u;
#endif
        if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<required+32768u ||
            heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<required) status.store(LOW_MEMORY);
        else {
            strip=new(std::nothrow) Adafruit_NeoPixel(NEOPIXEL_COUNT,NEOPIXEL_PIN,NEOPIXEL_TYPE);
            if(!strip || !strip->getPixels() || !strip->begin()) {
                delete strip;strip=nullptr;status.store(INIT_FAILED);
            } else status.store(READY);
        }
    }
#endif
    startup=true;startupAt=millis();
    startupTick();notify.store(true);
}
void startupTick(){
    if(!startup)return;
    const unsigned step=((millis()-startupAt)/100)%8;
    const uint8_t state=NEOPIXEL_COUNT>=16 ? uint8_t(step|(step<<4)) : 0x88;
    const uint32_t color=outputColor(requested.load());
    if(color!=applied || state!=appliedRings)apply(color,state);
}
void endStartup(){
    if(!startup)return;
    startup=false;restoreRings();apply(outputColor(requested.load()));
}
bool setColorHex(const char* text) {
    uint32_t color=0;if(!NeoPixelColor::parse(text,color))return false;
    publish(color);return true;
}
void resetColor(){publish(initial);}
void rotateRing(bool left, bool forward) {
    const unsigned shift=left?0:4;
    if(NEOPIXEL_PIN==255 || NEOPIXEL_COUNT<(left?8:16))return;
    if((ringTicks[left?0:1].fetch_add(1)&1)==0)return;
    uint8_t previous=rings.load(),next;
    do {
        unsigned position=(previous>>shift)&15;
        position=position<8?(position+(forward?1:7))%8:(forward?0:7);
        next=(previous&~(15u<<shift))|(position<<shift);
    } while(!rings.compare_exchange_weak(previous,next));
}
void restoreRings(){
    ringTicks[0].store(0);ringTicks[1].store(0);
    rings.store(0x88);
}
void keepRing(bool left){
    // Leave the active ring untouched; restore the other ring and its tick counter.
    rings.fetch_or(left?0x80:0x08);
    ringTicks[left?1:0].store(0);
}
void loop(bool dimmed) {
    const uint32_t now=millis(),color=requested.load();
    const uint32_t output=outputColor(color,dimmed);
    const uint8_t ringState=rings.load();
    if(output!=applied || ringState!=appliedRings)apply(output,ringState);
    if(NeoPixelColor::saveDue(now,changedAt.load(),color,saved.load()) &&
        uint32_t(now-lastSaveAttempt)>=1000){
        lastSaveAttempt=now;
        if(requested.load()==color) {
            const auto record=NeoPixelColor::encode(color);
            const size_t address=config.getAddr(config.store._unusedText1);
            for(size_t i=0;i<sizeof(record);++i)EEPROM.write(address+i,record.bytes[i]);
            if(EEPROM.commit()) {
                memcpy(config.store._unusedText1,&record,sizeof(record));
                saved.store(color);notify.store(true);
            }
        }
    }
    if(uint32_t(now-lastNotify)>=100 && notify.exchange(false)) {
        netserver.requestOnChange(NEOPIXELS,0);lastNotify=now;
    }
}
void snapshot(char* output,size_t capacity) {
    const uint32_t color=requested.load();const uint8_t state=status.load();
    snprintf(output,capacity,
        "{\"neopixel\":{\"configured\":%s,\"ready\":%s,\"pin\":%u,\"count\":%u,\"color\":\"#%06lX\",\"initial\":\"#%06lX\",\"saved\":%s,\"status\":\"%s\"}}",
        NEOPIXEL_PIN!=255?"true":"false",state==READY?"true":"false",unsigned(NEOPIXEL_PIN),unsigned(NEOPIXEL_COUNT),
        static_cast<unsigned long>(color),static_cast<unsigned long>(initial),saved.load()==color?"true":"false",statusName(state));
}
}
