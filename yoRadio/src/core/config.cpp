#include "audio_signal.h"
#include "equalizer.h"
#include "options.h"
#include "config.h"
#include <errno.h>
#include "display.h"
#include "player.h"
#include "network.h"
#include "netserver.h"
#include "controls.h"
#include "timekeeper.h"
#include "rtcsupport.h"
#include "../displays/tools/l10n.h"
#ifdef USE_SD
#include "sdmanager.h"
#endif
#ifdef USE_NEXTION
#include "../displays/nextion.h"
#endif
#include <cstddef>
#include <limits.h>
#if DSP_MODEL==DSP_SSD1322
#include <Preferences.h>
#ifndef SSD1322_MASTER_CURRENT
#define SSD1322_MASTER_CURRENT 0x0F
#endif
static_assert(SSD1322_MASTER_CURRENT >= 0 && SSD1322_MASTER_CURRENT <= 15,
              "SSD1322_MASTER_CURRENT must be in the range 0..15");
#endif
#include "esp_sntp.h"

#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

Config config;

void u8fix(char *src){
  if (!src) return;
  const size_t length = strlen(src);
  if (length && static_cast<uint8_t>(src[length - 1]) >= 0xC2)
    src[length - 1] = '\0';
}

bool Config::_isFSempty() {
  const char* reqiredFiles[] = {"dragpl.js.gz","ir.css.gz","irrecord.html.gz","ir.js.gz","logo.svg.gz","options.html.gz","player.html.gz","script.js.gz",
                                "style.css.gz","updform.html.gz","theme.css"};
  const uint8_t reqiredFilesSize = 11;
  char fullpath[28];
  if(SPIFFS.exists("/www/settings.html")) SPIFFS.remove("/www/settings.html");
  if(SPIFFS.exists("/www/update.html")) SPIFFS.remove("/www/update.html");
  if(SPIFFS.exists("/www/index.html")) SPIFFS.remove("/www/index.html");
  if(SPIFFS.exists("/www/ir.html")) SPIFFS.remove("/www/ir.html");
  if(SPIFFS.exists("/www/elogo.png")) SPIFFS.remove("/www/elogo.png");
  if(SPIFFS.exists("/www/elogo84.png")) SPIFFS.remove("/www/elogo84.png");
  for (uint8_t i=0; i<reqiredFilesSize; i++){
    sprintf(fullpath, "/www/%s", reqiredFiles[i]);
    if(!SPIFFS.exists(fullpath)) {
      return true;
    }
  }
  return false;
}

#if DSP_MODEL==DSP_SSD1322
#ifndef SSD1322_STANDBY_CLOCK_SECONDS
#define SSD1322_STANDBY_CLOCK_SECONDS 180
#endif
void Config::setStandbyClockSeconds(uint16_t seconds) {
  if(seconds == standbyClockSeconds()) return;
  Preferences prefs;
  if(prefs.begin("le-oled", false) && prefs.putUShort("standby-sec", seconds) == sizeof(seconds))
    _standbyClockSeconds.store(seconds);
}

void Config::setNeoPixelBrightness(uint8_t percent) {
  if(percent > 100 || percent == neoPixelBrightness()) return;
  Preferences prefs;
  if(prefs.begin("le-oled", false) && prefs.putUChar("led-percent", percent) == sizeof(percent))
    _neoPixelBrightness.store(percent);
}

void Config::setOledMasterCurrent(uint8_t current) {
  if(current > 15 || current == oledMasterCurrent()) return;
  Preferences prefs;
  if(prefs.begin("le-oled", false) && prefs.putUChar("master-current", current) == sizeof(current))
    _oledMasterCurrent.store(current);
}
#endif

void Config::init() {
#if DSP_MODEL==DSP_SSD1322
  _oledMasterCurrent.store(SSD1322_MASTER_CURRENT);
  _standbyClockSeconds.store(SSD1322_STANDBY_CLOCK_SECONDS);
  {
    Preferences prefs;
    if(prefs.begin("le-oled", true)) {
      const auto saved = prefs.getUChar("master-current", SSD1322_MASTER_CURRENT);
      if(saved <= 15) _oledMasterCurrent.store(saved);
      _standbyClockSeconds.store(prefs.getUShort("standby-sec", SSD1322_STANDBY_CLOCK_SECONDS));
      const uint8_t brightness = prefs.getUChar("led-percent", 100);
      if(brightness <= 100) _neoPixelBrightness.store(brightness);
    }
  }
#endif
  EEPROM.begin(EEPROM_SIZE);
  sdResumePos = 0;
  screensaverTicks = 0;
  screensaverPlayingTicks = 0;
  newConfigMode = 0;
  isScreensaver = false;
  memset(tmpBuf, 0, BUFLEN);
#if RTCSUPPORTED
  _rtcFound = false;
  if(rtc.init()){
    _rtcFound = true;
  }
#endif
  emptyFS = true;
#if IR_PIN!=255
    irindex=-1;
#endif
#if defined(SD_SPIPINS) || SD_HSPI
  #if !defined(SD_SPIPINS)
    SDSPI.begin();
  #else
    SDSPI.begin(SD_SPIPINS); // SCK, MISO, MOSI
  #endif
#endif
  eepromRead(EEPROM_START, store);
  if (store.config_set != 4262) {
    setDefaults();
  }
  if(store.version>CONFIG_VERSION) store.version=1;
  while(store.version!=CONFIG_VERSION) _setupVersion();
  store.play_mode = store.play_mode & 0b11;
  if(store.play_mode>1) store.play_mode=PM_WEB;
  _initHW();
  if (!SPIFFS.begin(true)) {
    return;
  }
  // Roman-only web typography: remove only the superseded bold webfont.
  // This also frees storage when an oversized previous upload filled SPIFFS.
  const char* oldBoldFont="/www/vitesco-bold.woff";
  if (SPIFFS.exists(oldBoldFont)) {
    SPIFFS.remove(oldBoldFont);
  }

  // Migrate the existing Roman font to its LE filename before caching assets.
  const char* oldRomanFont="/www/vitesco-roman.woff";
  const char* leRomanFont="/www/le-roman.woff";
  if (SPIFFS.exists(oldRomanFont)) {
    if (!SPIFFS.exists(leRomanFont)) {
      SPIFFS.rename(oldRomanFont, leRomanFont);
    } else {
      // A completed new upload makes the old duplicate unnecessary.
      File font=SPIFFS.open(leRomanFont, "r");
      const bool ready=font && font.size()>0;
      font.close();
      if (ready) SPIFFS.remove(oldRomanFont);
    }
  }

  emptyFS = _isFSempty();
  ssidsCount = 0;
  #ifdef USE_SD
  _SDplaylistFS = getMode()==PM_SDCARD?&sdman:(true?&SPIFFS:_SDplaylistFS);
  #else
  _SDplaylistFS = &SPIFFS;
  #endif
  _bootDone=false;
  setTimeConf();
}

