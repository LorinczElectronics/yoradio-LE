#include "options.h"
#include "player.h"
#include "equalizer.h"
#include "config.h"
#include "display.h"
#include "sdmanager.h"
#include "netserver.h"
#include "network.h"
#include "timekeeper.h"
#include "restart_diagnostics.h"
#include "../displays/tools/l10n.h"
#include "../pluginsManager/pluginsManager.h"
#ifdef USE_NEXTION
#include "../displays/nextion.h"
#endif
namespace {
constexpr uint8_t MAX_STREAM_RETRIES=5;
const uint32_t STREAM_RETRY_DELAYS[MAX_STREAM_RETRIES]={2000,4000,8000,16000,30000};
struct RecoverySnapshot {
  char lastError[160]={};
  uint32_t errors=0, retries=0, errorMs=0;
  uint8_t attempts=0;
  bool pending=false, exhausted=false;
};
RecoverySnapshot recoverySnapshot;
portMUX_TYPE recoveryMux=portMUX_INITIALIZER_UNLOCKED;
void recordRecoveryError(const char* error) {
  portENTER_CRITICAL(&recoveryMux);
  strlcpy(recoverySnapshot.lastError,error ? error : "Unknown playback error",sizeof(recoverySnapshot.lastError));
  recoverySnapshot.errorMs=millis(); ++recoverySnapshot.errors;
  portEXIT_CRITICAL(&recoveryMux);
}
void publishRecovery(bool pending,uint8_t attempts,bool exhausted=false,bool attempted=false) {
  portENTER_CRITICAL(&recoveryMux);
  recoverySnapshot.pending=pending; recoverySnapshot.attempts=attempts;
  recoverySnapshot.exhausted=exhausted;
  if(attempted) ++recoverySnapshot.retries;
  portEXIT_CRITICAL(&recoveryMux);
}
}
Player player;
QueueHandle_t playerQueue;

#if VS1053_CS!=255 && !I2S_INTERNAL
  #if VS_HSPI
    Player::Player(): Audio(VS1053_CS, VS1053_DCS, VS1053_DREQ, &SPI2) {}
  #else
    Player::Player(): Audio(VS1053_CS, VS1053_DCS, VS1053_DREQ, &SPI) {}
  #endif
  void ResetChip(){
    pinMode(VS1053_RST, OUTPUT);
    digitalWrite(VS1053_RST, LOW);
    delay(30);
    digitalWrite(VS1053_RST, HIGH);
    delay(100);
  }
#else
  #if !I2S_INTERNAL
    Player::Player() {}
  #else
    Player::Player(): Audio(true, I2S_DAC_CHANNEL_BOTH_EN)  {}
  #endif
#endif


void Player::init() {
  playerQueue=NULL;
  _resumeFilePos = 0;
  sd_min = sd_max = 0;
  _hasError=false;
  playerQueue = xQueueCreate( 5, sizeof( playerRequestParams_t ) );
  setOutputPins(false);
  delay(50);
#ifdef MQTT_ROOT_TOPIC
  memset(burl, 0, MQTT_BURL_SIZE);
#endif
  if(MUTE_PIN!=255) pinMode(MUTE_PIN, OUTPUT);
  #if I2S_DOUT!=255
    #if !I2S_INTERNAL
      setPinout(I2S_BCLK, I2S_LRC, I2S_DOUT);
    #endif
  #else
    SPI.begin();
    if(VS1053_RST>0) ResetChip();
    begin();
  #endif
  setBalance(config.store.balance);
#if I2S_DOUT!=255 || I2S_INTERNAL
  Equalizer::begin();
#else
  setTone(config.store.bass, config.store.middle, config.store.trebble);
#endif
  setVolume(0);
  _status = STOPPED;
  _volTimer=false;
  //randomSeed(analogRead(0));
  #if PLAYER_FORCE_MONO
    forceMono(true);
  #endif
  _loadVol(config.store.volume);
  setConnectionTimeout(CONNECTION_TIMEOUT, CONNECTION_TIMEOUT_SSL);
}

void Player::sendCommand(playerRequestParams_t request){
  if (request.type==PR_VOL) { setVol(request.payload); return; }
  if(playerQueue==NULL) return;
  xQueueSend(playerQueue, &request, PLQ_SEND_DELAY);
}

void Player::resetQueue(){
  if(playerQueue!=NULL) xQueueReset(playerQueue);
}

void Player::stopInfo() {
  config.setSmartStart(0);
  netserver.requestOnChange(MODE, 0);
}

