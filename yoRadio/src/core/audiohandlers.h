#ifndef AUDIOHANDLERS_H
#define AUDIOHANDLERS_H
#include <stdint.h>
#include "../displays/tools/l10n.h"

//=============================================//
//              Audio handlers                 //
//=============================================//

void audio_info(const char *info) {
  if(player.lockOutput) return;
  const bool hlsStarted=!strcmp(info, "HLS playback started");
  if ((!strcmp(info, "Ogg-FLAC playback started") || hlsStarted) &&
      !strcmp(config.station.title, LANG::const_PlConnect))
    config.setTitle(config.station.name);
  if(hlsStarted) {
    // The first bitrate callback can precede format discovery. Force a fresh
    // snapshot even when the numeric bitrate/rate/depth have not changed.
    display.putRequest(DBITRATE);
    netserver.requestOnChange(BITRATE,0);
    netserver.requestOnChange(MODE,0);
  }
  #ifdef USE_NEXTION
    nextion.audioinfo(info);
  #endif
  if (strncmp(info, "format is aac", 13) == 0) {
    const auto format = info[13] == 's' ? BF_AACS : info[13] == '+' ? BF_AACP : BF_AAC;
    if(config.configFmt != format) {
      config.setBitrateFormat(format);
      display.putRequest(DBITRATE);
      netserver.requestOnChange(BITRATE,0);
    }
  }
  if (strstr(info, "format is opus") != NULL) { config.setBitrateFormat(BF_OPUS); display.putRequest(DBITRATE); }
  if (strstr(info, "format is vorbis") != NULL) { config.setBitrateFormat(BF_VORBIS); display.putRequest(DBITRATE); }
  if (strstr(info, "format is flac") != NULL) { config.setBitrateFormat(BF_FLAC); display.putRequest(DBITRATE); }
  if (strstr(info, "format is mp3")  != NULL) { config.setBitrateFormat(BF_MP3); display.putRequest(DBITRATE); }
  if (strstr(info, "format is wav")  != NULL) { config.setBitrateFormat(BF_WAV); display.putRequest(DBITRATE); }
  if (strstr(info, "skip metadata") != NULL) config.setTitle(config.station.name);
  if (strstr(info, "Account already in use") != NULL || strstr(info, "HTTP/1.0 401") != NULL) {
    player.setError(info);
    
  }
  char* ici; char b[20]={0};
  if ((ici = strstr(info, "BitRate: ")) != NULL) {
    strlcpy(b, ici + 9, sizeof(b));
    audio_bitrate(b);
  }
}

void audio_bitrate(const char *info)
{
  const uint16_t bitrate = atoi(info) / 1000;
  static uint32_t lastSampleRate=0;static uint8_t lastBitDepth=0;
  uint32_t sampleRate=0;uint8_t bitDepth=0;
#if I2S_DOUT!=255 || I2S_INTERNAL
  sampleRate=player.getPlaybackSampleRate();bitDepth=player.getPlaybackBitDepth();
#endif
  if(config.station.bitrate==bitrate && lastSampleRate==sampleRate && lastBitDepth==bitDepth) return;
  lastSampleRate=sampleRate;lastBitDepth=bitDepth;
  config.station.bitrate = bitrate;
  display.putRequest(DBITRATE);
  #ifdef USE_NEXTION
    nextion.bitrate(config.station.bitrate);
  #endif
  netserver.requestOnChange(BITRATE, 0);
}

bool printable(const char *info) {
  if(L10N_LANGUAGE!=RU) return true;
  bool p = true;
  for (int c = 0; c < strlen(info); c++)
  {
    if ((uint8_t)info[c] > 0x7e || (uint8_t)info[c] < 0x20) p = false;
  }
  if (!p) p = (uint8_t)info[0] >= 0xC2 && (uint8_t)info[1] >= 0x80 && (uint8_t)info[1] <= 0xBF;
  return p;
}

void audio_showstation(const char *info) {
  bool p = printable(info) && (strlen(info) > 0);(void)p;
  if(player.remoteStationName){
    config.setStation(p?info:config.station.name);
    display.putRequest(NEWSTATION);
    netserver.requestOnChange(STATION, 0);
  }
}

void audio_showstreamtitle(const char *info) {
  if (strstr(info, "Account already in use") != NULL || strstr(info, "HTTP/1.0 401") != NULL || strstr(info, "HTTP/1.1 401") != NULL) player.setError(info);
  bool p = printable(info) && (strlen(info) > 0);
  #ifdef DEBUG_TITLES
    config.setTitle(DEBUG_TITLES);
  #else
    config.setTitle(p?info:config.station.name);
  #endif
}

void audio_unsupported(const char *detail) {
  player.setUnsupportedFormat(detail);
}

void audio_error(const char *info) {
  player.setError(info);
}

void audio_id3artist(const char *info){
  if(printable(info)) config.setStation(info);
  display.putRequest(NEWSTATION);
  netserver.requestOnChange(STATION, 0);
}

void audio_id3album(const char *info){
  if(player.lockOutput) return;
  if(printable(info)){
    if(strlen(config.station.title)==0){
      config.setTitle(info);
    }else{
      char tmp[BUFLEN+3];
      snprintf(tmp, BUFLEN+3, "%s - %s", config.station.title, info);
      config.setTitle(tmp);
    }
  }
}

void audio_id3title(const char *info){
  audio_id3album(info);
}

void audio_beginSDread(){
  config.setTitle("");
}


void audio_eof_mp3(const char *info){  //end of file
    config.sdResumePos = 0;
    player.next();
}

void audio_eof_stream(const char *info){
  player.sendCommand({PR_STOP, 0});
  if(!player.resumeAfterUrl) return;
  if (config.getMode()==PM_WEB){
    player.sendCommand({PR_PLAY, config.lastStation()});
  }else{
    player.setResumeFilePos(config.sdResumePos);
    player.sendCommand({PR_PLAY, config.lastStation()});
  }
}

void audio_progress(uint32_t startpos, uint32_t dataSize){
  player.sd_min = startpos;
  player.sd_max = dataSize > UINT32_MAX - startpos ? UINT32_MAX : startpos + dataSize;
  netserver.requestOnChange(SDLEN, 0);
}

#endif