void Config::_setupVersion(){
  uint16_t currentVersion = store.version;
  switch(currentVersion){
    case 1:
      saveValue(&store.screensaverEnabled, false);
      saveValue(&store.screensaverTimeout, (uint16_t)20);
      break;
    case 2:
      snprintf(tmpBuf, MDNS_LENGTH, "yoradio-%x", (unsigned int)getChipId());
      saveValue(store.mdnsname, tmpBuf, MDNS_LENGTH);
      saveValue(&store.skipPlaylistUpDown, false);
      break;
    case 3:
      saveValue(&store.screensaverBlank, false);
      saveValue(&store.screensaverPlayingEnabled, false);
      saveValue(&store.screensaverPlayingTimeout, (uint16_t)5);
      saveValue(&store.screensaverPlayingBlank, false);
      break;
    case 4:
      saveValue(&store.abuff, (uint16_t)(VS1053_CS==255?7:10));
      saveValue(&store.watchdog, true);
      saveValue(&store.timeSyncInterval, (uint16_t)60);    //min
      saveValue(&store.timeSyncIntervalRTC, (uint16_t)24); //hours
    default:
      break;
  }
  currentVersion++;
  saveValue(&store.version, currentVersion);
}

void Config::changeMode(int newmode){
#ifdef USE_SD
  bool pir = player.isRunning();
  if(SDC_CS==255) return;
  if(getMode()==PM_SDCARD) {
    sdResumePos = player.getFilePos();
  }
  if(network.status==SOFT_AP || display.mode()==LOST){
    saveValue(&store.play_mode, static_cast<uint8_t>(PM_SDCARD));
    delay(50);
    ESP.restart();
  }
  if(!sdman.ready && newmode!=PM_WEB) {
    if(!sdman.start()){
      netserver.requestOnChange(GETPLAYERMODE, 0);
      sdman.stop();
      return;
    }
  }
  if(newmode<0||newmode>MAX_PLAY_MODE){
    store.play_mode++;
    if(getMode() > MAX_PLAY_MODE) store.play_mode=0;
  }else{
    store.play_mode=(playMode_e)newmode;
  }
  saveValue(&store.play_mode, store.play_mode, true, true);
  _SDplaylistFS = getMode()==PM_SDCARD?&sdman:(true?&SPIFFS:_SDplaylistFS);
  if(getMode()==PM_SDCARD){
    if(pir) player.sendCommand({PR_STOP, 0});
    display.putRequest(NEWMODE, SDCHANGE);
    #ifdef NETSERVER_LOOP1
    while(display.mode()!=SDCHANGE)
      delay(10);
    #endif
    delay(50);
  }
  if(getMode()==PM_WEB) {
    if(network.status==SDREADY) ESP.restart();
    sdman.stop();
  }
  if(!_bootDone) return;
  initPlaylistMode();
  if (pir) player.sendCommand({PR_PLAY, getMode()==PM_WEB?store.lastStation:store.lastSdStation});
  netserver.resetQueue();
  //netserver.requestOnChange(GETPLAYERMODE, 0);
  netserver.requestOnChange(GETINDEX, 0);
  //netserver.requestOnChange(GETMODE, 0);
 // netserver.requestOnChange(CHANGEMODE, 0);
  display.resetQueue();
  display.putRequest(NEWMODE, PLAYER);
  display.putRequest(NEWSTATION);
#endif
}

void Config::initSDPlaylist(bool rescan) {
#ifdef USE_SD
  if (rescan || !sdman.exists(INDEX_SD_PATH) || !sdman.exists(PLAYLIST_SD_PATH)) {
    sdman.indexSDPlaylist();
    sdResumePos = 0; // A rebuilt index can point to a different track.
  }
#endif //#ifdef USE_SD
}

