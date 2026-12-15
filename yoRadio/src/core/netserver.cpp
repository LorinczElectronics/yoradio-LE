#include "web_asset_cache.h"
#include "web_file_guard.h"
#include "restart_diagnostics.h"
#include <atomic>
#include "audio_signal.h"
#include "equalizer.h"
#include "neopixels.h"
#include "visualizer.h"
#include "options.h"
#include "Arduino.h"
#include <SPIFFS.h>
#include <Update.h>
#include "config.h"
#include "netserver.h"
#include "player.h"
#include "display.h"
#include "network.h"
#include "mqtt.h"
#include "controls.h"
#include "commandhandler.h"
#include "timekeeper.h"
#include "../displays/dspcore.h"
#include "../displays/widgets/widgetsconfig.h" //BitrateFormat

#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

#ifdef USE_SD
#include "sdmanager.h"
#endif
#ifndef MIN_MALLOC
#define MIN_MALLOC 24112
#endif
#ifndef NSQ_SEND_DELAY
  //#define NSQ_SEND_DELAY       portMAX_DELAY
  #define NSQ_SEND_DELAY       0
#endif
#ifndef NS_QUEUE_TICKS
  //#define NS_QUEUE_TICKS pdMS_TO_TICKS(2)
  #define NS_QUEUE_TICKS 0
#endif


//#define CORS_DEBUG //Enable CORS policy: 'Access-Control-Allow-Origin' (for testing)

NetServer netserver;

AsyncWebServer webserver(80);
AsyncWebSocket websocket("/ws");

void handleUpload(AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final);
void handleIndex(AsyncWebServerRequest * request);
void handleNotFound(AsyncWebServerRequest * request);
void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len);

static void tracePageRequest(AsyncWebServerRequest* request) {
  String path=request->url(), ref=request->header("Referer");
  int query=path.indexOf('?'); if(query>=0) path.remove(query);
  query=ref.indexOf('?'); if(query>=0) ref.remove(query);
  char event[72];
  snprintf(event,sizeof(event),"HTTP %s %.24s ref=%.30s",request->methodToString(),path.c_str(),ref.c_str());
  RestartDiagnostics::recordUiEvent(event);
}

// Per-request upload results. Do not silently report failed writes as success.
struct WebUploadStatus {
  bool failed, cacheRefreshFailed, fileFailed;
  size_t written;
  char target[80], temp[40], backup[40];
};
struct PlaylistUploadStatus { bool failed; size_t written, maxBytes; char path[40]; };
static std::atomic<uint32_t> playlistUploadId{0};
static std::atomic<bool> netserverStarted{false}, netserverStarting{false};
static std::atomic<bool> stopForUploadPending{false}, playlistIndexPending{false};
static std::atomic<bool> volumeNotificationPending{false};
bool  shouldReboot  = false;
#ifdef MQTT_ROOT_TOPIC
//Ticker mqttplaylistticker;
bool  mqttplaylistblock = false;
void mqttplaylistSend() {
  mqttplaylistblock = true;
//  mqttplaylistticker.detach();
  mqttPublishPlaylist();
  mqttplaylistblock = false;
}
#endif

char* updateError() {
  snprintf(netserver.nsBuf, sizeof(netserver.nsBuf), "Update failed with error (%d)<br /> %s", (int)Update.getError(), Update.errorString());
  return netserver.nsBuf;
}

bool NetServer::begin(bool quiet) {
  if (netserverStarted.load()) return true;
  bool expected=false;
  if (!netserverStarting.compare_exchange_strong(expected,true)) return true;
  if (network.status==SDREADY) { netserverStarting.store(false); return true; }
  if(!quiet) (void)0;
  importRequest = IMDONE;
  irRecordEnable = false;
  playerBufMax = psramInit()?300000:1600 * config.store.abuff;
  nsQueue = xQueueCreate(32, sizeof(nsRequestParams_t));
  if (!nsQueue) {
    netserverStarting.store(false);
    return false;
  }

  webserver.on("/", HTTP_ANY, handleIndex);
  webserver.on("/webboard", HTTP_GET, handleNotFound);
  RestartDiagnostics::registerRoutes(webserver);
  webserver.on("/webstatus", HTTP_GET, [](AsyncWebServerRequest* request) {
#if defined(HTTP_USER) && defined(HTTP_PASS)
    if (!request->authenticate(HTTP_USER, HTTP_PASS)) return request->requestAuthentication();
#endif
    char status[160];
    snprintf(status, sizeof(status), "SPIFFS total: %u bytes\nUsed: %u bytes\nFree: %u bytes\n",
      (unsigned)SPIFFS.totalBytes(), (unsigned)SPIFFS.usedBytes(),
      (unsigned)(SPIFFS.totalBytes()-SPIFFS.usedBytes()));
    request->send(200, "text/plain", status);
  });
  webserver.onNotFound(handleNotFound);
  webserver.onFileUpload(handleUpload);

  WebAssetCache::begin(webserver);
  webserver.serveStatic("/", SPIFFS, "/www/").setCacheControl("no-cache");
#ifdef CORS_DEBUG
  DefaultHeaders::Instance().addHeader(F("Access-Control-Allow-Origin"), F("*"));
  DefaultHeaders::Instance().addHeader(F("Access-Control-Allow-Headers"), F("content-type"));
#endif
  webserver.begin();
  //if(strlen(config.store.mdnsname)>0)
  //  MDNS.begin(config.store.mdnsname);
  websocket.onEvent(onWsEvent);
  webserver.addHandler(&websocket);
  if(!quiet) (void)0;
  netserverStarted.store(true);
  netserverStarting.store(false);
  return true;
}