void Player::setError(){
  _hasError=true;
  recordRecoveryError(config.tmpBuf);
  config.setTitle(config.tmpBuf);
}

void Player::setError(const char *e){
  strlcpy(config.tmpBuf, e, sizeof(config.tmpBuf));
  setError();
}

void Player::setUnsupportedFormat(const char *detail){
  _unsupportedFormat=true;
  _hasError=true;
  cancelRecovery();
  recordRecoveryError(detail);
  config.setTitle("This audio format is not supported");
}

void Player::_stop(bool alreadyStopped){
  if(config.getMode()==PM_SDCARD && !alreadyStopped) config.sdResumePos = player.getFilePos();
  _status = STOPPED;
  setOutputPins(false);
  if(!_hasError) config.setTitle((display.mode()==LOST || display.mode()==UPDATING)?"":LANG::const_PlStopped);
  config.station.bitrate = 0;
  config.setBitrateFormat(BF_UNKNOWN);
  #ifdef USE_NEXTION
    nextion.bitrate(config.station.bitrate);
  #endif
  setDefaults();
  if(!alreadyStopped) stopSong();
  netserver.requestOnChange(BITRATE, 0);
  display.putRequest(DBITRATE);
  display.putRequest(PSTOP);
  //setDefaults();
  //if(!alreadyStopped) stopSong();
  if(!lockOutput) stopInfo();
  if (player_on_stop_play) player_on_stop_play();
  pm.on_stop_play();
}

void Player::initHeaders(const char *file) {
  if(strlen(file)==0 || true) return; //TODO Read TAGs
  connecttoFS(sdman,file);
  eofHeader = false;
  while(!eofHeader) Audio::loop();
  //netserver.requestOnChange(SDPOS, 0);
  setDefaults();
}
void resetPlayer(){
  if(!config.store.watchdog) return;
  player.resetQueue();
  player.sendCommand({PR_STOP, 0});
  player.loop();
}

#ifndef PL_QUEUE_TICKS
  #define PL_QUEUE_TICKS 0
#endif
#ifndef PL_QUEUE_TICKS_ST
  #define PL_QUEUE_TICKS_ST 15
#endif
void Player::loop() {
  if(playerQueue==NULL) return;
  const int desiredVolume=_pendingVolume.exchange(-1);
  if (desiredVolume>=0) {
    config.setVolume(static_cast<uint8_t>(desiredVolume));
    Audio::setVolume(volToI2S(static_cast<uint8_t>(desiredVolume)));
  }
  playerRequestParams_t requestP;
  if(xQueueReceive(playerQueue, &requestP, isRunning()?PL_QUEUE_TICKS:PL_QUEUE_TICKS_ST)){
    switch (requestP.type){
      case PR_STOP:
        _unsupportedFormat=false;
        _sdSkipped=0;
        cancelRecovery();
        _stop();
        break;
      case PR_PLAY: {
        _sdSkipped=0;
        if (requestP.payload>0) {
          config.setLastStation((uint16_t)requestP.payload);
        }
        _play((uint16_t)abs(requestP.payload)); 
        if (player_on_station_change) player_on_station_change(); 
        pm.on_station_change();
        break;
      }
      case PR_SDSEEK: config.setSDpos(requestP.payload); break;
      case PR_TOGGLE: {
        toggle();
        break;
      }
      case PR_VOL: {
        config.setVolume(requestP.payload);
        Audio::setVolume(volToI2S(requestP.payload));
        break;
      }
      #ifdef USE_SD
      case PR_CHECKSD: {
        if(config.getMode()==PM_SDCARD){
          if(!sdman.cardPresent()){
            sdman.stop();
            config.changeMode(PM_WEB);
          }
        }
        break;
      }
      #endif
      case PR_VUTONUS: {
        if(config.vuThreshold>10) config.vuThreshold -=10;
        break;
      }
      case PR_BURL: {
        cancelRecovery();
      #ifdef MQTT_ROOT_TOPIC
        if(strlen(burl)>0){
          browseUrl();
        }
      #endif
        break;
      }
          
      default: break;
    }
  }
  Audio::loop();
  if(!isRunning() && _status==PLAYING) {
    if(!_hasError && _webPlaybackRequested) recordRecoveryError("Stream ended unexpectedly");
    _stop(true);
    scheduleRecovery();
  }
  if (_unsupportedFormat && !isRunning() && config.getMode()==PM_SDCARD) {
    _unsupportedFormat=false;
    const uint16_t count=config.playlistLength();
    // Scan forward at most once through the playlist, including in shuffle mode.
    if (++_sdSkipped < count) {
      const uint16_t current=config.lastStation();
      const uint16_t nextTrack=current < count ? current+1 : 1;
      config.sdResumePos=0;
      config.setLastStation(nextTrack);
      _play(nextTrack);
      if (player_on_station_change) player_on_station_change();
      pm.on_station_change();
    }
  }
  serviceRecovery();
  if(_volTimer){
    if((millis()-_volTicks)>3000){
      config.saveVolume();
      _volTimer=false;
    }
  }
  /*
#ifdef MQTT_ROOT_TOPIC
  if(strlen(burl)>0){
    browseUrl();
  }
#endif*/
}