bool Config::spiffsCleanup(){
  bool ret = (SPIFFS.exists(PLAYLIST_SD_PATH)) || (SPIFFS.exists(INDEX_SD_PATH)) || (SPIFFS.exists(INDEX_PATH));
  if(SPIFFS.exists(PLAYLIST_SD_PATH)) SPIFFS.remove(PLAYLIST_SD_PATH);
  if(SPIFFS.exists(INDEX_SD_PATH)) SPIFFS.remove(INDEX_SD_PATH);
  if(SPIFFS.exists(INDEX_PATH)) SPIFFS.remove(INDEX_PATH);
  return ret;
}

void Config::waitConnection(){
#if I2S_DOUT==255
  return;
#endif
  while(!player.connproc) vTaskDelay(50);
  vTaskDelay(500);
}

char * Config::ipToStr(IPAddress ip){
  snprintf(ipBuf, 16, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
  return ipBuf;
}
bool Config::prepareForPlaying(uint16_t stationId){
  setDspOn(1);
  vuThreshold = 0;
  screensaverTicks=SCREENSAVERSTARTUPDELAY;
  screensaverPlayingTicks=SCREENSAVERSTARTUPDELAY;
  if(getMode()!=PM_SDCARD) {
    display.putRequest(PSTOP);
  }
  
  if(!loadStation(stationId)) return false;
  setTitle(getMode()==PM_WEB?LANG::const_PlConnect:"[next track]");
  station.bitrate=0;
  setBitrateFormat(BF_UNKNOWN);
  display.putRequest(DBITRATE);
  display.putRequest(NEWSTATION);
  display.putRequest(NEWMODE, PLAYER);
  netserver.requestOnChange(STATION, 0);
  netserver.requestOnChange(MODE, 0);
  netserver.loop();
  netserver.loop();
  if(store.smartstart!=2)
    setSmartStart(0);
  return true;
}
void Config::configPostPlaying(uint16_t stationId){
  if(getMode()==PM_SDCARD) {
    sdResumePos = 0;
    saveValue(&store.lastSdStation, stationId);
  }
  if(store.smartstart!=2) setSmartStart(1);
  netserver.requestOnChange(MODE, 0);
  //display.putRequest(NEWMODE, PLAYER);
  display.putRequest(PSTART);
}
void Config::initPlaylistMode(){
  uint16_t _lastStation = 0;
  uint16_t cs = playlistLength();
  #ifdef USE_SD
    if(getMode()==PM_SDCARD){
      if(!sdman.start()){
        store.play_mode=PM_WEB;
        changeMode(PM_WEB);
        _lastStation = store.lastStation;
      }else{
          initSDPlaylist(true);
          cs = playlistLength();
          _lastStation = store.lastSdStation;
          
          if(_lastStation>cs){
            _lastStation=cs ? 1 : 0;
          }
          if(_lastStation==0 && cs>0) {
            _lastStation = _randomStation();
          }
      }
    }else{
      _lastStation = store.lastStation;
    }
  #else //ifdef USE_SD
    store.play_mode=PM_WEB;
    _lastStation = store.lastStation;
  #endif
  if(getMode()==PM_WEB && !emptyFS) initPlaylist();
  if (_lastStation == 0 && cs > 0) {
    _lastStation = getMode()==PM_WEB?1:_randomStation();
  }
  lastStation(_lastStation);
  saveValue(&store.play_mode, store.play_mode, true, true);
  _bootDone = true;
  loadStation(_lastStation);
}

void Config::_initHW(){
  loadTheme();
  #if IR_PIN!=255
  eepromRead(EEPROM_START_IR, ircodes);
  if(ircodes.ir_set!=4224){
    ircodes.ir_set=4224;
    memset(ircodes.irVals, 0, sizeof(ircodes.irVals));
  }
  #endif
  #if BRIGHTNESS_PIN!=255
    pinMode(BRIGHTNESS_PIN, OUTPUT);
    setBrightness(false);
  #endif
}

uint16_t Config::color565(uint8_t r, uint8_t g, uint8_t b)
{
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

void Config::loadTheme(){
  theme.background    = color565(COLOR_BACKGROUND);
  theme.meta          = color565(COLOR_STATION_NAME);
  theme.metabg        = color565(COLOR_STATION_BG);
  theme.metafill      = color565(COLOR_STATION_FILL);
  theme.title1        = color565(COLOR_SNG_TITLE_1);
  theme.title2        = color565(COLOR_SNG_TITLE_2);
  theme.digit         = color565(COLOR_DIGITS);
  theme.div           = color565(COLOR_DIVIDER);
  theme.vumax         = color565(COLOR_VU_MAX);
  theme.vumin         = color565(COLOR_VU_MIN);
  theme.clock         = color565(COLOR_CLOCK);
  theme.clockbg       = color565(COLOR_CLOCK_BG);
  theme.seconds       = color565(COLOR_SECONDS);
  theme.dow           = color565(COLOR_DAY_OF_W);
  theme.date          = color565(COLOR_DATE);
  theme.heap          = color565(COLOR_HEAP);
  theme.buffer        = color565(COLOR_BUFFER);
  theme.ip            = color565(COLOR_IP);
  theme.vol           = color565(COLOR_VOLUME_VALUE);
  theme.rssi          = color565(COLOR_RSSI);
  theme.bitrate       = color565(COLOR_BITRATE);
  theme.volbarout     = color565(COLOR_VOLBAR_OUT);
  theme.volbarin      = color565(COLOR_VOLBAR_IN);
  theme.plcurrent     = color565(COLOR_PL_CURRENT);
  theme.plcurrentbg   = color565(COLOR_PL_CURRENT_BG);
  theme.plcurrentfill = color565(COLOR_PL_CURRENT_FILL);
  theme.playlist[0]   = color565(COLOR_PLAYLIST_0);
  theme.playlist[1]   = color565(COLOR_PLAYLIST_1);
  theme.playlist[2]   = color565(COLOR_PLAYLIST_2);
  theme.playlist[3]   = color565(COLOR_PLAYLIST_3);
  theme.playlist[4]   = color565(COLOR_PLAYLIST_4);
  #include "../displays/tools/tftinverttitle.h"
}

template <class T> int Config::eepromWrite(int ee, const T& value) {
  const uint8_t* p = (const uint8_t*)(const void*)&value;
  int i;
  for (i = 0; i < sizeof(value); i++)
    EEPROM.write(ee++, *p++);
  EEPROM.commit();
  return i;
}

template <class T> int Config::eepromRead(int ee, T& value) {
  uint8_t* p = (uint8_t*)(void*)&value;
  int i;;
  for (i = 0; i < sizeof(value); i++)
    *p++ = EEPROM.read(ee++);
  return i;
}

void Config::reset(){
  Equalizer::clearSaved();
  setDefaults();
  delay(500);
  ESP.restart();
}
void Config::enableScreensaver(bool val){
  saveValue(&store.screensaverEnabled, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setScreensaverTimeout(uint16_t val){
  val=constrain(val,5,65520);
  saveValue(&store.screensaverTimeout, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setScreensaverBlank(bool val){
  saveValue(&store.screensaverBlank, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setScreensaverPlayingEnabled(bool val){
  saveValue(&store.screensaverPlayingEnabled, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setScreensaverPlayingTimeout(uint16_t val){
  val=constrain(val,1,1080);
  config.saveValue(&config.store.screensaverPlayingTimeout, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setScreensaverPlayingBlank(bool val){
  saveValue(&store.screensaverPlayingBlank, val);
#ifndef DSP_LCD
  display.putRequest(NEWMODE, PLAYER);
#endif
}
void Config::setSntpOne(const char *val){
  if (!val || !val[0]) return;
  saveValue(store.sntp1, val, 35);
  setTimeConf();
  timekeeper.requestSync();
}
void Config::setSDpos(uint32_t val){
  if (getMode()==PM_SDCARD){
    sdResumePos = 0;
    if (val < player.sd_min) val = player.sd_min;
    if (player.sd_max > player.sd_min && val > player.sd_max) val = player.sd_max;
    if(!player.isRunning()){
      player.setResumeFilePos(val);
      player.sendCommand({PR_PLAY, config.store.lastSdStation});
    }else{
      player.setFilePos(val);
      netserver.requestOnChange(SDSEEKED, 0);
    }
  }
}
#if IR_PIN!=255
void Config::setIrBtn(int val){
  if (val < -1 || val >= IR_BUTTON_COUNT) return;
  irindex = val;
  netserver.irRecordEnable = (irindex >= 0);
  irchck = 0;
  netserver.irValsToWs();
  if (irindex < 0) saveIR();
}
#endif
void Config::resetSystem(const char *val, uint8_t clientId){
  if (strcmp(val, "system") == 0) {
#if DSP_MODEL==DSP_SSD1322
    {
      Preferences prefs;
      if(prefs.begin("le-oled", false)) {
        if(!prefs.isKey("master-current") || prefs.remove("master-current"))
          _oledMasterCurrent.store(SSD1322_MASTER_CURRENT);
        if(!prefs.isKey("standby-sec") || prefs.remove("standby-sec"))
          _standbyClockSeconds.store(SSD1322_STANDBY_CLOCK_SECONDS);
        if(!prefs.isKey("led-percent") || prefs.remove("led-percent"))
          _neoPixelBrightness.store(100);
      }
    }
#endif
    saveValue(&store.smartstart, (uint8_t)2, false);
    saveValue(&store.audioinfo, false, false);
    saveValue(&store.vumeter, false, false);
    saveValue(&store.softapdelay, (uint8_t)0, false);
    saveValue(&store.abuff, (uint16_t)(VS1053_CS==255?7:10), false);
    saveValue(&store.watchdog, true);
    snprintf(store.mdnsname, MDNS_LENGTH, "yoradio-%x", (unsigned int)getChipId());
    saveValue(store.mdnsname, store.mdnsname, MDNS_LENGTH, true, true);
    display.putRequest(NEWMODE, CLEAR); display.putRequest(NEWMODE, PLAYER);
    netserver.requestOnChange(GETSYSTEM, clientId);
    return;
  }
  if (strcmp(val, "screen") == 0) {
    saveValue(&store.flipscreen, false, false);
    display.flip();
    saveValue(&store.invertdisplay, false, false);
    display.invert();
    saveValue(&store.dspon, true, false);
    store.brightness = 100;
    setBrightness(false);
    saveValue(&store.contrast, (uint8_t)55, false);
    display.setContrast();
    saveValue(&store.numplaylist, false);
    saveValue(&store.screensaverEnabled, false);
    saveValue(&store.screensaverTimeout, (uint16_t)20);
    saveValue(&store.screensaverBlank, false);
    saveValue(&store.screensaverPlayingEnabled, false);
    saveValue(&store.screensaverPlayingTimeout, (uint16_t)5);
    saveValue(&store.screensaverPlayingBlank, false);
    display.putRequest(NEWMODE, CLEAR); display.putRequest(NEWMODE, PLAYER);
    netserver.requestOnChange(GETSCREEN, clientId);
    return;
  }
  if (strcmp(val, "timezone") == 0) {
    setTimezoneRule(nullptr);
    saveValue(&store.tzHour, (int8_t)2, false);
    saveValue(&store.tzMin, (int8_t)0, false);
    saveValue(store.sntp1, "pool.ntp.org", 35, false);
    saveValue(store.sntp2, "0.ru.pool.ntp.org", 35);
    saveValue(&store.timeSyncInterval, (uint16_t)60);
    saveValue(&store.timeSyncIntervalRTC, (uint16_t)24);
    setTimeConf();
    timekeeper.requestSync();
    netserver.requestOnChange(GETTIMEZONE, clientId);
    return;
  }
  if (strcmp(val, "controls") == 0) {
    saveValue(&store.fliptouch, false, false);
    saveValue(&store.dbgtouch, false, false);
    saveValue(&store.skipPlaylistUpDown, false);
    setIRTolerance(40);
    netserver.requestOnChange(GETCONTROLS, clientId);
    return;
  }
  if (strcmp(val, "1") == 0) {
    config.reset();
    return;
  }
}



void Config::setDefaults() {
  memset(store._unusedText1,0,sizeof(store._unusedText1)); // Invalidate saved NeoPixel color.
  store.config_set = 4262;
  store.version = CONFIG_VERSION;
  store.volume = 12;
  store.balance = 0;
  store.trebble = 0;
  store.middle = 0;
  store.bass = 0;
  store.lastStation = 0;
  store.countStation = 0;
  store.lastSSID = 0;
  store.audioinfo = false;
  store.smartstart = 2;
  store.tzHour = 2;
  store.tzMin = 0;
  store.timezoneOffset = 0;

  store.vumeter=false;
  store.softapdelay=0;
  store.flipscreen=false;
  store.invertdisplay=false;
  store.numplaylist=false;
  store.fliptouch=false;
  store.dbgtouch=false;
  store.dspon=true;
  store.brightness=100;
  store.contrast=55;
  strlcpy(store.sntp1,"pool.ntp.org", 35);
  strlcpy(store.sntp2,"1.ru.pool.ntp.org", 35);
  store._reserved = 0;
  store.lastSdStation = 0;
  store.sdsnuffle = false;
  store._reservedVolumeSteps = 0;
  store._reservedEncoderAcceleration = 0;
  store.play_mode = 0;
  store.irtlp = 35;
  store.btnpullup = true;
  store.btnlongpress = 200;
  store.btnclickticks = 300;
  store.btnpressticks = 500;
  store.encpullup = false;
  store.enchalf = false;
  store.enc2pullup = false;
  store.enc2half = false;
  store.forcemono = false;
  store.i2sinternal = false;
  store.rotate90 = false;
  store.screensaverEnabled = false;
  store.screensaverTimeout = 20;
  store.screensaverBlank = false;
  snprintf(store.mdnsname, MDNS_LENGTH, "yoradio-%x", (unsigned int)getChipId());
  store.skipPlaylistUpDown = false;
  store.screensaverPlayingEnabled = false;
  store.screensaverPlayingTimeout = 5;
  store.screensaverPlayingBlank = false;
  store.abuff = VS1053_CS==255?7:10;
  store.watchdog = true;
  store.timeSyncInterval = 60;    //min
  store.timeSyncIntervalRTC = 24; //hour
  eepromWrite(EEPROM_START, store);
}

void Config::setTimezone(int8_t tzh, int8_t tzm) {
  saveValue(&store.tzHour, tzh, false);
  saveValue(&store.tzMin, tzm);
}

void Config::setTimezoneOffset(uint16_t tzo) {
  saveValue(&store.timezoneOffset, tzo);
}

uint16_t Config::getTimezoneOffset() {
  return 0; // TODO
}

void Config::setSnuffle(bool sn){
  saveValue(&store.sdsnuffle, sn);
  if(store.sdsnuffle) player.next();
}

#if IR_PIN!=255
void Config::saveIR(){
  eepromWrite(EEPROM_START_IR, ircodes);
}
#endif

void Config::saveVolume(){
  saveValue(&store.volume, store.volume, true, true);
}

uint8_t Config::setVolume(uint8_t val) {
  store.volume = val;
#if DSP_MODEL!=DSP_DUMMY
  display.requestVolume();
#else
  display.putRequest(DRAWVOL);
#endif
  netserver.requestOnChange(VOLUME, 0);
  return store.volume;
}

void Config::setTone(int8_t bass, int8_t middle, int8_t trebble) {
  saveValue(&store.bass, AudioSignal::clampTone(bass), false);
  saveValue(&store.middle, AudioSignal::clampTone(middle), false);
  saveValue(&store.trebble, AudioSignal::clampTone(trebble));
#if I2S_DOUT!=255 || I2S_INTERNAL
  Equalizer::setLegacyTone(store.bass, store.middle, store.trebble);
#else
  player.setTone(store.bass, store.middle, store.trebble);
#endif
  netserver.requestOnChange(EQUALIZER, 0);
}

void Config::setSmartStart(uint8_t ss) {
  saveValue(&store.smartstart, ss);
}

void Config::setBalance(int8_t balance) {
  saveValue(&store.balance, static_cast<int8_t>(constrain(balance, -16, 16)));
  player.setBalance(store.balance);
  netserver.requestOnChange(BALANCE, 0);
}

uint8_t Config::setLastStation(uint16_t val) {
  lastStation(val);
  return store.lastStation;
}

uint8_t Config::setCountStation(uint16_t val) {
  saveValue(&store.countStation, val);
  return store.countStation;
}

uint8_t Config::setLastSSID(uint8_t val) {
  saveValue(&store.lastSSID, val);
  return store.lastSSID;
}

void Config::setTitle(const char* title) {
  vuThreshold = 0;
  memset(config.station.title, 0, BUFLEN);
  strlcpy(config.station.title, title ? title : "", BUFLEN);
  u8fix(config.station.title);
  netserver.requestOnChange(TITLE, 0);
  netserver.loop();
  display.putRequest(NEWTITLE);
}

void Config::setStation(const char* station) {
  memset(config.station.name, 0, BUFLEN);
  strlcpy(config.station.name, station ? station : "", BUFLEN);
  u8fix(config.station.name);
}

void Config::indexPlaylist() {
  File playlist = SPIFFS.open(PLAYLIST_PATH, "r");
  if (!playlist) {
    return;
  }
  int sOvol;
  File index = SPIFFS.open(INDEX_PATH, "w");
  while (playlist.available()) {
    uint32_t pos = playlist.position();
    if (parseCSV(playlist.readStringUntil('\n').c_str(), tmpBuf, tmpBuf2, sOvol)) {
      index.write((uint8_t *) &pos, 4);
    }
  }
  index.close();
  playlist.close();
}

void Config::initPlaylist() {
  //store.countStation = 0;
  if (!SPIFFS.exists(INDEX_PATH)) indexPlaylist();

  /*if (SPIFFS.exists(INDEX_PATH)) {
    File index = SPIFFS.open(INDEX_PATH, "r");
    store.countStation = index.size() / 4;
    index.close();
    saveValue(&store.countStation, store.countStation, true, true);
  }*/
}
uint16_t Config::playlistLength(){
  uint16_t out = 0;
  if (SDPLFS()->exists(REAL_INDEX)) {
    File index = SDPLFS()->open(REAL_INDEX, "r");
    out = index.size() / 4;
    index.close();
  }
  return out;
}
bool Config::loadStation(uint16_t ls) {
  int sOvol;
  uint16_t cs = playlistLength();
  if (cs == 0) {
    memset(station.url, 0, BUFLEN);
    memset(station.name, 0, BUFLEN);
    strncpy(station.name, "ёRadio", BUFLEN);
    station.ovol = 0;
    return false;
  }
  if (ls == 0 || ls > cs) {
    ls = 1;
  }
  File playlist = SDPLFS()->open(REAL_PLAYL, "r");
  File index = SDPLFS()->open(REAL_INDEX, "r");
  if (!playlist || !index) {
    if (playlist) playlist.close();
    if (index) index.close();
    memset(station.url, 0, BUFLEN);
    memset(station.name, 0, BUFLEN);
    station.ovol = 0;
    return false;
  }
  uint32_t pos = 0;
  if (!index.seek((ls - 1) * 4, SeekSet) ||
      index.readBytes((char *) &pos, sizeof(pos)) != sizeof(pos) ||
      pos >= playlist.size() || !playlist.seek(pos, SeekSet)) {
    index.close();
    playlist.close();
    memset(station.url, 0, BUFLEN);
    memset(station.name, 0, BUFLEN);
    station.ovol = 0;
    return false;
  }
  index.close();
  String line = playlist.readStringUntil('\n');
  playlist.close();
  if (!parseCSV(line.c_str(), tmpBuf, tmpBuf2, sOvol)) {
    memset(station.url, 0, BUFLEN);
    memset(station.name, 0, BUFLEN);
    station.ovol = 0;
    return false;
  }
  strlcpy(station.name, tmpBuf, BUFLEN);
  strlcpy(station.url, tmpBuf2, BUFLEN);
  station.ovol = sOvol;
  setLastStation(ls);
  return true;
}

char * Config::stationByNum(uint16_t num){
  memset(_stationBuf, 0, sizeof(_stationBuf));
  const uint16_t count = playlistLength();
  if (!num || num > count) return _stationBuf;
  File playlist = SDPLFS()->open(REAL_PLAYL, "r");
  File index = SDPLFS()->open(REAL_INDEX, "r");
  if (!playlist || !index) {
    if (playlist) playlist.close();
    if (index) index.close();
    return _stationBuf;
  }
  uint32_t pos = 0;
  if (!index.seek((num - 1) * 4, SeekSet) ||
      index.readBytes((char *) &pos, sizeof(pos)) != sizeof(pos) ||
      pos >= playlist.size() || !playlist.seek(pos, SeekSet)) {
    index.close();
    playlist.close();
    return _stationBuf;
  }
  index.close();
  String name = playlist.readStringUntil('\t');
  strlcpy(_stationBuf, name.c_str(), sizeof(_stationBuf));
  playlist.close();
  return _stationBuf;
}

void Config::escapeQuotes(const char* input, char* output, size_t maxLen) {
  size_t j = 0;
  for (size_t i = 0; input[i] != '\0' && j < maxLen - 1; ++i) {
    if (input[i] == '"' && j < maxLen - 2) {
      output[j++] = '\\';
      output[j++] = '"';
    } else {
      output[j++] = input[i];
    }
  }
  output[j] = '\0';
}

bool Config::parseCSV(const char* line, char* name, char* url, int &ovol) {
  if (!line || !name || !url) return false;
  const char* first = strchr(line, '\t');
  if (!first || first == line || size_t(first - line) >= BUFLEN) return false;
  const char* second = strchr(first + 1, '\t');
  if (!second || second == first + 1 || size_t(second - first - 1) >= BUFLEN || !second[1]) return false;
  memcpy(name, line, first - line);
  name[first - line] = '\0';
  memcpy(url, first + 1, second - first - 1);
  url[second - first - 1] = '\0';
  char* end=nullptr;
  errno=0;
  const long parsedVolume=strtol(second+1,&end,10);
  if(end==second+1 || errno==ERANGE || parsedVolume<INT_MIN || parsedVolume>INT_MAX) return false;
  while(*end==' ' || *end=='\t' || *end=='\r' || *end=='\n') ++end;
  if(*end) return false;
  ovol=static_cast<int>(parsedVolume);
  return true;
}

bool Config::parseJSON(const char* line, char* name, size_t nameSize, char* url, size_t urlSize, int &ovol) {
  if (!line || !name || !url || !nameSize || !urlSize) return false;
  const char* cursor = line;
  auto readValue = [&cursor](char* out, size_t capacity, bool last=false) {
    const char* field = strstr(cursor, "\":\"");
    if (!field) return false;
    const char* start = field + 3;
    const char* end = strstr(start, last ? "\"}" : "\",\"");
    if (!end) return false;
    const size_t length = end - start;
    if (length >= capacity) return false;
    memcpy(out, start, length);
    out[length] = '\0';
    cursor = last ? end + 2 : end + 3;
    return true;
  };

  char host[BUFLEN], file[BUFLEN], portText[8], volumeText[8], fullHost[BUFLEN];
  if (!readValue(name, nameSize) || !name[0] ||
      !readValue(host, sizeof(host)) || !host[0] ||
      !readValue(file, sizeof(file)) ||
      !readValue(portText, sizeof(portText)) ||
      !readValue(volumeText, sizeof(volumeText), true)) return false;

  if (strncmp(host, "http://", 7) && strncmp(host, "https://", 8)) {
    const int n = snprintf(fullHost, sizeof(fullHost), "http://%s", host);
    if (n < 0 || static_cast<size_t>(n) >= sizeof(fullHost)) return false;
  } else if (strlcpy(fullHost, host, sizeof(fullHost)) >= sizeof(fullHost)) return false;

  long port = 0, parsedVolume = 0;
  if (portText[0]) {
    char* end = nullptr;
    port = strtol(portText, &end, 10);
    if (end == portText || *end || port < 0 || port > 65535) return false;
  }
  if (volumeText[0]) {
    char* end = nullptr;
    parsedVolume = strtol(volumeText, &end, 10);
    if (end == volumeText || *end || parsedVolume < INT_MIN || parsedVolume > INT_MAX) return false;
  }

  const int written = port > 0
    ? snprintf(url, urlSize, "%s:%ld%s", fullHost, port, file)
    : snprintf(url, urlSize, "%s%s", fullHost, file);
  if (written < 0 || static_cast<size_t>(written) >= urlSize) return false;
  ovol = static_cast<int>(parsedVolume);
  return true;
}

bool Config::parseWsCommand(const char* line, char* cmd, char* val, uint8_t cSize) {
  if (!line || !cmd || !val || !cSize) return false;
  cmd[0]=val[0]='\0';
  const char* separator=strchr(line,'=');
  if (!separator) return false;
  const size_t commandLength=separator-line;
  const size_t valueLength=strlen(separator+1);
  if (!commandLength || commandLength>=cSize || valueLength>=cSize) return false;
  memcpy(cmd,line,commandLength); cmd[commandLength]='\0';
  memcpy(val,separator+1,valueLength+1);
  return true;
}

bool Config::parseSsid(const char* line, char* ssid, size_t ssidSize, char* pass, size_t passSize) {
  if (!line || !ssid || !pass || !ssidSize || !passSize) return false;
  size_t lineLen = strlen(line);
  while (lineLen && line[lineLen - 1] == '\r') --lineLen;
  const char* separator = static_cast<const char*>(memchr(line, '\t', lineLen));
  if (!separator) return false;
  const size_t ssidLen = separator - line;
  const size_t passLen = lineLen - ssidLen - 1;
  if (!ssidLen || ssidLen >= ssidSize || passLen >= passSize) return false;
  memcpy(ssid, line, ssidLen);
  ssid[ssidLen] = '\0';
  memcpy(pass, separator + 1, passLen);
  pass[passLen] = '\0';
  return true;
}

bool Config::saveWifiFromNextion(const char* post){
  File file = SPIFFS.open(SSIDS_PATH, "w");
  if (!file) {
    return false;
  } else {
    file.print(post);
    file.close();
    ESP.restart();
    return true;
  }
}

bool Config::saveWifi() {
  if (!SPIFFS.exists(TMP_PATH)) return false;
  SPIFFS.remove(SSIDS_PATH);
  SPIFFS.rename(TMP_PATH, SSIDS_PATH);
  ESP.restart();
  return true;
}

namespace {
constexpr char defaultTimezone[] = "EET-2EEST,M3.5.0/3,M10.5.0/4";
constexpr char timezoneNamespace[] = "le-timezone";
constexpr char timezoneKey[] = "posix-tz";

bool validTimezoneRule(const char* rule) {
  constexpr char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  if (!rule || !*rule || strlen(rule) > 95 ||
      rule[strspn(rule, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789<>+-:.,/")])
    return false;
  const char* offset = rule + strspn(rule, letters);
  if (*rule == '<') {
    const char* close = strchr(rule, '>');
    if (!close || close - rule < 4) return false;
    offset = close + 1;
  } else if (offset - rule < 3) {
    return false;
  }
  if (*offset == '-' || *offset == '+') ++offset;
  if (*offset < '0' || *offset > '9') return false;
  const char* transition = strchr(offset, ',');
  if (!transition) return !strpbrk(offset, "./");
  const char* end = strchr(transition + 1, ',');
  return end && end > transition + 1 && end[1] && !strchr(end + 1, ',');
}
}

String Config::timezoneRule() const {
  Preferences prefs;
  if (!prefs.begin(timezoneNamespace, true)) return defaultTimezone;
  const String saved = prefs.getString(timezoneKey, defaultTimezone);
  return validTimezoneRule(saved.c_str()) ? saved : String(defaultTimezone);
}

bool Config::setTimezoneRule(const char* rule) {
  if (rule && !validTimezoneRule(rule)) return false;
  Preferences prefs;
  if (!prefs.begin(timezoneNamespace, false)) return false;
  if (!rule) return !prefs.isKey(timezoneKey) || prefs.remove(timezoneKey);
  return prefs.getString(timezoneKey, defaultTimezone) == rule ||
         prefs.putString(timezoneKey, rule) == strlen(rule);
}

void Config::setTimeConf(){
  const String rule = timezoneRule();
  sntp_set_time_sync_notification_cb(TimeKeeper::onTimeSync);
  configTzTime(rule.c_str(),
               store.sntp1[0] ? store.sntp1 : "pool.ntp.org",
               store.sntp2[0] ? store.sntp2 : nullptr);
}

bool Config::initNetwork() {
  ssidsCount = 0;
  memset(ssids, 0, sizeof(ssids));
  File file = SPIFFS.open(SSIDS_PATH, "r");
  if (!file || file.isDirectory()) {
    return false;
  }
  char ssidval[30], passval[40];
  constexpr size_t maxNetworks = sizeof(ssids) / sizeof(ssids[0]);
  while (file.available() && ssidsCount < maxNetworks) {
    String line = file.readStringUntil('\n');
    if (parseSsid(line.c_str(), ssidval, sizeof(ssidval), passval, sizeof(passval))) {
      strlcpy(ssids[ssidsCount].ssid, ssidval, sizeof(ssids[ssidsCount].ssid));
      strlcpy(ssids[ssidsCount].password, passval, sizeof(ssids[ssidsCount].password));
      ssidsCount++;
    }
  }
  file.close();
  return true;
}

void Config::setBrightness(bool dosave){
#if BRIGHTNESS_PIN!=255
  if(!store.dspon && dosave) {
    display.wakeup();
  }
  analogWrite(BRIGHTNESS_PIN, map(store.brightness, 0, 100, 0, 255));
  if(!store.dspon) store.dspon = true;
  if(dosave){
    saveValue(&store.brightness, store.brightness, false, true);
    saveValue(&store.dspon, store.dspon, true, true);
  }
#endif
#ifdef USE_NEXTION
  nextion.wake();
  char cmd[15];
  snprintf(cmd, 15, "dims=%d", store.brightness);
  nextion.putcmd(cmd);
  if(!store.dspon) store.dspon = true;
  if(dosave){
    saveValue(&store.brightness, store.brightness, false, true);
    saveValue(&store.dspon, store.dspon, true, true);
  }
#endif
}

void Config::setDspOn(bool dspon, bool saveval){
  if(saveval){
    store.dspon = dspon;
    saveValue(&store.dspon, store.dspon, true, true);
  }
#ifdef USE_NEXTION
  if(!dspon) nextion.sleep();
  else nextion.wake();
#endif
  if(!dspon){
#if BRIGHTNESS_PIN!=255
  analogWrite(BRIGHTNESS_PIN, 0);
#endif
    display.deepsleep();
  }else{
    display.wakeup();
#if BRIGHTNESS_PIN!=255
  analogWrite(BRIGHTNESS_PIN, map(store.brightness, 0, 100, 0, 255));
#endif
  }
}

void Config::doSleep(){
  if(BRIGHTNESS_PIN!=255) analogWrite(BRIGHTNESS_PIN, 0);
  display.deepsleep();
#ifdef USE_NEXTION
  nextion.sleep();
#endif
#if !defined(ARDUINO_ESP32C3_DEV)
  if(WAKE_PIN!=255) esp_sleep_enable_ext0_wakeup((gpio_num_t)WAKE_PIN, LOW);
  esp_sleep_enable_timer_wakeup(config.sleepfor * 60 * 1000000ULL);
  esp_deep_sleep_start();
#endif
}

void Config::doSleepW(){
  if(BRIGHTNESS_PIN!=255) analogWrite(BRIGHTNESS_PIN, 0);
  display.deepsleep();
#ifdef USE_NEXTION
  nextion.sleep();
#endif
#if !defined(ARDUINO_ESP32C3_DEV)
  if(WAKE_PIN!=255) esp_sleep_enable_ext0_wakeup((gpio_num_t)WAKE_PIN, LOW);
  esp_deep_sleep_start();
#endif
}

void Config::sleepForAfter(uint16_t sf, uint16_t sa){
  sleepfor = sf;
  if(sa > 0) timekeeper.waitAndDo(sa * 60, doSleep);
  else doSleep();
}

