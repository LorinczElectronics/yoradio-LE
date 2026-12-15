#include "visualizer.h"
#include "equalizer.h"
#include "neopixels.h"
#include <Arduino.h>
#include "options.h"
#include "commandhandler.h"
#include "player.h"
#include "display.h"
#include "netserver.h"
#include "config.h"
#include "controls.h"
#include "timekeeper.h"
#include <stdlib.h>
#include <errno.h>

static bool parseNumber(const char *value, long minimum, long maximum, long &result) {
  if (!value) return false;
  char *end; errno=0;
  long parsed = strtol(value, &end, 10);
  if (end == value || errno==ERANGE) return false;
  while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
  if (*end || parsed<minimum || parsed>maximum) return false;
  result = parsed;
  return true;
}

#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

CommandHandler cmd;

bool CommandHandler::exec(const char *command, const char *value, uint8_t cid) {
  if (strEquals(command, "start"))    { player.sendCommand({PR_PLAY, config.lastStation()}); return true; }
  if (strEquals(command, "stop"))     { player.sendCommand({PR_STOP, 0}); return true; }
  if (strEquals(command, "toggle"))   { player.toggle(); return true; }
  if (strEquals(command, "prev"))     { player.prev(); return true; }
  if (strEquals(command, "next"))     { player.next(); return true; }
  if (strEquals(command, "volm"))     { player.stepVol(false); return true; }
  if (strEquals(command, "volp"))     { player.stepVol(true); return true; }
#ifdef USE_SD
  if (strEquals(command, "mode"))     { long v; if(parseNumber(value,0,1,v)) config.changeMode(v); return true; }
#endif
  if (strEquals(command, "reset") && cid==0)    { config.reset(); return true; }
  if (strEquals(command, "ballance")) { long v; if(parseNumber(value,-16,16,v)) config.setBalance(v); return true; }
  if (strEquals(command, "playstation") || strEquals(command, "play")){ 
    uint16_t cs = config.playlistLength();
    long id; if(cs && parseNumber(value,1,cs,id)) player.sendCommand({PR_PLAY,static_cast<uint16_t>(id)});
    return true;
  }
  if (strEquals(command, "vol")){
    long v; if(parseNumber(value,0,254,v)) { config.store.volume=v; player.setVol(v); }
    return true;
  }
  if (strEquals(command, "dspon"))     { long v; if(parseNumber(value,0,1,v)) config.setDspOn(v); return true; }
  if (strEquals(command, "dim"))       { long d; if(parseNumber(value,0,100,d)) { config.store.brightness=d; config.setBrightness(true); } return true; }
  if (strEquals(command, "clearspiffs")){ config.spiffsCleanup(); config.saveValue(&config.store.play_mode, static_cast<uint8_t>(PM_WEB)); return true; }
  /*********************************************/
  /****************** WEBSOCKET ****************/
  /*********************************************/
  if (strEquals(command, "getneopixels")) { netserver.requestOnChange(NEOPIXELS,cid); return true; }
  if (strEquals(command, "neopixel")) { NeoPixels::setColorHex(value); netserver.requestOnChange(NEOPIXELS,cid); return true; }
  if (strEquals(command, "neopixeldefault")) { NeoPixels::resetColor(); netserver.requestOnChange(NEOPIXELS,cid); return true; }
  if (strEquals(command, "getindex"))  { netserver.requestOnChange(GETINDEX, cid); return true; }
  
  if (strEquals(command, "getsystem"))  { netserver.requestOnChange(GETSYSTEM, cid); return true; }
  if (strEquals(command, "getscreen"))  { netserver.requestOnChange(GETSCREEN, cid); return true; }
  if (strEquals(command, "gettimezone")){ netserver.requestOnChange(GETTIMEZONE, cid); return true; }
  if (strEquals(command, "getcontrols")){ netserver.requestOnChange(GETCONTROLS, cid); return true; }
  if (strEquals(command, "getactive"))  { netserver.requestOnChange(GETACTIVE, cid); return true; }
  if (strEquals(command, "newmode"))    { long v; if(parseNumber(value,0,1,v)) { config.newConfigMode=v; netserver.requestOnChange(CHANGEMODE, cid); } return true; }
  
  if (strEquals(command, "invertdisplay")){ long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.invertdisplay,static_cast<bool>(v)); display.invert(); } return true; }
  if (strEquals(command, "numplaylist"))  { long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.numplaylist,static_cast<bool>(v)); display.putRequest(NEWMODE,CLEAR); display.putRequest(NEWMODE,PLAYER); } return true; }
  if (strEquals(command, "fliptouch"))    { long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.fliptouch,static_cast<bool>(v)); flipTS(); } return true; }
  if (strEquals(command, "dbgtouch"))     { long v; if(parseNumber(value,0,1,v)) config.saveValue(&config.store.dbgtouch,static_cast<bool>(v)); return true; }
  if (strEquals(command, "flipscreen"))   { long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.flipscreen,static_cast<bool>(v)); display.flip(); display.putRequest(NEWMODE,CLEAR); display.putRequest(NEWMODE,PLAYER); } return true; }
  if (strEquals(command, "brightness"))   { long v; if(parseNumber(value,0,100,v)) { if(!config.store.dspon) netserver.requestOnChange(DSPON,0); config.store.brightness=v; config.setBrightness(true); } return true; }
  if (strEquals(command, "screenon"))     { long v; if(parseNumber(value,0,1,v)) config.setDspOn(v); return true; }
  if (strEquals(command, "contrast"))     { long v; if(parseNumber(value,0,100,v)) { config.saveValue(&config.store.contrast,static_cast<uint8_t>(v)); display.setContrast(); } return true; }
  if (strEquals(command, "screensaverenabled")){ long v; if(parseNumber(value,0,1,v)) config.enableScreensaver(v); return true; }
  if (strEquals(command, "screensavertimeout")){ long v; if(parseNumber(value,5,65520,v)) config.setScreensaverTimeout(v); return true; }
  if (strEquals(command, "screensaverblank"))  { long v; if(parseNumber(value,0,1,v)) config.setScreensaverBlank(v); return true; }
  if (strEquals(command, "screensaverplayingenabled")){ long v; if(parseNumber(value,0,1,v)) config.setScreensaverPlayingEnabled(v); return true; }
  if (strEquals(command, "screensaverplayingtimeout")){ long v; if(parseNumber(value,1,1080,v)) config.setScreensaverPlayingTimeout(v); return true; }
  if (strEquals(command, "screensaverplayingblank"))  { long v; if(parseNumber(value,0,1,v)) config.setScreensaverPlayingBlank(v); return true; }
  if (strEquals(command, "abuff")){ long v; if(parseNumber(value,5,14,v)) config.saveValue(&config.store.abuff,static_cast<uint16_t>(v)); return true; }
  if (strEquals(command, "watchdog")){ long v; if(parseNumber(value,0,1,v)) config.saveValue(&config.store.watchdog,static_cast<bool>(v)); return true; }
  
  if (strEquals(command, "timezone")) {
    if (config.setTimezoneRule(value)) {
      config.setTimeConf();
      timekeeper.requestSync();
    }
    netserver.requestOnChange(GETTIMEZONE, cid);
    return true;
  }
  if (strEquals(command, "sntp2"))      { config.saveValue(config.store.sntp2,value,35); config.setTimeConf(); timekeeper.requestSync(); return true; }
  if (strEquals(command, "sntp1"))      { config.setSntpOne(value); return true; }
  if (strEquals(command, "timeint")) {
    long interval;
    if (parseNumber(value,15,1440,interval)) config.saveValue(&config.store.timeSyncInterval,static_cast<uint16_t>(interval));
    return true;
  }
  if (strEquals(command, "timeintrtc")) {
    long interval;
    if (parseNumber(value,1,168,interval)) config.saveValue(&config.store.timeSyncIntervalRTC,static_cast<uint16_t>(interval));
    return true;
  }
  
  if (strEquals(command, "irtlp"))            { long v; if(parseNumber(value,10,80,v)) setIRTolerance(static_cast<uint8_t>(v)); return true; }
  if (strEquals(command, "oneclickswitching")){ long v; if(parseNumber(value,0,1,v)) config.saveValue(&config.store.skipPlaylistUpDown,static_cast<bool>(v)); return true; }
  
  if (strEquals(command, "volume"))  { long v; if(parseNumber(value,0,254,v)) player.setVol(static_cast<uint8_t>(v)); return true; }
  if (strEquals(command, "sdpos"))   { long v; if(parseNumber(value,0,2147483647L,v)) player.sendCommand({PR_SDSEEK, static_cast<int>(v)}); return true; }
  if (strEquals(command, "snuffle")) { config.setSnuffle(strcmp(value, "true") == 0); return true; }
  if (strEquals(command, "eqflat")) { Equalizer::flat(); return true; }
  if (strEquals(command, "eqgain")) {
    long db; if(parseNumber(value,-18,0,db)) Equalizer::setInputGain(static_cast<int>(db));
    return true;
  }
  if (strEquals(command, "geteq")) { netserver.requestOnChange(EQUALIZER, cid); return true; }
  if (command[0]=='e' && command[1]=='q' && command[2]>='0' && command[2]<='8' && command[3]=='\0') {
    long gain; if(parseNumber(value,-12,12,gain)) Equalizer::setBand(command[2]-'0',gain);
    return true;
  }
  if (strEquals(command, "balance")) { long v; if(parseNumber(value,-16,16,v)) config.setBalance(static_cast<int8_t>(v)); return true; }
  if (strEquals(command, "reboot"))  { ESP.restart(); return true; }
  if (strEquals(command, "boot"))    { ESP.restart(); return true; }
  if (strEquals(command, "format"))  { SPIFFS.format(); ESP.restart(); return true; }
  if (strEquals(command, "submitplaylist"))  { player.sendCommand({PR_STOP, 0}); return true; }

