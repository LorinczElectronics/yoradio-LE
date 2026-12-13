#include "Arduino.h"
#include "esp_log.h"
#include "esp32-hal-uart.h"
#include "core/visualizer.h"
#include "core/equalizer.h"
#include "core/neopixels.h"
#include "core/auto_sleep.h"
#include "core/restart_diagnostics.h"
#include "core/tls_memory.h"
#include "core/options.h"
#include "core/config.h"
#include "pluginsManager/pluginsManager.h"
#include "core/player.h"
#include "core/display.h"
#include "core/network.h"
#include "core/netserver.h"
#include "core/controls.h"
//#include "core/mqtt.h"
#include "core/optionschecker.h"
#include "core/timekeeper.h"
#ifdef USE_NEXTION
#include "displays/nextion.h"
#endif

#if USE_OTA
#if ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
#include <NetworkUdp.h>
#else
#include <WiFiUdp.h>
#endif
#include <ArduinoOTA.h>
#endif

#if DSP_HSPI || TS_HSPI || VS_HSPI
SPIClass  SPI2(HSPI);
#endif

extern __attribute__((weak)) void yoradio_on_setup();

#if USE_OTA
void setupOTA(){
  if(strlen(config.store.mdnsname)>0)
    ArduinoOTA.setHostname(config.store.mdnsname);
#ifdef OTA_PASS
  ArduinoOTA.setPassword(OTA_PASS);
#endif
  ArduinoOTA
    .onStart([]() {
      player.sendCommand({PR_STOP, 0});
      display.putRequest(NEWMODE, UPDATING);
    })
    .onEnd([]() {
      ESP.restart();
    });
  ArduinoOTA.begin();
}
#endif

void waitForDisplay() {
  const uint32_t started=millis();
  while(!display.ready() && !display.startupFailed() && uint32_t(millis()-started)<10000) delay(10);
}

void setup() {
  // No application console. Retained crash dumps remain available on the web.
  uartSetDebug(nullptr);
  esp_log_level_set("*", ESP_LOG_NONE);
  TlsMemory::begin();
  RestartDiagnostics::begin();
  if(REAL_LEDBUILTIN!=255) pinMode(REAL_LEDBUILTIN, OUTPUT);
  if (yoradio_on_setup) yoradio_on_setup();
  pm.on_setup();
  config.init();
  NeoPixels::begin();
  AutoSleep::begin();
  display.init();
  player.init();
#if DSP_MODEL==DSP_SSD1322
  Visualizer::begin();
#endif
  network.begin();
  if (network.status != CONNECTED && network.status!=SDREADY && network.status!=RECONNECTING) {
    netserver.begin();
    initControls();
    display.putRequest(DSP_START);
    waitForDisplay();
    return;
  }
  if(SDC_CS!=255) {
    display.putRequest(WAITFORSD, 0);
  }
  config.initPlaylistMode();
  netserver.begin();
  initControls();
  display.putRequest(DSP_START);
  waitForDisplay();
  #if USE_OTA
    setupOTA();
  #endif
  if (config.getMode()==PM_SDCARD) player.initHeaders(config.station.url);
  player.lockOutput=false;
  if (config.store.smartstart == 1) {
    player.sendCommand({PR_PLAY, config.lastStation()});
  }
  pm.on_end_setup();
}

void loop() {
#if DSP_MODEL==DSP_SSD1322
  Visualizer::service(); // Also release FFT resources when stopped or offline.
#endif
  Equalizer::loop();
#if DSP_MODEL==DSP_SSD1322
  NeoPixels::loop(display.standbyClockActive());
#else
  NeoPixels::loop();
#endif
  timekeeper.loop1();
  network.service();
  if (network.status == CONNECTED || network.status==SDREADY || network.status==RECONNECTING) {
    player.loop();
#if USE_OTA
    ArduinoOTA.handle();
#endif
  }
  loopControls();
  #ifdef NETSERVER_LOOP1
  netserver.loop();
  #endif
}

#include "core/audiohandlers.h"