void NetServer::chunkedHtmlPage(const String& contentType, AsyncWebServerRequest *request, const char* path) {
  // Each response owns its File handle: overlapping Wi-Fi and playlist requests
  // cannot change one another's path, position or display lock state.
  FS* filesystem=strcmp(path,PLAYLIST_SD_PATH)==0?config.SDPLFS():&SPIFFS;
  if (!filesystem) { request->send(404,"text/plain","File unavailable"); return; }
  if (!WebFileGuard::acquire()) {
    auto* response=request->beginResponse(503,"text/plain","Radio busy: retry this page in a moment.");
    if (!response) { request->send(503,"text/plain","Radio busy"); return; }
    response->addHeader("Retry-After","1");
    response->addHeader("Cache-Control","no-store");
    request->send(response);
    return;
  }
  request->_webFileSlot=true;
  File file=filesystem->open(path,"r");
  if (!file) { request->send(404,"text/plain","File unavailable"); return; }
  AsyncWebServerResponse* response=request->beginResponse(file,path,contentType);
  if (!response) { file.close(); request->send(503,"text/plain","Response unavailable"); return; }
  response->addHeader("Cache-Control","no-store");
  request->send(response);
}


#ifndef DSP_NOT_FLIPPED
  #define DSP_CAN_FLIPPED true
#else
  #define DSP_CAN_FLIPPED false
#endif

// Encode the existing title payload in place, including quotes/control characters.
// Keep complete UTF-8 characters when the fixed WebSocket buffer fills.
static void formatTitleMessage(char* output, size_t capacity, const char* text) {
  static const char prefix[] = "{\"payload\":[{\"id\":\"meta\",\"value\":\"";
  static const char suffix[] = "\"}]}";
  if (capacity < sizeof(prefix) + sizeof(suffix)) { if (capacity) output[0]='\0'; return; }
  size_t used=sizeof(prefix)-1;
  memcpy(output,prefix,used);
  const size_t length=strnlen(text,BUFLEN);
  for (size_t i=0;i<length;) {
    const uint8_t c=static_cast<uint8_t>(text[i]);
    char escape[6]; const char* data=text+i;
    size_t bytes=1, advance=1;
    if (c==0x22 || c==0x5c) {
      escape[0]=0x5c; escape[1]=c; data=escape; bytes=2;
    } else if (c<0x20) {
      static const char hex[]="0123456789abcdef";
      escape[0]=0x5c; escape[1]='u'; escape[2]=escape[3]='0';
      escape[4]=hex[c>>4]; escape[5]=hex[c&15];
      data=escape; bytes=6;
    } else if (c>=0xc2 && c<=0xf4) {
      const size_t count=c<0xe0?2:(c<0xf0?3:4);
      if (count<=length-i) {
        bool complete=true;
        for (size_t j=1;j<count;++j)
          if ((static_cast<uint8_t>(text[i+j])&0xc0)!=0x80) complete=false;
        if (complete) bytes=advance=count;
      }
    }
    if (bytes>capacity-used-sizeof(suffix)) break;
    memcpy(output+used,data,bytes); used+=bytes; i+=advance;
  }
  memcpy(output+used,suffix,sizeof(suffix));
}

size_t appendJsonEscaped(char* output,size_t capacity,size_t used,const char* value) {
  static const char hex[]="0123456789abcdef";
  for (const uint8_t* p=(const uint8_t*)(value?value:""); *p; ++p) {
    char escaped[6]; const char* source=(const char*)p; size_t length=1;
    if (*p=='"' || *p=='\\') { escaped[0]='\\'; escaped[1]=(char)*p; source=escaped; length=2; }
    else if (*p<0x20) {
      escaped[0]='\\'; escaped[1]='u'; escaped[2]=escaped[3]='0';
      escaped[4]=hex[*p>>4]; escaped[5]=hex[*p&0x0f]; source=escaped; length=6;
    }
    if (used+length>=capacity) { if (capacity) output[capacity-1]=0; return capacity; }
    memcpy(output+used,source,length); used+=length;
  }
  if (capacity) output[min(used,capacity-1)]=0;
  return used;
}

const char *getFormat(BitrateFormat _format) {
  switch (_format) {
    case BF_MP3:  return "MP3";
    case BF_AAC:  return "AAC";
    case BF_AACP: return "AAC+";
    case BF_AACS: return "AACs";
    case BF_OPUS: return "Opus";
    case BF_VORBIS: return "Vorbis";
    case BF_FLAC: return "FLAC";
    case BF_OGG:  return "OGG";
    case BF_WAV:  return "WAV";
    default:      return "bitrate";
  }
}

