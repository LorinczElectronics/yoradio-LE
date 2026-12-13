#include "options.h"
#include "Arduino.h"
#include <atomic>
#include "timekeeper.h"
#include "config.h"
#include "network.h"
#include "display.h"
#include "player.h"
#include "netserver.h"
#include "rtcsupport.h"
#include "../displays/dspcore.h"
#include "../displays/tools/l10n.h"
#include "../pluginsManager/pluginsManager.h"
#ifdef USE_NEXTION
#include "../displays/nextion.h"
#endif
#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

#define SYNC_STACK_SIZE       1024 * 4
#define SYNC_TASK_CORE        0
#define SYNC_TASK_PRIORITY    3

static uint32_t timeSyncIntervalMs() {
#if RTCSUPPORTED
  uint32_t hours = config.store.timeSyncIntervalRTC;
  if (hours < 1) hours = 1;
  if (hours > 168) hours = 168;
  return hours * 3600000UL;
#else
  uint32_t minutes = config.store.timeSyncInterval;
  if (minutes < 15) minutes = 15;
  if (minutes > 1440) minutes = 1440;
  return minutes * 60000UL;
#endif
}


namespace {
std::atomic<bool> ntpSynchronized{false}, ntpUpdatePending{false};
std::atomic<uint32_t> ntpRetryAt{0};
}
void TimeKeeper::onTimeSync(struct timeval*) {
  ntpSynchronized.store(true);
  ntpUpdatePending.store(true); // RTC writes happen in the sync task, never here.
}
TimeKeeper timekeeper;

void _syncTask(void *pvParameters) {
  if (timekeeper.forceTimeSync) timekeeper.timeTask();
  timekeeper.busy = false;
  vTaskDelete(NULL);
}

TimeKeeper::TimeKeeper(){
  busy          = false;
  forceTimeSync = true;
  _returnPlayerTime = _doAfterTime = 0;
}

void TimeKeeper::requestSync(){
  ntpRetryAt.store(0);
  forceTimeSync = true;
}

bool TimeKeeper::loop0(){ // core0 (display)
  if (network.status != CONNECTED && network.status != SDREADY) return true;
  uint32_t currentTime = millis();
  static uint32_t _last1s = 0;
  static uint32_t _last2s = 0;
  static uint32_t _last5s = 0;
  if (currentTime - _last1s >= 1000) { // 1sec
    _last1s = currentTime;
//#ifndef DUMMYDISPLAY
#if !defined(DUMMYDISPLAY) || defined(USE_NEXTION)
  #ifndef UPCLOCK_CORE1
    _upClock();
  #endif
#endif
  }
  if (currentTime - _last2s >= 2000) { // 2sec
    _last2s = currentTime;
    _upRSSI();
  }
  if (currentTime - _last5s >= 5000) { // 5sec
    _last5s = currentTime;
  }

  return true; // just in case
}

bool TimeKeeper::loop1(){ // core1 (player)
  if (ntpUpdatePending.exchange(false)) requestSync();
  uint32_t currentTime = millis();
  static uint32_t _last1s = 0;
  static uint32_t _last2s = 0;
  if (currentTime - _last1s >= 1000) { // 1sec
    pm.on_ticker();
    _last1s = currentTime;
//#ifndef DUMMYDISPLAY
#if !defined(DUMMYDISPLAY) || defined(USE_NEXTION)
  #ifdef UPCLOCK_CORE1
    _upClock();
  #endif
#endif
    _upScreensaver();
    _upSDPos();
    _returnPlayer();
    _doAfterWait();
  }
  if (currentTime - _last2s >= 2000) { // 2sec
    _last2s = currentTime;
  }

  //#ifdef DUMMYDISPLAY
  #if defined(DUMMYDISPLAY) && !defined(USE_NEXTION)
  return true;
  #endif
  // Synchronize the system clock.
  static uint32_t lastTimeTime = 0;
  if (currentTime - lastTimeTime >= timeSyncIntervalMs()) {
    lastTimeTime = currentTime;
    requestSync();
  }
  uint32_t retryAt = ntpRetryAt.load();
  if (!busy && forceTimeSync && network.status == CONNECTED &&
      (!retryAt || static_cast<int32_t>(currentTime - retryAt) >= 0)) {
    busy = true;
    //config.setTimeConf();
    if (xTaskCreatePinnedToCore(
      _syncTask,
      "syncTask",
      SYNC_STACK_SIZE,
      NULL,           // Params
      SYNC_TASK_PRIORITY,
      NULL,           // Descriptor
      SYNC_TASK_CORE
    )!=pdPASS) busy=false;
  }
  
  return true; // just in case
}