void Player::cancelRecovery() {
  _webPlaybackRequested=false; _retryPending=false; _healthyTracking=false;
  _retryAttempts=0; publishRecovery(false,0);
}
void Player::scheduleRecovery() {
  _healthyTracking=false;
  if(_unsupportedFormat || !_webPlaybackRequested || config.getMode()!=PM_WEB) return;
  if(_retryAttempts>=MAX_STREAM_RETRIES) {
    _retryPending=false; publishRecovery(false,_retryAttempts,true);
    config.setTitle("Stream recovery failed after 5 retries"); return;
  }
  _retryPending=true;
  const uint32_t delayMs=STREAM_RETRY_DELAYS[_retryAttempts];
  _retryDueMs=millis()+delayMs;
  publishRecovery(true,_retryAttempts);
  char status[80];
  snprintf(status,sizeof(status),"Stream interrupted; retry %u/5 in %lus",
      unsigned(_retryAttempts+1),static_cast<unsigned long>(delayMs/1000));
  config.setTitle(status);
}
void Player::serviceRecovery() {
  if(!_webPlaybackRequested) return;
  if(config.getMode()!=PM_WEB || config.lastStation()!=_retryStation) {
    cancelRecovery(); return;
  }
  if(_status==PLAYING && isRunning()) {
    // Brief reconnects must not restart an unlimited retry loop.
    if(_healthyTracking && uint32_t(millis()-_healthySinceMs)>=60000 && _retryAttempts) {
      _retryAttempts=0; publishRecovery(false,0);
    }
    return;
  }
  if(!_retryPending || network.status!=CONNECTED || int32_t(millis()-_retryDueMs)<0) return;
  _retryPending=false; ++_retryAttempts;
  publishRecovery(false,_retryAttempts,false,true);
  _play(_retryStation,true);
}
String Player::recoveryReport() const {
  RecoverySnapshot snapshot;
  portENTER_CRITICAL(&recoveryMux); snapshot=recoverySnapshot; portEXIT_CRITICAL(&recoveryMux);
  String text="\nAUTOMATIC STREAM RECOVERY\n";
  text+="Retry attempts this boot: "+String(snapshot.retries)+"; budget used: "+String(snapshot.attempts)+"/5\n";
  text+=snapshot.exhausted ? "Retry budget exhausted; select a station to try again\n" :
      snapshot.pending ? "Reconnect scheduled (waits for Wi-Fi if disconnected)\n" : "No reconnect pending\n";
  text+="Recorded playback errors this boot: "+String(snapshot.errors)+"\n";
  if(snapshot.lastError[0]) {
    text+="Last playback error at uptime "+String(snapshot.errorMs/1000)+"s: ";
    text+=snapshot.lastError; text+="\n";
  }
  return text;
}
void Player::setOutputPins(bool isPlaying) {
  if(REAL_LEDBUILTIN!=255) digitalWrite(REAL_LEDBUILTIN, LED_INVERT?!isPlaying:isPlaying);
  bool _ml = MUTE_LOCK?!MUTE_VAL:(isPlaying?!MUTE_VAL:MUTE_VAL);
  if(MUTE_PIN!=255) digitalWrite(MUTE_PIN, _ml);
}