void NetServer::processQueue(){
  if(nsQueue==NULL) return;
  char wsBuf[BUFLEN*2];
  char nsBuf[BUFLEN];
  nsRequestParams_t request;
  if(xQueueReceive(nsQueue, &request, NS_QUEUE_TICKS)){
    uint8_t clientId = request.clientId;
    wsBuf[0]='\0';
    switch (request.type) {
      case PLAYLIST:        getPlaylist(clientId); break;
      case PLAYLISTSAVED:   {
        #ifdef USE_SD
        if(config.getMode()==PM_SDCARD) {
        //  config.indexSDPlaylist();
          config.initSDPlaylist();
        }
        #endif
        if(config.getMode()==PM_WEB){
          config.indexPlaylist(); 
          config.initPlaylist(); 
        }
        getPlaylist(clientId); break;
      }
      case GETACTIVE: {
          bool dbgact = false, nxtn=false;
          //String act = F("\"group_wifi\",");
          nsBuf[0]='\0';
          APPEND_GROUP("group_wifi");
          if (network.status == CONNECTED) {
                                                                //act += F("\"group_system\",");
                                                                APPEND_GROUP("group_system");
            if (BRIGHTNESS_PIN != 255 || DSP_CAN_FLIPPED || DSP_MODEL == DSP_NOKIA5110 || dbgact)    APPEND_GROUP("group_display");
          #ifdef USE_NEXTION
                                                                APPEND_GROUP("group_nextion");
            nxtn=true;
          #endif
                                                              #if defined(LCD_I2C) || defined(DSP_OLED)
                                                                APPEND_GROUP("group_oled");
                                                              #endif
                                                              #if !defined(HIDE_VU) && !defined(DUMMYDISPLAY)
                                                                APPEND_GROUP("group_vu");
                                                              #endif
            if (BRIGHTNESS_PIN != 255 || nxtn || dbgact)        APPEND_GROUP("group_brightness");
            if (DSP_CAN_FLIPPED || dbgact)                      APPEND_GROUP("group_tft");
            if (TS_MODEL != TS_MODEL_UNDEFINED || dbgact)       APPEND_GROUP("group_touch");
            if (DSP_MODEL == DSP_NOKIA5110)                     APPEND_GROUP("group_nokia");
                                                                APPEND_GROUP("group_timezone");
                                                                APPEND_GROUP("group_controls");
            if (IR_PIN != 255 || dbgact)                        APPEND_GROUP("group_ir");
            if (!psramInit())                                   APPEND_GROUP("group_buffer");
                                                              #if RTCSUPPORTED
                                                                APPEND_GROUP("group_rtc");
                                                              #else
                                                                APPEND_GROUP("group_wortc");
                                                              #endif
          }
          size_t len = strlen(nsBuf);
          if (len > 0 && nsBuf[len - 1] == ',') nsBuf[len - 1] = '\0';
          
          snprintf(wsBuf, sizeof(wsBuf), "{\"act\":[%s]}", nsBuf);
          break;
        }
      case NEOPIXELS: NeoPixels::snapshot(wsBuf,sizeof(wsBuf)); break;
      case GETINDEX:      {
          requestOnChange(NEOPIXELS, clientId);
          requestOnChange(STATION, clientId); 
          requestOnChange(TITLE, clientId); 
          requestOnChange(VOLUME, clientId); 
          requestOnChange(EQUALIZER, clientId); 
          requestOnChange(BALANCE, clientId); 
          requestOnChange(BITRATE, clientId); 
          requestOnChange(MODE, clientId); 
          requestOnChange(SDINIT, clientId);
          requestOnChange(GETPLAYERMODE, clientId); 
          if (config.getMode()==PM_SDCARD) { requestOnChange(SDPOS, clientId); requestOnChange(SDLEN, clientId); requestOnChange(SDSNUFFLE, clientId); } 
          return; 
          break;
        }
      case GETSYSTEM: {
        size_t used=snprintf(wsBuf,sizeof(wsBuf),"{\"sst\":%d,\"aif\":%d,\"vu\":%d,\"softr\":%d,\"vut\":%d,\"mdns\":\"",
          config.store.smartstart!=2,config.store.audioinfo,config.store.vumeter,config.store.softapdelay,config.vuThreshold);
        used=appendJsonEscaped(wsBuf,sizeof(wsBuf),used,config.store.mdnsname);
        if (used>=sizeof(wsBuf)) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        int tail=snprintf(wsBuf+used,sizeof(wsBuf)-used,"\",\"ipaddr\":\"%s\",\"abuff\":%d,\"watchdog\":%d}",
          config.ipToStr(WiFi.localIP()),config.store.abuff,config.store.watchdog);
        if (tail<0 || (size_t)tail>=sizeof(wsBuf)-used) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        used+=(size_t)tail;
#if DSP_MODEL==DSP_SSD1322
        if (used<sizeof(wsBuf) && used && wsBuf[used-1]=='}')
          snprintf(wsBuf+used-1,sizeof(wsBuf)-used+1,
            ",\"spectrum\":%d,\"fft\":%d,\"peak\":%d,\"oledcurrent\":%d}",
            Visualizer::spectrum(),Visualizer::segmented(),Visualizer::peaks(),config.oledMasterCurrent());
#endif 
        break;
      }
      case GETSCREEN:     snprintf (wsBuf, sizeof(wsBuf), "{\"flip\":%d,\"inv\":%d,\"nump\":%d,\"tsf\":%d,\"tsd\":%d,\"dspon\":%d,\"br\":%d,\"con\":%d,\"scre\":%d,\"scrt\":%d,\"scrb\":%d,\"scrpe\":%d,\"scrpt\":%d,\"scrpb\":%d}", 
                                  config.store.flipscreen, 
                                  config.store.invertdisplay, 
                                  config.store.numplaylist, 
                                  config.store.fliptouch, 
                                  config.store.dbgtouch, 
                                  config.store.dspon, 
                                  config.store.brightness, 
                                  config.store.contrast,
                                  config.store.screensaverEnabled,
                                  config.store.screensaverTimeout,
                                  config.store.screensaverBlank,
                                  config.store.screensaverPlayingEnabled,
                                  config.store.screensaverPlayingTimeout,
                                  config.store.screensaverPlayingBlank);
                                  break;
      case GETTIMEZONE: {
        size_t used=snprintf(wsBuf,sizeof(wsBuf),"{\"sntp1\":\"");
        used=appendJsonEscaped(wsBuf,sizeof(wsBuf),used,config.store.sntp1);
        if (used>=sizeof(wsBuf)) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        int middle=snprintf(wsBuf+used,sizeof(wsBuf)-used,"\",\"sntp2\":\"");
        if (middle<0 || (size_t)middle>=sizeof(wsBuf)-used) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        used+=(size_t)middle;
        used=appendJsonEscaped(wsBuf,sizeof(wsBuf),used,config.store.sntp2);
        if (used>=sizeof(wsBuf)) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        int tail=snprintf(wsBuf+used,sizeof(wsBuf)-used,"\",\"timeint\":%d,\"timeintrtc\":%d,\"timezone\":\"",
          config.store.timeSyncInterval,config.store.timeSyncIntervalRTC);
        if (tail<0 || (size_t)tail>=sizeof(wsBuf)-used) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        used+=(size_t)tail;
        const String timezone = config.timezoneRule();
        used=appendJsonEscaped(wsBuf,sizeof(wsBuf),used,timezone.c_str());
        if (used+2>=sizeof(wsBuf)) strlcpy(wsBuf,"{}",sizeof(wsBuf));
        else strlcpy(wsBuf+used,"\"}",sizeof(wsBuf)-used);
        break;
      }
      case GETCONTROLS:   snprintf (wsBuf, sizeof(wsBuf), "{\"irtl\":%d,\"skipup\":%d}",
                                  config.store.irtlp,
                                  config.store.skipPlaylistUpDown); 
                                  break;
      case DSPON:         snprintf (wsBuf, sizeof(wsBuf), "{\"dspontrue\":%d}", 1); break;
      case STATION:       requestOnChange(STATIONNAME, clientId); requestOnChange(ITEM, clientId); break;
      case STATIONNAME: {
        size_t used=snprintf(wsBuf,sizeof(wsBuf),"{\"payload\":[{\"id\":\"nameset\",\"value\":\"");
        if (used>=sizeof(wsBuf)) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        used=appendJsonEscaped(wsBuf,sizeof(wsBuf),used,config.station.name);
        if (used>=sizeof(wsBuf) || sizeof(wsBuf)-used<5) { strlcpy(wsBuf,"{}",sizeof(wsBuf)); break; }
        memcpy(wsBuf+used,"\"}]}",4); wsBuf[used+4]='\0'; break;
      }
      case ITEM:          snprintf (wsBuf, sizeof(wsBuf), "{\"current\": %d}", config.lastStation()); break;
      case TITLE:         formatTitleMessage(wsBuf, sizeof(wsBuf), config.station.title); break;
      case VOLUME:        snprintf (wsBuf, sizeof(wsBuf), "{\"payload\":[{\"id\":\"volume\", \"value\": %d}]}", config.store.volume); break;
      case NRSSI: {
          uint32_t capacity=playerBufMax;
#if I2S_DOUT!=255 || I2S_INTERNAL
          capacity=player.inBufferCapacity();
#endif
          const uint32_t filled=player.inBufferFilled();
          const int buffered=(player.isRunning() && config.store.audioinfo && capacity)?min(100,int(100u*filled/capacity)):0;
          snprintf (wsBuf, sizeof(wsBuf), "{\"payload\":[{\"id\":\"rssi\", \"value\": %d}, {\"id\":\"heap\", \"value\": %d}]}", rssi, buffered); /*rssi = 255;*/ break;
        }
      case SDPOS:
      case SDSEEKED: {
          const uint32_t fileSize = player.getFileSize();
          const uint32_t readPos = player.getFilePos();
          const uint32_t buffered = player.inBufferFilled();
          const uint32_t position = readPos > buffered ? readPos - buffered : 0;
          snprintf(wsBuf, sizeof(wsBuf), "{\"sdpos\":%lu,\"sdend\":%lu,\"sdtpos\":%lu,\"sdtend\":%lu,\"sdmin\":%lu,\"sdmax\":%lu,\"sdseeked\":%s}",
                   position, fileSize, player.getAudioCurrentTime(), player.getAudioFileDuration(), player.sd_min, player.sd_max,
                   request.type == SDSEEKED ? "true" : "false");
          break;
        }
      case SDLEN:         snprintf (wsBuf, sizeof(wsBuf), "{\"sdmin\": %lu,\"sdmax\": %lu}", player.sd_min, player.sd_max); break;
      case SDSNUFFLE:     snprintf (wsBuf, sizeof(wsBuf), "{\"snuffle\": %d}", config.store.sdsnuffle); break;
      case BITRATE: {
          uint32_t sampleRate=0;uint8_t bitDepth=0;
#if I2S_DOUT!=255 || I2S_INTERNAL
          if(config.station.bitrate && config.configFmt!=BF_UNKNOWN) {
            sampleRate=player.getPlaybackSampleRate();bitDepth=player.getPlaybackBitDepth();
          }
#endif
          snprintf(wsBuf,sizeof(wsBuf),"{\"payload\":[{\"id\":\"bitrate\",\"value\":%u},{\"id\":\"fmt\",\"value\":\"%s\"},{\"id\":\"samplerate\",\"value\":%lu},{\"id\":\"bitdepth\",\"value\":%u}]}",
              config.station.bitrate,getFormat(config.configFmt),static_cast<unsigned long>(sampleRate),bitDepth);
          break;
        }
      case MODE:          snprintf (wsBuf, sizeof(wsBuf), "{\"payload\":[{\"id\":\"playerwrap\", \"value\": \"%s\"}]}", player.status() == PLAYING ? "playing" : "stopped"); break;
      case EQUALIZER: {
#if I2S_DOUT!=255 || I2S_INTERNAL
        static_assert(sizeof(wsBuf) >= 48 + 28 * Equalizer::BANDS, "EQ reply buffer too small");
        int8_t gains[Equalizer::BANDS];
        const int inputGain = Equalizer::getGains(gains);
        size_t used = snprintf(wsBuf, sizeof(wsBuf), "{\"payload\":[");
        for (unsigned i = 0; i < Equalizer::BANDS; ++i)
          used += snprintf(wsBuf + used, sizeof(wsBuf) - used,
                           "{\"id\":\"eq%u\",\"value\":%d},", i, gains[i]);
        snprintf(wsBuf + used, sizeof(wsBuf) - used,
                 "{\"id\":\"eqgain\",\"value\":%d}]}", inputGain);
#else
             snprintf (wsBuf, sizeof(wsBuf), "{\"payload\":[{\"id\":\"bass\", \"value\": %d}, {\"id\": \"middle\", \"value\": %d}, {\"id\": \"trebble\", \"value\": %d}]}", AudioSignal::clampTone(config.store.bass), AudioSignal::clampTone(config.store.middle), AudioSignal::clampTone(config.store.trebble));
#endif
        break;
      }
      case BALANCE:       snprintf (wsBuf, sizeof(wsBuf), "{\"payload\":[{\"id\": \"balance\", \"value\": %d}]}", config.store.balance); break;
      case SDINIT:        snprintf (wsBuf, sizeof(wsBuf), "{\"sdinit\": %d}", SDC_CS!=255); break;
      case GETPLAYERMODE: snprintf (wsBuf, sizeof(wsBuf), "{\"playermode\": \"%s\"}", config.getMode()==PM_SDCARD?"modesd":"modeweb"); break;
      #ifdef USE_SD
        case CHANGEMODE:    config.changeMode(config.newConfigMode); return; break;
      #endif
      default:          break;
    }
    if (strlen(wsBuf) > 0) {
      if (clientId == 0) { websocket.textAll(wsBuf); }else{ websocket.text(clientId, wsBuf); }
  #ifdef MQTT_ROOT_TOPIC
      if (clientId == 0 && (request.type == STATION || request.type == ITEM || request.type == TITLE || request.type == MODE)) mqttPublishStatus();
      if (clientId == 0 && request.type == VOLUME) mqttPublishVolume();
  #endif
    }
  }
}

