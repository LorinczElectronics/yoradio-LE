#include "options.h"
#include "rtcsupport.h"

#if RTCSUPPORTED
#include <Wire.h>
#include <Preferences.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

TwoWire RTCWire = TwoWire(0);
  
RTC rtc;
namespace {
SemaphoreHandle_t rtcMutex=nullptr;
class RtcGuard {
public:
  bool held;
  RtcGuard():held(rtcMutex && xSemaphoreTakeRecursive(rtcMutex,pdMS_TO_TICKS(30))==pdTRUE) {}
  ~RtcGuard() { if (held) xSemaphoreGiveRecursive(rtcMutex); }
};
bool readRegisters(uint8_t reg,uint8_t* data,uint8_t count) {
  RTCWire.beginTransmission(0x68);
  RTCWire.write(reg);
  if (RTCWire.endTransmission(false)!=0) return false;
  if (RTCWire.requestFrom(uint8_t(0x68),count)!=count) return false;
  for(uint8_t i=0;i<count;++i) data[i]=RTCWire.read();
  return true;
}
unsigned bcd(uint8_t value) { return (value>>4)*10+(value&15); }
bool validBcd(uint8_t value) { return (value>>4)<=9 && (value&15)<=9; }
}


bool RTC::init(){
    if (!rtcMutex) rtcMutex=xSemaphoreCreateRecursiveMutex();
    RtcGuard guard;
    if (!guard.held) return false;
	Preferences prefs;
    if (prefs.begin("le-rtc", true)) {
        _utcStorage = prefs.getBool("utc", false);
        prefs.end();
    }
    RTCWire.begin(RTC_SDA, RTC_SCL);
	return begin(&RTCWire);
}

bool RTC::isRunning(){
    RtcGuard guard;
    if (!guard.held) return false;
#if RTC_MODULE==DS3231
	return !lostPower();
#elif RTC_MODULE==DS1307
	return isrunning();
#endif
}

bool RTC::getTime(struct tm* tinfo){
    if (!tinfo) return false;
    RtcGuard guard;
    if (!guard.held || !isRunning()) return false;
    DateTime nowTm = now();
    if (!nowTm.isValid() || nowTm.year() < 2020) return false;
    if (_utcStorage) {
        const time_t epoch = nowTm.unixtime();
        return epoch >= 1577836800 && localtime_r(&epoch, tinfo) != nullptr;
    }
    tinfo->tm_isdst = -1; // Legacy RTC stores local time, not UTC.
    tinfo->tm_sec  = nowTm.second();
    tinfo->tm_min  = nowTm.minute();
    tinfo->tm_hour = nowTm.hour();
    tinfo->tm_wday = nowTm.dayOfTheWeek();
    tinfo->tm_mday = nowTm.day();
    tinfo->tm_mon  = nowTm.month() - 1;
    tinfo->tm_year = nowTm.year() - 1900;
    return true;
}

void RTC::setTime(struct tm* tinfo){
    RtcGuard guard;
    if (!guard.held) return;
    struct tm local = *tinfo;
    const time_t epoch = mktime(&local);
    if (epoch < 1577836800) return;
    const DateTime utc(static_cast<uint32_t>(epoch));
    if (_utcStorage) { adjust(utc); return; }
    // Migrate only after synchronized time is available. If NVS fails, retain
    // the legacy local-time representation so the next boot cannot misread it.
    Preferences prefs;
    if (prefs.begin("le-rtc", false)) {
        adjust(utc);
        _utcStorage = prefs.putBool("utc", true) == sizeof(bool);
        prefs.end();
    }
    if (!_utcStorage)
        adjust(DateTime(tinfo->tm_year + 1900, tinfo->tm_mon + 1,
                        tinfo->tm_mday, tinfo->tm_hour, tinfo->tm_min, tinfo->tm_sec));
}

