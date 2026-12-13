#pragma once
#include <atomic>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Single socket producer / audio consumer. The whole object is PSRAM-owned.
// Strip the full ICY wire block (up to 4080 bytes); retain a display-sized line.
struct OggIcyMetadata {
    static constexpr size_t CAPTURE=512;
    const uint32_t interval;
    uint32_t audioLeft;
    uint16_t remaining=0,used=0;
    char capture[CAPTURE]{},pending[CAPTURE]{};
    std::atomic<bool> ready{false};
    explicit OggIcyMetadata(uint32_t metaint):interval(metaint),audioLeft(metaint){}
    void audioRead(size_t n) {audioLeft-=n;}
    void metadataByte(uint8_t byte) {
        if(!remaining) {
            remaining=uint16_t(byte)*16;used=0;
            if(!remaining) audioLeft=interval;
            return;
        }
        if(used<CAPTURE-1) capture[used++]=char(byte);
        if(--remaining) return;
        capture[used]=0;
        // Never overwrite a line that the audio task may still be copying.
        // A slow consumer may skip a metadata update, never audio bytes.
        if(capture[0] && !ready.load(std::memory_order_acquire)) {
            memcpy(pending,capture,used+1);
            ready.store(true,std::memory_order_release);
        }
        audioLeft=interval;
    }
    bool take(char* out,size_t capacity) {
        if(!out || !capacity || !ready.load(std::memory_order_acquire)) return false;
        const size_t length=strlen(pending);
        const size_t n=length<capacity-1?length:capacity-1;
        memcpy(out,pending,n);out[n]=0;
        ready.store(false,std::memory_order_release);
        return true;
    }
};