void NetServer::loop() {
  if(network.status==SDREADY) return;
  if (stopForUploadPending.exchange(false)) player.sendCommand({PR_STOP, 0});
  if (playlistIndexPending.exchange(false)) config.indexPlaylist();
  if (shouldReboot) {
    delay(100);
    ESP.restart();
  }
  if (nsQueue && volumeNotificationPending.exchange(false)) {
    nsRequestParams_t update;
    update.type=VOLUME; update.clientId=0;
    if (xQueueSend(nsQueue,&update,0)!=pdTRUE) volumeNotificationPending.store(true);
  }
  processQueue();
  // This library scans connected clients to enforce the connection limit.
  // Housekeeping need not run at audio-loop frequency; messages remain immediate.
  static uint32_t lastWebSocketCleanup = 0;
  const uint32_t now = millis();
  if (uint32_t(now - lastWebSocketCleanup) >= 250) {
    lastWebSocketCleanup = now;
    if(websocket.count()>DEFAULT_MAX_WS_CLIENTS)
      RestartDiagnostics::recordUiEvent("WS cleanup: client limit exceeded");
    websocket.cleanupClients();
  }
  switch (importRequest) {
    case IMPL:    importPlaylist();  importRequest = IMDONE; break;
    case IMWIFI:  config.saveWifi(); importRequest = IMDONE; break;
    default:      break;
  }
  //processQueue();
}