void RTC::seedSystemClock(){
    RtcGuard guard;
    if (!guard.held || !isRunning()) return;
    // Do not replace time already obtained from NTP during network startup.
    if (time(nullptr) >= 1577836800) return;
    DateTime value = now();
    if (!value.isValid() || value.year() < 2020) return;
    time_t epoch;
    if (_utcStorage) {
        epoch = value.unixtime();
    } else {
        struct tm local = {};
        local.tm_year = value.year() - 1900;
        local.tm_mon = value.month() - 1;
        local.tm_mday = value.day();
        local.tm_hour = value.hour();
        local.tm_min = value.minute();
        local.tm_sec = value.second();
        local.tm_isdst = -1;
        epoch = mktime(&local);
    }
    struct timeval initial = {};
    initial.tv_sec = epoch;
    settimeofday(&initial, nullptr);
}

String RTC::diagnosticReport() {
    RtcGuard guard;
    if (!guard.held) return "RTC bus unavailable/busy; retry this page.\n";
    uint8_t raw[7];
    if (!readRegisters(0,raw,7)) return "I2C read at 0x68 failed (no complete 7-byte clock response).\n";
    String text="I2C 0x68: responding; 7 clock registers read\nRaw registers:";
    for (uint8_t v:raw) { char hex[4]; snprintf(hex,sizeof(hex)," %02X",v); text+=hex; }
    text+="\n";
    text+=_utcStorage ? "RTC storage: UTC (automatic DST safe)\n" : "RTC storage: legacy local time; awaiting first NTP synchronization\n";
#if RTC_MODULE==DS1307
    text+=String("Clock-halt bit: ")+((raw[0]&0x80)?"SET (oscillator stopped)":"clear (oscillator enabled)")+"\n";
#else
    uint8_t status=0;
    if (readRegisters(0x0f,&status,1))
      text+=String("Oscillator-stop flag: ")+((status&0x80)?"SET (time may be invalid)":"clear")+"\n";
    else text+="Could not read oscillator-stop status.\n";
#endif
    const uint8_t seconds=raw[0]&0x7f, minutes=raw[1]&0x7f;
    const bool hour12=raw[2]&0x40;
    const uint8_t hourBcd=raw[2]&(hour12?0x1f:0x3f);
    const uint8_t day=raw[4]&0x3f,month=raw[5]&0x1f;
    unsigned hour=bcd(hourBcd);
    bool valid=validBcd(seconds) && validBcd(minutes) && validBcd(hourBcd) &&
      validBcd(day) && validBcd(month) && validBcd(raw[6]);
    if (hour12) {
      valid=valid && hour>=1 && hour<=12;
      hour=(hour%12)+((raw[2]&0x20)?12:0);
    }
    unsigned year=2000+bcd(raw[6]);
#if RTC_MODULE==DS3231
    if (raw[5]&0x80) year+=100;
#endif
    valid=valid && bcd(seconds)<60 && bcd(minutes)<60 && hour<24 &&
      bcd(day)>=1 && bcd(day)<=31 && bcd(month)>=1 && bcd(month)<=12 && year<=2099;
    DateTime value(year,bcd(month),bcd(day),hour,bcd(minutes),bcd(seconds));
    valid=valid && value.isValid();
    // Installed RTClib writes weekday=0 and derives weekday from the date.
    if (raw[3]<1 || raw[3]>7)
      text+="Weekday register unused/outside 1..7; RTClib computes weekday from the calendar date.\n";
    char formatted[64];
    snprintf(formatted,sizeof(formatted),"RTC raw calendar: %04u-%02u-%02u %02u:%02u:%02u\n",
      year,bcd(month),bcd(day),hour,bcd(minutes),bcd(seconds));
    text+=formatted;
    if (valid && _utcStorage) {
        const time_t epoch = value.unixtime();
        struct tm local = {};
        localtime_r(&epoch, &local);
        if (strftime(formatted,sizeof(formatted),"RTC converted to local: %Y-%m-%d %H:%M:%S %Z\n",&local))
            text+=formatted;
    }
    text+=valid?"Calendar/register validation: valid\n":"Calendar/register validation: INVALID\n";
    text+="Refresh after several seconds to confirm the RTC time advances.\n";
    return text;
}

#endif
