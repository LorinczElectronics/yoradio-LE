#pragma once
#include <stdint.h>

// Display-task owned. Unsigned elapsed time remains valid across millis wrap.
class DisplayMenuTimeout {
public:
    static constexpr uint32_t IDLE_MS=10000;
    constexpr void touch(uint32_t now) {lastActivity_=now;armed_=true;}
    constexpr void cancel() {armed_=false;}
    constexpr bool due(uint32_t now, uint32_t idleMs=IDLE_MS) const {return armed_ && uint32_t(now-lastActivity_)>=idleMs;}
private:
    uint32_t lastActivity_=0;
    bool armed_=false;
};