void Player::_play(uint16_t stationId, bool recovery) {
  _unsupportedFormat=false;
  if(!recovery) cancelRecovery();
  _healthyTracking=false;
  _hasError=false;
  setDefaults();
  _status = STOPPED;
  setOutputPins(false);
  remoteStationName = false;
  
  if(!config.prepareForPlaying(stationId)) return;
  const char* authority=strstr(config.station.url,"://");
  authority=authority ? authority+3 : config.station.url;
  const size_t authorityLen=strcspn(authority,"/?#");
  const char* host=authority;
  size_t hostLen=authorityLen;
  if(const char* at=(const char*)memchr(authority,'@',authorityLen)) { host=at+1; hostLen-=host-authority; }
  char hostName[48]; hostLen=min(hostLen,sizeof(hostName)-1); memcpy(hostName,host,hostLen); hostName[hostLen]=0;
  char event[72];
  snprintf(event,sizeof(event),"PLAY #%u host=%.42s",stationId,hostName);
  RestartDiagnostics::recordUiEvent(event);
  _loadVol(config.store.volume);
  
  bool isConnected = false;
  if(config.getMode()==PM_SDCARD && SDC_CS!=255){
    const uint32_t resumePos = config.sdResumePos ? config.sdResumePos : _resumeFilePos;
    sd_min = sd_max = 0;
    isConnected=connecttoFS(sdman,config.station.url,resumePos);
    _resumeFilePos = 0;
  }else {
    config.saveValue(&config.store.play_mode, static_cast<uint8_t>(PM_WEB));
  }
  connproc = false;
  if(config.getMode()==PM_WEB) {
    _webPlaybackRequested=true;
    _retryStation=stationId ? stationId : config.lastStation();
    isConnected=connecttohost(config.station.url);
    char event[48];
    snprintf(event,sizeof(event),"PLAY #%u %s fmt=%u",stationId,isConnected?"connected":"failed",unsigned(config.configFmt));
    RestartDiagnostics::recordUiEvent(event);
  }
  connproc = true;
  if(isConnected){
    _status = PLAYING;
    _healthySinceMs=millis(); _healthyTracking=true;
    config.configPostPlaying(stationId);
    setOutputPins(true);
    if (player_on_start_play) player_on_start_play();
    pm.on_start_play();
  }else{
    if(!_unsupportedFormat){
      snprintf(config.tmpBuf, sizeof(config.tmpBuf), "Error connecting to %.128s", config.station.url);
      setError();
    }
    _stop(true);
    scheduleRecovery();
  };
}

#ifdef MQTT_ROOT_TOPIC
void Player::browseUrl(){
  _unsupportedFormat=false;
  _hasError=false;
  remoteStationName = true;
  config.setDspOn(1);
  resumeAfterUrl = _status==PLAYING;
  display.putRequest(PSTOP);
  setOutputPins(false);
  config.setTitle(LANG::const_PlConnect);
  if (connecttohost(burl)){
    _status = PLAYING;
    config.setTitle("");
    netserver.requestOnChange(MODE, 0);
    setOutputPins(true);
    display.putRequest(PSTART);
    if (player_on_start_play) player_on_start_play();
    pm.on_start_play();
  }else{
    if(!_unsupportedFormat){
      snprintf(config.tmpBuf, sizeof(config.tmpBuf), "Error connecting to %.128s", burl);
      setError();
    }
    _stop(true);
  }
  //memset(burl, 0, MQTT_BURL_SIZE);
}
#endif

void Player::prev() {
  uint16_t lastStation = config.lastStation();
  if(config.getMode()==PM_WEB || !config.store.sdsnuffle){
    if (lastStation == 1) config.lastStation(config.playlistLength()); else config.lastStation(lastStation-1);
  }
  sendCommand({PR_PLAY, config.lastStation()});
}

void Player::next() {
  uint16_t lastStation = config.lastStation();
  if(config.getMode()==PM_WEB || !config.store.sdsnuffle){
    if (lastStation == config.playlistLength()) config.lastStation(1); else config.lastStation(lastStation+1);
  }else{
    config.lastStation(random(1, config.playlistLength()));
  }
  sendCommand({PR_PLAY, config.lastStation()});
}

void Player::toggle() {
  if (_status == PLAYING) {
    sendCommand({PR_STOP, 0});
  } else {
    sendCommand({PR_PLAY, config.lastStation()});
  }
}

void Player::stepVol(bool up) {
  const int volume=requestedVolume();
  setVol(volume + (up ? 1 : -1));
}

uint8_t Player::volToI2S(uint8_t volume) {
  // Keep the station offset math in range and the map input span positive.
  const int offset=constrain(config.station.ovol,-84,84);
  int vol = map(volume, 0, 254 - offset * 3, 0, 254);
  if (vol > 254) vol = 254;
  if (vol < 0) vol = 0;
  return vol;
}

void Player::_loadVol(uint8_t volume) {
  setVolume(volToI2S(volume));
}

uint8_t Player::requestedVolume() const {
  const int value=_pendingVolume.load();
  return value>=0?static_cast<uint8_t>(value):config.store.volume;
}

void Player::setVol(int volume) {
  _volTicks=millis();
  _volTimer=true;
  _pendingVolume.store(constrain(volume,0,254));
}
