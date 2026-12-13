#ifndef timekeeper_h
#define timekeeper_h
#pragma once
#include <atomic>
#include <stdint.h>

struct timeval;
void _syncTask(void * pvParameters);

class TimeKeeper {
  public:
    volatile bool forceTimeSync;
    volatile bool busy;
  public:
    TimeKeeper();
    bool loop0();
    bool loop1();
    void timeTask();
    void requestSync();
    static void onTimeSync(struct timeval*);
    void waitAndReturnPlayer(uint8_t time_s);
    void cancelReturnPlayer();
    void waitAndDo(uint32_t time_s, void (*callback)());
  private:
    std::atomic<uint32_t> _returnPlayerTime{0};
    uint32_t _doAfterTime;
    uint32_t _doAfterDelay = 0;
    void (*_aftercallback)() = nullptr;
    void (*_watchdogcallback)();
    void _upRSSI();
    void _upSDPos();
    void _upClock();
    void _upScreensaver();
    void _returnPlayer();
    void _doAfterWait();
    void _doWatchDog();
    
};

extern TimeKeeper timekeeper;

#endif