#if IR_PIN!=255
void NetServer::irToWs(const char* protocol, uint64_t irvalue) {
  wsBuf[0]='\0';
  sprintf (wsBuf, "{\"ircode\": %llu, \"protocol\": \"%s\"}", irvalue, protocol);
  websocket.textAll(wsBuf);
}
void NetServer::irValsToWs() {
  if (!irRecordEnable || config.irindex < 0 || config.irindex >= IR_BUTTON_COUNT) return;
  wsBuf[0]='\0';
  sprintf (wsBuf, "{\"irvals\": [%llu, %llu, %llu]}", config.ircodes.irVals[config.irindex][0], config.ircodes.irVals[config.irindex][1], config.ircodes.irVals[config.irindex][2]);
  websocket.textAll(wsBuf);
}
#endif

void NetServer::onWsMessage(void *arg, uint8_t *data, size_t len, uint8_t clientId) {
  AwsFrameInfo *info = (AwsFrameInfo*)arg;
  if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
    // TCP-owned receive data need not include writable terminator space.
    if (!data || !len || len>129 || memchr(data,0,len)) return;
    char message[130], command[65], value[65];
    memcpy(message,data,len); message[len]='\0';
    if (config.parseWsCommand(message, command, value, sizeof(command))) {
      if (!strcmp(command,"rebootmdns") || !strcmp(command,"reboot") ||
          !strcmp(command,"boot") || !strcmp(command,"reset") ||
          !strcmp(command,"format") || !strcmp(command,"clearspiffs") ||
          !strcmp(command,"mode") || !strcmp(command,"newmode") ||
          !strcmp(command,"play") || !strcmp(command,"playstation")) {
        char event[72]; snprintf(event,sizeof(event),"WS command: %.60s",command);
        RestartDiagnostics::recordUiEvent(event);
      }
      if (strcmp(command, "ping") == 0) {
        websocket.text(clientId, "{\"pong\": 1}");
        return;
      }
      if (strcmp(command, "getperformance") == 0) {
        char status[128];
        RestartDiagnostics::performanceSnapshot(status,sizeof(status));
        websocket.text(clientId,status);
        return;
      }
      if (strcmp(command, "trebble") == 0) {
        int8_t valb = atoi(value);
        config.setTone(config.store.bass, config.store.middle, valb);
        return;
      }
      if (strcmp(command, "middle") == 0) {
        int8_t valb = atoi(value);
        config.setTone(config.store.bass, valb, config.store.trebble);
        return;
      }
      if (strcmp(command, "bass") == 0) {
        int8_t valb = atoi(value);
        config.setTone(valb, config.store.middle, config.store.trebble);
        return;
      }
      if (strcmp(command, "submitplaylistdone") == 0) {
#ifdef MQTT_ROOT_TOPIC
        //mqttplaylistticker.attach(5, mqttplaylistSend);
        timekeeper.waitAndDo(5, mqttplaylistSend);
#endif
        if (player.isRunning()) player.sendCommand({PR_PLAY, -config.lastStation()});
        return;
      }
      
      if(cmd.exec(command, value, clientId)){
        return;
      }
    }
  }
}

void NetServer::getPlaylist(uint8_t clientId) {
  char nsBuf[BUFLEN];
  snprintf(nsBuf, sizeof(nsBuf), "{\"file\": \"http://%s%s\"}", config.ipToStr(WiFi.localIP()), PLAYLIST_PATH);
  if (clientId == 0) { websocket.textAll(nsBuf); } else { websocket.text(clientId, nsBuf); }
}

int NetServer::_readPlaylistLine(File &file, char * line, size_t size){
  int bytesRead = file.readBytesUntil('\n', line, size);
  if(bytesRead>0){
    line[bytesRead] = 0;
    if(line[bytesRead-1]=='\r') line[bytesRead-1]=0;
  }
  return bytesRead;
}

static bool replaceFile(const char *source, const char *destination, const char *backup) {
  if (SPIFFS.exists(backup)) {
    if (!SPIFFS.exists(destination)) {
      if (!SPIFFS.rename(backup,destination)) return false;
    } else SPIFFS.remove(backup);
  }
  const bool hadFile = SPIFFS.exists(destination);
  if (hadFile && !SPIFFS.rename(destination, backup)) return false;
  if (!SPIFFS.rename(source, destination)) {
    if (hadFile) SPIFFS.rename(backup, destination);
    return false;
  }
  if (hadFile) SPIFFS.remove(backup);
  return true;
}