void TimeKeeper::waitAndReturnPlayer(uint8_t time_s){
  const uint32_t deadline=millis()+uint32_t(time_s)*1000;
  _returnPlayerTime.store(deadline?deadline:1,std::memory_order_release);
}
void TimeKeeper::cancelReturnPlayer(){
  _returnPlayerTime.store(0,std::memory_order_release);
}
void TimeKeeper::_returnPlayer(){
  uint32_t deadline=_returnPlayerTime.load(std::memory_order_acquire);
  if(deadline && int32_t(millis()-deadline)>=0 &&
      _returnPlayerTime.compare_exchange_strong(deadline,0,std::memory_order_acq_rel)) {
    display.putRequest(NEWMODE,PLAYER);
  }
}

void TimeKeeper::waitAndDo(uint32_t time_s, void (*callback)()){
  _doAfterTime = millis();
  _doAfterDelay = time_s*1000UL;
  _aftercallback = callback;
}
void TimeKeeper::_doAfterWait(){
  if(_aftercallback && uint32_t(millis()-_doAfterTime)>=_doAfterDelay){
    auto callback = _aftercallback;
    _aftercallback = nullptr;
    callback();
  }
}

void TimeKeeper::_upClock(){
  // Use UTC system time and apply TZ every tick, including across DST changes.
  // No network access, blocking wait or allocation is needed here.
  const time_t epoch = time(nullptr);
  bool haveTime = epoch >= 1577836800;
  if (haveTime) {
    localtime_r(&epoch, &network.timeinfo);
  } else {
#if RTCSUPPORTED
    if(config.isRTCFound()) haveTime = rtc.getTime(&network.timeinfo);
#endif
  }
  if(haveTime && display.ready()) display.putRequest(CLOCK);
}

void TimeKeeper::_upScreensaver(){
#ifndef DSP_LCD
  if(!display.ready()) return;
  if(config.store.screensaverEnabled && display.mode()==PLAYER && !player.isRunning()
#if DSP_MODEL==DSP_SSD1322
     && config.store.screensaverBlank
#endif
    ){
    config.screensaverTicks++;
    if(config.screensaverTicks > config.store.screensaverTimeout+SCREENSAVERSTARTUPDELAY){
      if(config.store.screensaverBlank){
        display.putRequest(NEWMODE, SCREENBLANK);
      }else{
        display.putRequest(NEWMODE, SCREENSAVER);
      }
      config.screensaverTicks=SCREENSAVERSTARTUPDELAY;
    }
  }
  if(config.store.screensaverPlayingEnabled && display.mode()==PLAYER && player.isRunning()){
    config.screensaverPlayingTicks++;
    if(config.screensaverPlayingTicks > config.store.screensaverPlayingTimeout*60+SCREENSAVERSTARTUPDELAY){
      if(config.store.screensaverPlayingBlank){
        display.putRequest(NEWMODE, SCREENBLANK);
      }else{
        display.putRequest(NEWMODE, SCREENSAVER);
      }
      config.screensaverPlayingTicks=SCREENSAVERSTARTUPDELAY;
    }
  }
#endif
}

void TimeKeeper::_upRSSI(){
  if(network.status == CONNECTED){
    netserver.setRSSI(WiFi.RSSI());
    netserver.requestOnChange(NRSSI, 0);
    if(display.ready()) display.putRequest(DSPRSSI, netserver.getRSSI());
  }
#ifdef USE_SD
  if(display.mode()!=SDCHANGE) player.sendCommand({PR_CHECKSD, 0});
#endif
#if DSP_MODEL!=DSP_SSD1322 || defined(USE_NEXTION)
  player.sendCommand({PR_VUTONUS, 0});
#endif
}

void TimeKeeper::_upSDPos(){
  if(player.isRunning() && config.getMode()==PM_SDCARD) netserver.requestOnChange(SDPOS, 0);
}

void TimeKeeper::timeTask(){
  config.waitConnection();
  struct tm synchronizedTime = {};
  if(getLocalTime(&synchronizedTime)){
    ntpRetryAt.store(0);
    forceTimeSync = false;
    network.timeinfo = synchronizedTime;
    display.putRequest(CLOCK, 1);
    #if RTCSUPPORTED
      if (config.isRTCFound() && ntpSynchronized.load()) rtc.setTime(&synchronizedTime);
    #endif
  }else{
    uint32_t retryAt = millis() + 60000UL;
    ntpRetryAt.store(retryAt ? retryAt : 1);
    forceTimeSync = true;
  }
}