#if IR_PIN!=255
  if (strEquals(command, "irbtn"))  { long v; if(parseNumber(value,-1,IR_BUTTON_COUNT-1,v)) config.setIrBtn(v); return true; }
  if (strEquals(command, "chkid"))  { long slot; if (config.irindex>=0 && config.irindex<IR_BUTTON_COUNT && parseNumber(value,0,IR_CODE_SLOTS-1,slot)) config.irchck=slot; return true; }
  if (strEquals(command, "irclr"))  { long slot; if (config.irindex>=0 && config.irindex<IR_BUTTON_COUNT && parseNumber(value,0,IR_CODE_SLOTS-1,slot)) config.ircodes.irVals[config.irindex][slot]=0; return true; }
#endif
  if (strEquals(command, "reset"))  { config.resetSystem(value, cid); return true; }

  if (strEquals(command, "smartstart")){ long v; if(parseNumber(value,0,2,v)) { uint8_t ss=v; if(!player.isRunning() && ss==1) ss=0; config.setSmartStart(ss); } return true; }
  if (strEquals(command, "audioinfo")) { long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.audioinfo,static_cast<bool>(v)); display.putRequest(AUDIOINFO); } return true; }
#if DSP_MODEL==DSP_SSD1322
  if (strEquals(command, "oledcurrent")) {
    long current;
    if(parseNumber(value,0,15,current))
      config.setOledMasterCurrent(static_cast<uint8_t>(current));
    netserver.requestOnChange(GETSYSTEM, 0);
    return true;
  }
  { long v; if(parseNumber(value,0,1,v) && Visualizer::setOption(command,v!=0)) { netserver.requestOnChange(GETSYSTEM,cid); return true; } }