static bool replacePlaylistFile(const char *source) {
  if (!replaceFile(source, PLAYLIST_PATH, "/data/playlist.bak")) return false;
  SPIFFS.remove(INDEX_PATH);
  return true;
}

bool NetServer::importPlaylist(const char *path) {
  if (!path) path=TMP_PATH;
  if(config.getMode()==PM_SDCARD) return false;
  //player.sendCommand({PR_STOP, 0});
  File tempfile = SPIFFS.open(path, "r");
  if (!tempfile) {
    SPIFFS.remove(path);
    return false;
  }
  char linePl[BUFLEN*3];
  int sOvol;
  _readPlaylistLine(tempfile, linePl, sizeof(linePl)-1);
  if (config.parseCSV(linePl, nsBuf, nsBuf2, sOvol)) {
    tempfile.close();
    if (!replacePlaylistFile(path)) return false;
    requestOnChange(PLAYLISTSAVED, 0);
    return true;
  }
  if (config.parseJSON(linePl, nsBuf, sizeof(nsBuf), nsBuf2, sizeof(nsBuf2), sOvol)) {
    char converted[56];
    snprintf(converted, sizeof(converted), "%s.conv", path);
    File playlistfile = SPIFFS.open(converted, "w");
    if (!playlistfile) { tempfile.close(); return false; }
    snprintf(linePl, sizeof(linePl)-1, "%s\t%s\t%d", nsBuf, nsBuf2, 0);
    bool ok = playlistfile.println(linePl) > 0;
    while (tempfile.available()) {
      _readPlaylistLine(tempfile, linePl, sizeof(linePl)-1);
      if (config.parseJSON(linePl, nsBuf, sizeof(nsBuf), nsBuf2, sizeof(nsBuf2), sOvol)) {
        snprintf(linePl, sizeof(linePl)-1, "%s\t%s\t%d", nsBuf, nsBuf2, 0);
        if (playlistfile.println(linePl) == 0) ok = false;
      }
    }
    playlistfile.flush();
    if (playlistfile.getWriteError()) ok = false;
    playlistfile.close();
    tempfile.close();
    if (!ok || !replacePlaylistFile(converted)) {
      SPIFFS.remove(converted);
      return false;
    }
    SPIFFS.remove(path);
    requestOnChange(PLAYLISTSAVED, 0);
    return true;
  }
  tempfile.close();
  SPIFFS.remove(path);
  return false;
}

void NetServer::requestOnChange(requestType_e request, uint8_t clientId) {
  // Skip optional broadcasts when no browser can consume them. Requests that
  // perform playlist/mode work still run even without connected clients.
  if (clientId==0 && websocket.count()==0 &&
      (request==NRSSI || request==VOLUME || request==SDPOS || request==MODE ||
       request==TITLE || request==STATION || request==STATIONNAME || request==ITEM ||
       request==EQUALIZER || request==BALANCE || request==BITRATE)) {
#ifndef MQTT_ROOT_TOPIC
    return;
#endif
  }
  if (request==VOLUME && clientId==0) {
    volumeNotificationPending.store(true);
    return;
  }
  if(nsQueue==NULL) return;
  nsRequestParams_t nsrequest;
  nsrequest.type = request;
  nsrequest.clientId = clientId;
  (void)xQueueSend(nsQueue, &nsrequest, 0); // Status snapshots are best effort under overload.
}

void NetServer::resetQueue(){
  if(nsQueue!=NULL) xQueueReset(nsQueue);
}

void handleUpload(AsyncWebServerRequest *request, String filename, size_t index, uint8_t *data, size_t len, bool final) {
  if(request->url()=="/upload"){
    auto* status=static_cast<PlaylistUploadStatus*>(request->_tempObject);
    if (!status) {
      status=static_cast<PlaylistUploadStatus*>(calloc(1,sizeof(PlaylistUploadStatus)));
      request->_tempObject=status;
      if (!status) return;
    }
    if (!index) {
      const uint32_t maxUsed=SPIFFS.totalBytes()*68UL/100UL;
      const uint32_t used=SPIFFS.usedBytes();
      status->maxBytes=used<maxUsed ? maxUsed-used : 0;
      snprintf(status->path,sizeof(status->path),"/data/u%08lx.tmp",
               (unsigned long)playlistUploadId.fetch_add(1));
      request->_tempFile=SPIFFS.open(status->path,"w");
      if (!request->_tempFile || !status->maxBytes) status->failed=true;
    }
    if (len && !status->failed) {
      if (index!=status->written || index>status->maxBytes || len>status->maxBytes-index ||
          request->_tempFile.write(data,len)!=len) status->failed=true;
      else status->written+=len;
    }
    if (final) {
      if (request->_tempFile) {
        request->_tempFile.flush();
        if (request->_tempFile.getWriteError() || status->written!=index+len) status->failed=true;
        request->_tempFile.close();
      } else status->failed=true;
      if (status->failed) SPIFFS.remove(status->path);
    }
  }else if(request->url()=="/update"){
    if (!index) {
      AsyncWebParameter* targetParam=request->getParam("updatetarget", true);
      int target = (targetParam && targetParam->value() == "spiffs") ? U_SPIFFS : U_FLASH;
      stopForUploadPending.store(true);
      display.putRequest(NEWMODE, UPDATING);
      if (!Update.begin(UPDATE_SIZE_UNKNOWN, target)) {
        Update.printError(Serial);
        request->send(200, "text/html", updateError());
        return;
      }
    }
    if (!Update.hasError()) {
      if (Update.write(data, len) != len) {
        Update.printError(Serial);
        request->send(200, "text/html", updateError());
      }
    }
    if (final) {
      if (Update.end(true)) {
      } else {
        Update.printError(Serial);
        request->send(200, "text/html", updateError());
      }
    }
  }else if (request->url()=="/webboard") {
    auto* status=static_cast<WebUploadStatus*>(request->_tempObject);
    if (!status) {
      status=static_cast<WebUploadStatus*>(calloc(1,sizeof(WebUploadStatus)));
      request->_tempObject=status;
      if (!status) return;
    }
    if (!index) {
      stopForUploadPending.store(true);
      status->written=0;
      status->fileFailed=false;
      String spath=(filename=="playlist.csv" || filename=="wifi.csv")?"/data/":"/www/";
      // The uploader accepts basenames only.
      if (filename.length()==0 || filename.indexOf('/')>=0 || filename.indexOf('\\')>=0 || filename.indexOf("..")>=0) {
        status->fileFailed=true; status->failed=true;
        return;
      }
      const int targetLen=snprintf(status->target,sizeof(status->target),"%s%s",spath.c_str(),filename.c_str());
      if (targetLen<0 || (size_t)targetLen>=sizeof(status->target)) {
        status->fileFailed=true; status->failed=true;
        return;
      }
      const uint32_t uploadId=playlistUploadId.fetch_add(1);
      snprintf(status->temp,sizeof(status->temp),"/data/w%08lx.tmp",(unsigned long)uploadId);
      snprintf(status->backup,sizeof(status->backup),"/data/b%08lx.tmp",(unsigned long)uploadId);
      request->_tempFile=SPIFFS.open(status->temp,"w");
      if (!request->_tempFile) status->fileFailed=true;
    }
    if (len && !status->fileFailed) {
      if (index!=status->written) status->fileFailed=true;
    }
    if (len && !status->fileFailed) {
      const size_t written=request->_tempFile.write(data,len);
      status->written+=written;
      if (written!=len) status->fileFailed=true;
    }
    if (final) {
      if (request->_tempFile) {
        request->_tempFile.flush();
        if (status->written!=index+len || request->_tempFile.getWriteError()) status->fileFailed=true;
        request->_tempFile.close();
      } else status->fileFailed=true;
      if (!status->fileFailed && !replaceFile(status->temp,status->target,status->backup)) status->fileFailed=true;
      if (status->fileFailed) SPIFFS.remove(status->temp);
      else if (!WebAssetCache::refresh(filename.c_str())) status->cacheRefreshFailed=true;
      if (status->fileFailed) status->failed=true;
      if (!status->fileFailed && filename=="playlist.csv") playlistIndexPending.store(true);
    }
  }
}

void onWsEvent(AsyncWebSocket *server, AsyncWebSocketClient *client, AwsEventType type, void *arg, uint8_t *data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT: {
      char event[48]; snprintf(event,sizeof(event),"WS connect id=%u count=%u",client->id(),server->count());
      RestartDiagnostics::recordUiEvent(event);
      break;
    }
    case WS_EVT_DISCONNECT: {
      char event[48]; snprintf(event,sizeof(event),"WS disconnect id=%u count=%u",client->id(),server->count());
      RestartDiagnostics::recordUiEvent(event);
      break;
    }
    case WS_EVT_DATA: netserver.onWsMessage(arg, data, len, client->id()); break;
    case WS_EVT_PONG: break;
    case WS_EVT_ERROR: {
      const uint16_t code=arg ? *static_cast<const uint16_t*>(arg) : 0;
      char reason[40]; size_t n=data ? min(len,sizeof(reason)-1) : 0;
      if(n) memcpy(reason,data,n);
      reason[n]=0;
      char event[72]; snprintf(event,sizeof(event),"WS close code=%u %.39s",code,reason);
      RestartDiagnostics::recordUiEvent(event);
      break;
    }
  }
}
void handleNotFound(AsyncWebServerRequest * request) {
  if(request->url()=="/webboard" || request->url()=="/settings.html" ||
     request->url()=="/update.html" || request->url()=="/ir.html" ||
     request->url()==PLAYLIST_PATH) tracePageRequest(request);
#if defined(HTTP_USER) && defined(HTTP_PASS)
  if(network.status == CONNECTED || network.status == RECONNECTING)
    if (request->url() == "/logout") {
      request->send(401);
      return;
    }
    if (!request->authenticate(HTTP_USER, HTTP_PASS)) {
      return request->requestAuthentication();
    }
#endif
  if(request->url()=="/emergency") { request->send_P(200, "text/html", emergency_form); return; }
  if(request->method() == HTTP_POST && request->url()=="/webboard" && config.emptyFS) { RestartDiagnostics::recordUiEvent("HTTP redirect empty-FS webboard -> /"); request->redirect("/"); ESP.restart(); return; }
  if (request->method() == HTTP_GET) {
    if (strcmp(request->url().c_str(), PLAYLIST_PATH) == 0 || 
        strcmp(request->url().c_str(), SSIDS_PATH) == 0 || 
        strcmp(request->url().c_str(), INDEX_PATH) == 0 || 
        strcmp(request->url().c_str(), TMP_PATH) == 0 || 
        strcmp(request->url().c_str(), PLAYLIST_SD_PATH) == 0 || 
        strcmp(request->url().c_str(), INDEX_SD_PATH) == 0) {
#ifdef MQTT_ROOT_TOPIC
      if (strcmp(request->url().c_str(), PLAYLIST_PATH) == 0) while (mqttplaylistblock) vTaskDelay(5);
#endif
      if(strcmp(request->url().c_str(), PLAYLIST_PATH) == 0 && config.getMode()==PM_SDCARD){
        netserver.chunkedHtmlPage("application/octet-stream", request, PLAYLIST_SD_PATH);
      }else{
        netserver.chunkedHtmlPage("application/octet-stream", request, request->url().c_str());
      }
      return;
    }// if (strcmp(request->url().c_str(), PLAYLIST_PATH) == 0 || 
  }// if (request->method() == HTTP_GET)
  
  if (request->method() == HTTP_POST) {
    if(request->url()=="/webboard") {
      auto* status=static_cast<WebUploadStatus*>(request->_tempObject);
      const bool failed=!status || status->failed;
      const bool cacheRefreshFailed=status && status->cacheRefreshFailed;
      free(status); request->_tempObject=nullptr;
      if (failed) {
        char message[240];
        snprintf(message,sizeof(message),
          "Web upload failed: file could not be opened or fully written. SPIFFS total=%u, used=%u, free=%u bytes. No success is claimed. Check /webstatus.",
          (unsigned)SPIFFS.totalBytes(),(unsigned)SPIFFS.usedBytes(),
          (unsigned)(SPIFFS.totalBytes()-SPIFFS.usedBytes()));
        request->send(507,"text/plain",message);
      } else if (cacheRefreshFailed) {
        request->send(503,"text/plain","Files saved. Restart the radio to reload its web cache.");
      } else { RestartDiagnostics::recordUiEvent("HTTP redirect /webboard -> /"); request->redirect("/"); }
      return;
    } // <--post files from /data/www
    if(request->url()=="/upload"){ // <--upload playlist.csv or wifi.csv
      auto* status=static_cast<PlaylistUploadStatus*>(request->_tempObject);
      const bool valid=status && !status->failed && status->written && status->path[0];
      if (request->hasParam("plfile", true, true) && valid) {
        const bool imported=netserver.importPlaylist(status->path);
        if (!imported) SPIFFS.remove(status->path);
        free(status); request->_tempObject=nullptr;
        request->send(imported ? 200 : 400);
      } else if (request->hasParam("wifile", true, true) && valid) {
        SPIFFS.remove(TMP_PATH);
        const bool staged=SPIFFS.rename(status->path,TMP_PATH);
        free(status); request->_tempObject=nullptr;
        if (staged) { netserver.importRequest=IMWIFI; request->send(200); }
        else request->send(500);
      } else {
        if (status && status->path[0]) SPIFFS.remove(status->path);
        free(status); request->_tempObject=nullptr;
        request->send(400);
      }
      return;
    }
    if(request->url()=="/update"){ // <--upload firmware
      shouldReboot = !Update.hasError();
      AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", shouldReboot ? "OK" : updateError());
      if (!response) request->send(503,"text/plain","Update response unavailable");
      else { response->addHeader("Connection", "close"); request->send(response); }
      return;
    }
  }// if (request->method() == HTTP_POST)
  
  if (request->url() == "/favicon.ico") {
    request->send(200, "image/x-icon", "data:,");
    return;
  }
  if (request->url() == "/variables.js") {
    sprintf (netserver.nsBuf, "var yoVersion='%s';\nvar formAction='%s';\nvar playMode='%s';\n", YOVERSION, (network.status == CONNECTED && !config.emptyFS)?"webboard":"", (network.status == CONNECTED)?"player":"ap");
    request->send(200, "text/html", netserver.nsBuf);
    return;
  }
  if (strcmp(request->url().c_str(), "/settings.html") == 0 || strcmp(request->url().c_str(), "/update.html") == 0 || strcmp(request->url().c_str(), "/ir.html") == 0){
    //request->send_P(200, "text/html", index_html);
    AsyncWebServerResponse *response = request->beginResponse_P(200, "text/html", index_html);
    if (!response) request->send(503,"text/plain","Page unavailable; retry shortly.");
    else { response->addHeader("Cache-Control","no-cache"); request->send(response); }
    return;
  }
  if (request->method() == HTTP_GET && request->url() == "/webboard") {
    request->send_P(200, "text/html", emptyfs_html);
    return;
  }
  request->send(404, "text/plain", "Not found");
}