#endif
  if (strEquals(command, "vumeter"))   { long v; if(parseNumber(value,0,1,v)) { config.saveValue(&config.store.vumeter,static_cast<bool>(v)); display.putRequest(SHOWVUMETER); } return true; }
  if (strEquals(command, "softap"))    { long v; if(parseNumber(value,0,30,v)) config.saveValue(&config.store.softapdelay,static_cast<uint8_t>(v)); return true; }
  if (strEquals(command, "mdnsname"))  { config.saveValue(config.store.mdnsname, value, MDNS_LENGTH); return true; }
  if (strEquals(command, "rebootmdns")){
    const bool mdns=strlen(config.store.mdnsname)>0;
    size_t used=snprintf(config.tmpBuf,sizeof(config.tmpBuf),"{\"redirect\":\"http://");
    if(used>=sizeof(config.tmpBuf)) strlcpy(config.tmpBuf,"{}",sizeof(config.tmpBuf));
    else {
      used=appendJsonEscaped(config.tmpBuf,sizeof(config.tmpBuf),used,mdns?config.store.mdnsname:config.ipToStr(WiFi.localIP()));
      int tail=used<sizeof(config.tmpBuf)?snprintf(config.tmpBuf+used,sizeof(config.tmpBuf)-used,mdns?".local/settings.html\"}":"/settings.html\"}"):-1;
      if(tail<0 || (size_t)tail>=sizeof(config.tmpBuf)-used) strlcpy(config.tmpBuf,"{}",sizeof(config.tmpBuf));
    }
    websocket.text(cid, config.tmpBuf); delay(500); ESP.restart();
    return true;
  }
  
  return false;
}