void handleIndex(AsyncWebServerRequest * request) {
  tracePageRequest(request);
  if(config.emptyFS){
    if(request->url()=="/" && request->method() == HTTP_GET ) { request->send_P(200, "text/html", emptyfs_html); return; }
    if(request->url()=="/" && request->method() == HTTP_POST) {
      if(request->arg("ssid")!="" && request->arg("pass")!=""){
        netserver.nsBuf[0]='\0';
        snprintf(netserver.nsBuf, sizeof(netserver.nsBuf), "%s\t%s", request->arg("ssid").c_str(), request->arg("pass").c_str());
        RestartDiagnostics::recordUiEvent("HTTP redirect setup -> /"); request->redirect("/");
        config.saveWifiFromNextion(netserver.nsBuf);
        return;
      }
      RestartDiagnostics::recordUiEvent("HTTP redirect setup -> /"); request->redirect("/");
      ESP.restart();
      return;
    }
    request->send(404, "text/plain", "Not found");
    return;
  } // end if(config.emptyFS)
#if defined(HTTP_USER) && defined(HTTP_PASS)
  if(network.status == CONNECTED || network.status == RECONNECTING)
    if (!request->authenticate(HTTP_USER, HTTP_PASS)) {
      return request->requestAuthentication();
    }
#endif
  if (strcmp(request->url().c_str(), "/") == 0 && request->params() == 0) {
    if(network.status == CONNECTED) {
      AsyncWebServerResponse *response = request->beginResponse_P(200, "text/html", index_html);
      if (!response) request->send(503,"text/plain","Page unavailable; retry shortly.");
      else { response->addHeader("Cache-Control","no-cache"); request->send(response); }
      //request->send_P(200, "text/html", index_html); 
    } else { RestartDiagnostics::recordUiEvent("HTTP redirect / -> /settings.html"); request->redirect("/settings.html"); }
    return;
  }
  if(network.status == CONNECTED){
    int paramsNr = request->params();
    if(paramsNr==1){
      AsyncWebParameter* p = request->getParam(0);
      if(cmd.exec(p->name().c_str(),p->value().c_str())) {
        if(p->name()=="reset" || p->name()=="clearspiffs") { RestartDiagnostics::recordUiEvent("HTTP redirect command -> /"); request->redirect("/"); }
        if(p->name()=="clearspiffs") { delay(100); ESP.restart(); }
        request->send(200, "text/plain", "");
        return;
      }
    }
    if (request->hasArg("trebble") && request->hasArg("middle") && request->hasArg("bass")) {
      config.setTone(request->getParam("bass")->value().toInt(), request->getParam("middle")->value().toInt(), request->getParam("trebble")->value().toInt());
      request->send(200, "text/plain", "");
      return;
    }
    if (request->hasArg("sleep")) {
      int sford = request->getParam("sleep")->value().toInt();
      int safterd = request->hasArg("after")?request->getParam("after")->value().toInt():0;
      if(sford > 0 && safterd >= 0){ request->send(200, "text/plain", ""); config.sleepForAfter(sford, safterd); return; }
    }
    request->send(404, "text/plain", "Not found");
    
  }else{
    request->send(404, "text/plain", "Not found");
  }
}
