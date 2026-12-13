#include "Arduino.h"
#include "options.h"
#include "WiFi.h"
#include "time.h"
#include "config.h"
#include "display.h"
#include "player.h"
#include "network.h"
#include "netserver.h"
#include "neopixels.h"
#include "timekeeper.h"
#include "../pluginsManager/pluginsManager.h"
#include "../displays/dspcore.h"
#include "../displays/widgets/widgets.h"
#include "../displays/widgets/pages.h"
#if DSP_MODEL==DSP_SSD1322
#include "../displays/widgets/studio_volume.h"
#include "../audioI2S/graphic_eq.h"
#include "equalizer.h"
#include "visualizer.h"
#endif
#include "../displays/tools/l10n.h"

Display display;
#ifdef USE_NEXTION
#include "../displays/nextion.h"
Nextion nextion;
#endif

#ifndef CORE_STACK_SIZE
  #define CORE_STACK_SIZE  1024*4
#endif
#ifndef DSP_TASK_PRIORITY
  #define DSP_TASK_PRIORITY  2
#endif
#ifndef DSP_TASK_CORE_ID
  #define DSP_TASK_CORE_ID  0
#endif
#ifndef DSP_TASK_DELAY
  #define DSP_TASK_DELAY pdMS_TO_TICKS(10) // cap for 50 fps
#endif

#define DSP_QUEUE_TICKS 0

#ifndef DSQ_SEND_DELAY
  //#define DSQ_SEND_DELAY portMAX_DELAY
  #define DSQ_SEND_DELAY  pdMS_TO_TICKS(200)
#endif

QueueHandle_t displayQueue;

static void loopDspTask(void * pvParameters){
  while(true){
    NeoPixels::startupTick();
  #ifndef DUMMYDISPLAY
    if(displayQueue==NULL) break;
    if(timekeeper.loop0()){
      display.loop();
    #ifndef NETSERVER_LOOP1
      netserver.loop();
    #endif
    }
  #else
    timekeeper.loop0();
    #ifndef NETSERVER_LOOP1
      netserver.loop();
    #endif
  #endif
    vTaskDelay(DSP_TASK_DELAY);
  }
  vTaskDelete( NULL );
}

bool Display::_createDspTask(){
  return xTaskCreatePinnedToCore(loopDspTask, "DspTask", CORE_STACK_SIZE,  NULL,
                                 DSP_TASK_PRIORITY, NULL, DSP_TASK_CORE_ID)==pdPASS;
}

#ifndef DUMMYDISPLAY
//============================================================================================================================
DspCore dsp;
#if DSP_MODEL==DSP_SSD1322
static Page standbyClockPage;
static Page equalizerPage, displaySettingsPage;
static constexpr uint16_t standbyChoices[] = {0, 60, 180, 600};
static constexpr int displaySettingCount = 7;
#endif

Page *pages[] = { new Page(), new Page(), new Page(), new Page() };

#if !((DSP_MODEL==DSP_ST7735 && DTYPE==INITR_BLACKTAB) || DSP_MODEL==DSP_ST7789 || DSP_MODEL==DSP_ST7796 || DSP_MODEL==DSP_ILI9488 \
 || DSP_MODEL==DSP_ILI9486 || DSP_MODEL==DSP_ILI9341 || DSP_MODEL==DSP_ILI9225 || DSP_MODEL==DSP_ST7789_170 || DSP_MODEL==DSP_SSD1322)
  #undef  BITRATE_FULL
  #define BITRATE_FULL     false
#endif


void returnPlayer(){
  display.putRequest(NEWMODE, PLAYER);
}

Display::~Display() {
  delete _pager;
#if DSP_MODEL==DSP_SSD1322
  delete _studioVolumePage;
#endif
  delete _footer;
  delete _plwidget;
  delete _nums;
  delete _clock;
  delete _meta;
  delete _title1;
  delete _title2;
  delete _plcurrent;
}

void Display::init() {
#ifdef USE_NEXTION
  nextion.begin();
#endif
#if LIGHT_SENSOR!=255
  analogSetAttenuation(ADC_0db);
#endif
  _bootStep = 0;
  dsp.initDisplay();
  displayQueue=NULL;
  displayQueue = xQueueCreate( 5, sizeof( requestParams_t ) );
  if(!displayQueue){ _startupFailed=true; return; }
  _pager = new Pager();
  _footer = new Page();
  _plwidget = new PlayListWidget();
  _nums = new NumWidget();
  _clock = new ClockWidget();
  _meta = new ScrollWidget();
  _title1 = new ScrollWidget();
  _plcurrent = new ScrollWidget();
  if(!_createDspTask()){
    vQueueDelete(displayQueue);
    displayQueue=NULL;
    _startupFailed=true;
  }
}

uint16_t Display::width(){ return dsp.width(); }
uint16_t Display::height(){ return dsp.height(); }
#if TIME_SIZE>19
  #if DSP_MODEL==DSP_SSD1322
    #define BOOT_PRG_COLOR    WHITE
    #define BOOT_TXT_COLOR    WHITE
    #define PINK              WHITE
  #elif DSP_MODEL==DSP_SSD1327
    #define BOOT_PRG_COLOR    0x07
    #define BOOT_TXT_COLOR    0x3f
    #define PINK              0x02
  #else
    #define BOOT_PRG_COLOR    0xE68B
    #define BOOT_TXT_COLOR    0xFFFF
    #define PINK              0xF97F
  #endif
#endif

void Display::_bootScreen(){
  _boot = new Page();
  _boot->addWidget(new ProgressWidget(bootWdtConf, bootPrgConf, BOOT_PRG_COLOR, 0));
  _bootstring = (TextWidget*) &_boot->addWidget(new TextWidget(bootstrConf, 50, true, BOOT_TXT_COLOR, 0));
  _pager->addPage(_boot);
  _pager->setPage(_boot, true);
  dsp.drawLogo(bootLogoTop);
  _bootStep = 1;
}

void Display::_buildPager(){
  _meta->init("*", metaConf, config.theme.meta, config.theme.metabg);
  _title1->init("*", title1Conf, config.theme.title1, config.theme.background);
  _clock->init(clockConf, 0, 0);
  #if DSP_MODEL==DSP_NOKIA5110
    _plcurrent->init("*", playlistConf, 0, 1);
  #else
    _plcurrent->init("*", playlistConf, config.theme.plcurrent, config.theme.plcurrentbg);
  #endif
  _plwidget->init(_plcurrent);
  #if !defined(DSP_LCD)
    _plcurrent->moveTo({TFT_FRAMEWDT, (uint16_t)(_plwidget->currentTop()), (int16_t)playlistConf.width});
  #endif
  #ifndef HIDE_TITLE2
    _title2 = new ScrollWidget("*", title2Conf, config.theme.title2, config.theme.background);
  #endif
  #if !defined(DSP_LCD) && DSP_MODEL!=DSP_NOKIA5110
    _plbackground = new FillWidget(playlBGConf, config.theme.plcurrentfill);
    #if DSP_INVERT_TITLE || defined(DSP_OLED)
      _metabackground = new FillWidget(metaBGConf, config.theme.metafill);
    #else
      _metabackground = new FillWidget(metaBGConfInv, config.theme.metafill);
    #endif
  #endif
  #if DSP_MODEL==DSP_NOKIA5110
    _plbackground = new FillWidget(playlBGConf, 1);
    //_metabackground = new FillWidget(metaBGConf, 1);
  #endif
  #ifndef HIDE_VU
    _vuwidget = new VuWidget(vuConf, bandsConf, config.theme.vumax, config.theme.vumin, config.theme.background);
  #endif
  #ifndef HIDE_VOLBAR
    _volbar = new SliderWidget(volbarConf, config.theme.volbarin, config.theme.background, 254, config.theme.volbarout);
  #endif
  #ifndef HIDE_HEAPBAR
    _heapbar = new SliderWidget(heapbarConf, config.theme.buffer, config.theme.background, psramInit()?300000:1600 * config.store.abuff);
  #endif
  #ifndef HIDE_VOL
    _voltxt = new TextWidget(voltxtConf, 10, false, config.theme.vol, config.theme.background);
  #endif
  #ifndef HIDE_IP
    _volip = new TextWidget(iptxtConf, 30, false, config.theme.ip, config.theme.background);
  #endif
  #ifndef HIDE_RSSI
    _rssi = new TextWidget(rssiConf, 20, false, config.theme.rssi, config.theme.background);
  #endif
  _nums->init(numConf, 10, false, config.theme.digit, config.theme.background);
  
  if(_volbar)   _footer->addWidget( _volbar);
  if(_voltxt)   _footer->addWidget( _voltxt);
  if(_volip)    _footer->addWidget( _volip);
  if(_rssi)     _footer->addWidget( _rssi);
  if(_heapbar)  _footer->addWidget( _heapbar);
  
  if(_metabackground) pages[PG_PLAYER]->addWidget( _metabackground);
  pages[PG_PLAYER]->addWidget(_meta);
  pages[PG_PLAYER]->addWidget(_title1);
  if(_title2) pages[PG_PLAYER]->addWidget(_title2);
  #if BITRATE_FULL
    _fullbitrate = new BitrateWidget(fullbitrateConf, config.theme.bitrate, config.theme.background);
    pages[PG_PLAYER]->addWidget( _fullbitrate);
  #else
    _bitrate = new TextWidget(bitrateConf, 30, false, config.theme.bitrate, config.theme.background);
    pages[PG_PLAYER]->addWidget( _bitrate);
  #endif
  if(_vuwidget) pages[PG_PLAYER]->addWidget( _vuwidget);
  pages[PG_PLAYER]->addWidget(_clock);
  pages[PG_SCREENSAVER]->addWidget(_clock);
  pages[PG_PLAYER]->addPage(_footer);

  if(_metabackground) pages[PG_DIALOG]->addWidget( _metabackground);
  pages[PG_DIALOG]->addWidget(_meta);
  pages[PG_DIALOG]->addWidget(_nums);
  
  #if !defined(DSP_LCD) && DSP_MODEL!=DSP_NOKIA5110
    pages[PG_DIALOG]->addPage(_footer);
  #endif
  #if !defined(DSP_LCD)
  if(_plbackground) {
    pages[PG_PLAYLIST]->addWidget( _plbackground);
    _plbackground->setHeight(_plwidget->itemHeight());
    _plbackground->moveTo({0,(uint16_t)(_plwidget->currentTop()-playlistConf.widget.textsize*2), (int16_t)playlBGConf.width});
  }
  #endif
  pages[PG_PLAYLIST]->addWidget(_plcurrent);
  pages[PG_PLAYLIST]->addWidget(_plwidget);
  for(const auto& p: pages) _pager->addPage(p);
#if DSP_MODEL==DSP_SSD1322
  // An isolated page keeps player/footer widgets from drawing over the popup.
  if(!_studioVolumePage) {
    _pager->addPage(&standbyClockPage);
    _pager->addPage(&equalizerPage);
    _pager->addPage(&displaySettingsPage);
    _studioVolumePage=new Page();
    _studioVolumePage->setActive(false);
    _pager->addPage(_studioVolumePage);
  }
#endif
}

void Display::_apScreen() {
  #ifndef DSP_LCD
    _boot = new Page();
    #if DSP_MODEL!=DSP_NOKIA5110
      #if DSP_INVERT_TITLE || defined(DSP_OLED)
      _boot->addWidget(new FillWidget(metaBGConf, config.theme.metafill));
      #else
      _boot->addWidget(new FillWidget(metaBGConfInv, config.theme.metafill));
      #endif
    #endif
    ScrollWidget *bootTitle = (ScrollWidget*) &_boot->addWidget(new ScrollWidget("*", apTitleConf, config.theme.meta, config.theme.metabg));
    bootTitle->setText("ёRadio AP Mode");
    TextWidget *apname = (TextWidget*) &_boot->addWidget(new TextWidget(apNameConf, 30, false, config.theme.title1, config.theme.background));
    apname->setText(LANG::apNameTxt);
    TextWidget *apname2 = (TextWidget*) &_boot->addWidget(new TextWidget(apName2Conf, 30, false, config.theme.clock, config.theme.background));
    apname2->setText(apSsid);
    TextWidget *appass = (TextWidget*) &_boot->addWidget(new TextWidget(apPassConf, 30, false, config.theme.title1, config.theme.background));
    appass->setText(LANG::apPassTxt);
    TextWidget *appass2 = (TextWidget*) &_boot->addWidget(new TextWidget(apPass2Conf, 30, false, config.theme.clock, config.theme.background));
    appass2->setText(apPassword);
    ScrollWidget *bootSett = (ScrollWidget*) &_boot->addWidget(new ScrollWidget("*", apSettConf, config.theme.title2, config.theme.background));
    bootSett->setText(config.ipToStr(WiFi.softAPIP()), LANG::apSettFmt);
    _pager->addPage(_boot);
    _pager->setPage(_boot);
  #else
    dsp.apScreen();
  #endif
}

void Display::_start() {
  NeoPixels::endStartup();
  if(_boot) {
    Page* page = _boot;
    _boot = nullptr;
    _bootstring = nullptr;
    _pager->removePage(page);
  }
  #ifdef USE_NEXTION
    nextion.wake();
  #endif
  if (network.status != CONNECTED && network.status != SDREADY) {
    _apScreen();
    #ifdef USE_NEXTION
      nextion.apScreen();
    #endif
    _bootStep = 2;
    return;
  }
  #ifdef USE_NEXTION
    //nextion.putcmd("page player");
    nextion.start();
  #endif
  _buildPager();
  _mode = PLAYER;
  config.setTitle(LANG::const_PlReady);
  
  if(_heapbar)  _heapbar->lock(!config.store.audioinfo);
  

  if(_vuwidget) _vuwidget->lock();
  if(_rssi)     _setRSSI(WiFi.RSSI());
  #ifndef HIDE_IP
    if(_volip) _volip->setText(config.ipToStr(WiFi.localIP()), iptxtFmt);
  #endif
  _pager->setPage( pages[PG_PLAYER]);
  _volume();
  _station();
  _time(false);
  _bootStep = 2;
  pm.on_display_player();
}

void Display::_showDialog(const char *title){
  dsp.setScrollId(NULL);
  _pager->setPage( pages[PG_DIALOG]);
  #ifdef META_MOVE
    _meta->moveTo(metaMove);
  #endif
#if DSP_MODEL==DSP_SSD1322
  if (_mode==UPDATING) {
    _nums->setText("");
    _meta->setText("");
    dsp.setFont();
    dsp.setTextSize(metaConf.widget.textsize);
    int16_t left,top;
    uint16_t textWidth,textHeight;
    dsp.getTextBounds(title,0,0,&left,&top,&textWidth,&textHeight);
    const uint16_t centeredTop=(dsp.height()-textHeight)/2-top;
    _meta->moveTo({0,centeredTop,static_cast<int16_t>(dsp.width())});
  }
#endif
  _meta->setAlign(WA_CENTER);
  _meta->setText(title);
}

void Display::_swichMode(displayMode_e newmode) {
  #ifdef USE_NEXTION
    //nextion.swichMode(newmode);
    nextion.putRequest({NEWMODE, newmode});
  #endif
  if(network.status!=CONNECTED && network.status!=SDREADY) return;
  if(newmode==VOL) NeoPixels::keepRing(false); // Physical right knob.
  else if(newmode==STATIONS) NeoPixels::keepRing(true); // Physical left knob.
  else NeoPixels::restoreRings();
  if(newmode==_mode) {_touchMenuTimeout();return;}
#if DSP_MODEL==DSP_SSD1322
  if(newmode==VOL && !_studioVolumePage) return;
  if (_mode==UPDATING) _meta->moveBack();
  if (newmode!=SCREENSAVER) {
    _standbyClockActive.store(false);
    _standbyTiming = false;
  }
#endif
  _mode = newmode;
  timekeeper.cancelReturnPlayer(); // A previous dialog must not close a new menu.
  _menuTimeout.cancel();
  _touchMenuTimeout();
#if DSP_MODEL==DSP_SSD1322
  // Keep RSSI on playback, but hide it on volume and firmware update screens.
  if (_rssi) _rssi->lock(newmode==VOL || newmode==UPDATING);
#endif
  dsp.setScrollId(NULL);
  if (newmode == PLAYER) {
    if(player.isRunning())
      if(clockMove.width<0) _clock->moveBack(); else _clock->moveTo(clockMove);
    else
      _clock->moveBack();
    #ifdef DSP_LCD
      dsp.clearDsp();
    #endif
    numOfNextStation = 0;
    #ifdef META_MOVE
      _meta->moveBack();
    #endif
    _meta->setAlign(metaConf.widget.align);
    _meta->setText(config.station.name);
    _nums->setText("");
    config.isScreensaver = false;
    _pager->setPage( pages[PG_PLAYER]);
    config.setDspOn(config.store.dspon, false);
    pm.on_display_player();
  }
  if (newmode == SCREENSAVER || newmode == SCREENBLANK) {
    config.isScreensaver = true;
#if DSP_MODEL==DSP_SSD1322
    if (newmode == SCREENSAVER && _standbyClockActive.load()) {
      _pager->setPage(&standbyClockPage);
      _drawStandbyClock(true);
      return;
    }
#endif
    _pager->setPage( pages[PG_SCREENSAVER]);
    if (newmode == SCREENBLANK) {
      //dsp.clearClock();
      _clock->clear();
      config.setDspOn(false, false);
    }
  }else{
    config.screensaverTicks=SCREENSAVERSTARTUPDELAY;
    config.screensaverPlayingTicks=SCREENSAVERSTARTUPDELAY;
    config.isScreensaver = false;
  }
  if (newmode == VOL) {
#if DSP_MODEL==DSP_SSD1322
    _pager->setPage(_studioVolumePage);
    _drawStudioVolume();
    _touchMenuTimeout();
#else
    #ifndef HIDE_IP
      _showDialog(LANG::const_DlgVolume);
    #else
      _showDialog(config.ipToStr(WiFi.localIP()));
    #endif
    _nums->setText(config.store.volume, numtxtFmt);
#endif
  }
#if DSP_MODEL==DSP_SSD1322
  if (newmode == EQMENU) {
    _eqSelected=0;
    _pager->setPage(&equalizerPage);
    _drawEqualizer(true);
  } else if (newmode == DISPLAYLIGHTS) {
    _displaySetting=0;
    _pager->setPage(&displaySettingsPage);
    _drawDisplaySettings(true);
  }
#endif
  if (newmode == LOST)      _showDialog(LANG::const_DlgLost);
  if (newmode == UPDATING)  _showDialog(LANG::const_DlgUpdate);
  if (newmode == SLEEPING)  _showDialog("SLEEPING");
  if (newmode == SDCHANGE)  _showDialog(LANG::const_waitForSD);
  if (newmode == INFO || newmode == SETTINGS || newmode == TIMEZONE || newmode == WIFI) _showDialog(LANG::const_DlgNextion);
  if (newmode == NUMBERS) _showDialog("");
  if (newmode == STATIONS) {
    _pager->setPage( pages[PG_PLAYLIST]);
    _plcurrent->setText("");
    currentPlItem = config.lastStation();
    _drawPlaylist();
  }
  
}

void Display::resetQueue(){
  if(displayQueue!=NULL) xQueueReset(displayQueue);
}

void Display::_drawPlaylist() {
  if(_mode!=STATIONS) return;
  _touchMenuTimeout();
  _plwidget->drawPlaylist(currentPlItem);
}

void Display::_drawNextStationNum(uint16_t num) {
  timekeeper.waitAndReturnPlayer(30);
  _meta->setText(config.stationByNum(num));
  _nums->setText(num, "%d");
}

bool Display::tryPutRequest(displayRequestType_e type, int payload) {
  if (displayQueue==NULL) return false;
  requestParams_t request;
  request.type=type;
  request.payload=payload;
  const bool queued=xQueueSend(displayQueue,&request,0)==pdTRUE;
#ifdef USE_NEXTION
  if (queued) nextion.putRequest(request);
#endif
  return queued;
}

void Display::putRequest(displayRequestType_e type, int payload){
  if(displayQueue==NULL) return;
  requestParams_t request;
  request.type = type;
  request.payload = payload;
  xQueueSend(displayQueue, &request, DSQ_SEND_DELAY);
  #ifdef USE_NEXTION
    nextion.putRequest(request);
  #endif
}

void Display::_layoutChange(bool played){
  if(config.store.vumeter && _vuwidget){
    if(played){
      if(_vuwidget) _vuwidget->unlock();
      //_clock->moveTo(clockMove);
      if(clockMove.width<0) _clock->moveBack(); else _clock->moveTo(clockMove);
    }else{
      if(_vuwidget) if(!_vuwidget->locked()) _vuwidget->lock();
      _clock->moveBack();
    }
  }else{
    if(played){
      if(clockMove.width<0) _clock->moveBack(); else _clock->moveTo(clockMove);
      //_clock->moveBack();
    }else{
      _clock->moveBack();
    }
  }
}

void Display::loop() {
  if(_bootStep==0) {
    _pager->begin();
    _bootScreen();
    return;
  }
  if(displayQueue==NULL || _locked) return;
#if DSP_MODEL==DSP_SSD1322
  dsp.setMasterCurrent(config.oledMasterCurrent());
  if (_fullbitrate) _fullbitrate->setClipping(GraphicEq::clippingRecently());
#endif
  _pager->loop();
  if (uint32_t(millis()-_lastVolumeDraw)>=40 && _volumeDirty.exchange(false)) {
    _lastVolumeDraw=millis();
    _volume();
  }
#ifdef USE_NEXTION
  nextion.loop();
#endif
  requestParams_t request;
  if(xQueueReceive(displayQueue, &request, DSP_QUEUE_TICKS)){
    bool pm_result = true;
    pm.on_display_queue(request, pm_result);
    if(pm_result)
      switch (request.type){
        case NEWMODE: _swichMode((displayMode_e)request.payload); break;
#if DSP_MODEL==DSP_SSD1322
        case MENUSELECT:
          if (_mode==EQMENU) {
            constexpr int columns = Equalizer::BANDS + 2;
            _eqSelected = (_eqSelected + columns + request.payload % columns) % columns;
            _touchMenuTimeout();
          } else if (_mode==DISPLAYLIGHTS) {
            _displaySetting = constrain(int(_displaySetting) + request.payload, 0, displaySettingCount - 1);
            _touchMenuTimeout();
          }
          break;
        case MENUADJUST:
          if (_mode==EQMENU) _adjustEqualizer(request.payload);
          else if (_mode==DISPLAYLIGHTS) _adjustDisplaySetting(request.payload);
          break;
#endif
        case CLOSEPLAYLIST: player.sendCommand({PR_PLAY, request.payload}); break;
        case CLOCK: 
          if(_mode==PLAYER || _mode==SCREENSAVER) _time(request.payload==1); 
          /*#ifdef USE_NEXTION
            if(_mode==TIMEZONE) nextion.localTime(network.timeinfo);
            if(_mode==INFO)     nextion.rssi();
          #endif*/
          break;
        case NEWTITLE: _title(); break;
        case NEWSTATION: _station(); break;
        case NEXTSTATION: _drawNextStationNum(request.payload); break;
        case DRAWPLAYLIST: _drawPlaylist(); break;
        case DRAWVOL: _volume(); break;
        case DBITRATE: {
            char buf[20]; 
            snprintf(buf, 20, bitrateFmt, config.station.bitrate); 
            if(_bitrate) { _bitrate->setText(config.station.bitrate==0?"":buf); } 
            if(_fullbitrate) { 
              _fullbitrate->setAudioInfo(config.station.bitrate, config.configFmt);
            } 
          }
          break;
        case AUDIOINFO: if(_heapbar)  { _heapbar->lock(!config.store.audioinfo); _heapbar->setValue(player.inBufferFilled()); } break;
        case SHOWVUMETER: {
          if(_vuwidget){
            _vuwidget->lock(!config.store.vumeter); 
            _layoutChange(player.isRunning());
          }
          break;
        }
        case BOOTSTRING: {
          if(_bootstring) _bootstring->setText(config.ssids[request.payload].ssid, LANG::bootstrFmt);
          /*#ifdef USE_NEXTION
            char buf[50];
            snprintf(buf, 50, bootstrFmt, config.ssids[request.payload].ssid);
            nextion.bootString(buf);
          #endif*/
          break;
        }
        case WAITFORSD: {
          if(_bootstring) _bootstring->setText(LANG::const_waitForSD);
          break;
        }
        case SDFILEINDEX: {
          if(_mode == SDCHANGE) _nums->setText(request.payload, "%d");
          break;
        }
        case DSPRSSI: if(_rssi){ _setRSSI(request.payload); } if (_heapbar && config.store.audioinfo) _heapbar->setValue(player.isRunning()?player.inBufferFilled():0); break;
        case PSTART: _layoutChange(true);   break;
        case PSTOP:  _layoutChange(false);  break;
        case DSP_START: _start();  break;
        case NEWIP: {
#if DSP_MODEL==DSP_SSD1322
          if(_mode==VOL) _drawStudioVolume();
#endif
          #ifndef HIDE_IP
            if(_volip) _volip->setText(config.ipToStr(WiFi.localIP()), iptxtFmt);
          #endif
          break;
        }
        default: break;

      }
  }

#if DSP_MODEL==DSP_SSD1322
  if (_closeVolumeRequested.exchange(false) && (_mode==VOL || _mode==EQMENU || _mode==DISPLAYLIGHTS)) _swichMode(PLAYER);
#endif
  _serviceMenuTimeout(); // After input processing, before flushing the frame.
#if DSP_MODEL==DSP_SSD1322
  _serviceStandbyClock();
  if (_mode==EQMENU) _drawEqualizer();
  if (_mode==DISPLAYLIGHTS) _drawDisplaySettings();
#endif
  // Batch queued updates until the next display refresh opportunity.
#if DSP_MODEL==DSP_SSD1322
  constexpr uint32_t flushInterval = DspCore::OLED_FLUSH_MS;
#else
  constexpr uint32_t flushInterval = 40;
#endif
  static uint32_t lastFlush = 0;
  const uint32_t now = millis();
  if (uxQueueMessagesWaiting(displayQueue) && uint32_t(now-lastFlush)<flushInterval) return;
  lastFlush = now;
  dsp.loop();
/*
  #if I2S_DOUT==255
  player.computeVUlevel();
  #endif
*/
}

void Display::_setRSSI(int rssi) {
  if(!_rssi) return;
#if DSP_MODEL==DSP_SSD1322
  // TextWidget::setText can draw even when locked. Suppress periodic RSSI
  // updates on these dialogs as well as locking the widget during page changes.
  if (_mode==VOL || _mode==UPDATING) return;
#endif
#if RSSI_DIGIT
  _rssi->setText(rssi, rssiFmt);
  return;
#endif
  char rssiG[3];
  int rssi_steps[] = {RSSI_STEPS};
  if(rssi >= rssi_steps[0]) strlcpy(rssiG, "\004\006", 3);
  if(rssi >= rssi_steps[1] && rssi < rssi_steps[0]) strlcpy(rssiG, "\004\005", 3);
  if(rssi >= rssi_steps[2] && rssi < rssi_steps[1]) strlcpy(rssiG, "\004\002", 3);
  if(rssi >= rssi_steps[3] && rssi < rssi_steps[2]) strlcpy(rssiG, "\003\002", 3);
  if(rssi <  rssi_steps[3] || rssi >=  0) strlcpy(rssiG, "\001\002", 3);
  _rssi->setText(rssiG);
}

void Display::_station() {
  _meta->setAlign(metaConf.widget.align);
  _meta->setText(config.station.name);
/*#ifdef USE_NEXTION
  nextion.newNameset(config.station.name);
  nextion.bitrate(config.station.bitrate);
  nextion.bitratePic(ICON_NA);
#endif*/
}

char *split(char *str, const char *delim) {
  char *dmp = strstr(str, delim);
  if (dmp == NULL) return NULL;
  *dmp = '\0'; 
  return dmp + strlen(delim);
}

void Display::_title() {
  if (strlen(config.station.title) > 0) {
    char tmpbuf[strlen(config.station.title)+1];
    strlcpy(tmpbuf, config.station.title, strlen(config.station.title)+1);
    char *stitle = split(tmpbuf, " - ");
    if(stitle && _title2){
      _title1->setText(tmpbuf);
      _title2->setText(stitle);
    }else{
      _title1->setText(config.station.title);
      if(_title2) _title2->setText("");
    }
    /*#ifdef USE_NEXTION
      nextion.newTitle(config.station.title);
    #endif*/
    
  }else{
    _title1->setText("");
    if(_title2) _title2->setText("");
  }
  if (player_on_track_change) player_on_track_change();
  pm.on_track_change();
}

void Display::_time(bool redraw) {
#if DSP_MODEL==DSP_SSD1322
  if (_standbyClockActive.load()) {
    _drawStandbyClock(redraw);
    return;
  }
#endif
  
#if LIGHT_SENSOR!=255
  if(config.store.dspon) {
    config.store.brightness = AUTOBACKLIGHT(analogRead(LIGHT_SENSOR));
    config.setBrightness();
  }
#endif
  if(config.isScreensaver && network.timeinfo.tm_sec % 60 == 0){
    #if TIME_SIZE<19
      uint16_t ft=static_cast<uint16_t>(random(TFT_FRAMEWDT, (dsp.height()-TIME_SIZE*CHARHEIGHT-TFT_FRAMEWDT)));
    #else
      uint16_t ft=static_cast<uint16_t>(random(TFT_FRAMEWDT+TIME_SIZE, (dsp.height()-_clock->dateSize()-TFT_FRAMEWDT*2)));
    #endif
    uint16_t lt=static_cast<uint16_t>(random(TFT_FRAMEWDT, (dsp.width()-_clock->clockWidth()-TFT_FRAMEWDT)));
    if(clockConf.align==WA_CENTER) lt-=(dsp.width()-_clock->clockWidth())/2;
    //_clock->moveTo({clockConf.left, ft, 0});
    _clock->moveTo({lt, ft, 0});
  }
  _clock->draw(redraw);
  /*#ifdef USE_NEXTION
    nextion.printClock(network.timeinfo);
  #endif*/
}

#if DSP_MODEL==DSP_SSD1322
bool Display::wakeStandbyClock() {
  if (!_standbyClockActive.load()) return false;
  _standbyWakeRequested.store(true);
  return true;
}

void Display::_serviceStandbyClock() {
  const bool wake = _standbyWakeRequested.exchange(false);
  const bool stopped = player.status() == STOPPED && player.connproc;
  const bool canShow = (network.status == CONNECTED || network.status == SDREADY) && config.store.dspon;
  if (_standbyClockActive.load()) {
    if (wake || !stopped || !canShow) {
      _standbyTiming = false;
      _swichMode(PLAYER);
    } else {
      static uint32_t lastPhase = UINT32_MAX;
      const uint32_t phase = millis() / 1000;
      if (phase != lastPhase) {
        lastPhase = phase;
        _drawStandbyClock();
      }
    }
    return;
  }
  const uint16_t timeout = config.standbyClockSeconds();
  if (_bootStep != 2 || _mode != PLAYER || !stopped || !canShow || !timeout) {
    _standbyTiming = false;
    return;
  }
  const uint32_t now = millis();
  if (!_standbyTiming) {
    _standbySince = now;
    _standbyTiming = true;
  }
  if (uint32_t(now - _standbySince) >= timeout * 1000UL) {
    _standbyClockActive.store(true);
    _swichMode(SCREENSAVER);
  }
}

void Display::_drawStandbyClock(bool force) {
  static char lastTime[6]{}, lastDate[24]{};
  static bool lastColonVisible = true;
  char clockText[6] = "--:--";
  char dateText[24]{};
  const struct tm local = network.timeinfo;
  if (local.tm_year >= 120) {
    strftime(clockText, sizeof(clockText), "%H:%M", &local);
    strftime(dateText, sizeof(dateText), "%d.%B.%Y", &local);
  }
  const bool colonVisible = local.tm_year < 120 || ((millis() / 1000) % 2 == 0);
  if (!force && colonVisible == lastColonVisible &&
      !strcmp(clockText, lastTime) && !strcmp(dateText, lastDate)) return;
  lastColonVisible = colonVisible;
  strlcpy(lastTime, clockText, sizeof(lastTime));
  strlcpy(lastDate, dateText, sizeof(lastDate));

  dsp.clearClipping();
  dsp.fillRect(0, 0, dsp.width(), dsp.height(), config.theme.background);
  dsp.setTextWrap(false);
  dsp.setFont(&Robo14pt7b);
  dsp.setTextSize(3);
  int16_t left, top;
  uint16_t width, height;
  dsp.getTextBounds("00:00", 0, 0, &left, &top, &width, &height);
  constexpr int16_t gap = 6;
  const int16_t dateHeight = 8 * title2Conf.widget.textsize;
  const int16_t timeTop = (dsp.height() - height - gap - dateHeight) / 2;
  const int16_t baseline = timeTop - top;
  const int16_t dateTop = timeTop + height + gap;
  dsp.getTextBounds(clockText, 0, 0, &left, &top, &width, &height);
  dsp.setTextColor(GRAY_5, config.theme.background);
  dsp.setCursor((dsp.width() - width) / 2 - left, baseline);
  for (const char* c = clockText; *c; ++c) {
    // Printing the hidden colon in the background color preserves its advance.
    dsp.setTextColor(*c == ':' && !colonVisible ? config.theme.background : GRAY_5,
                     config.theme.background);
    dsp.print(*c);
  }

  dsp.setFont();
  dsp.setTextSize(title2Conf.widget.textsize);
  dsp.getTextBounds(dateText, 0, 0, &left, &top, &width, &height);
  dsp.setTextColor(GRAY_5, config.theme.background);
  dsp.setCursor((dsp.width() - width) / 2 - left, dateTop);
  dsp.print(dateText);
  dsp.setTextSize(1);
}

void Display::_drawDisplaySettings(bool force) {
  const int values[displaySettingCount] = {
    config.store.vumeter ? (Visualizer::spectrum() ? 2 : 1) : 0,
    Visualizer::segmented(), Visualizer::peaks(),
    config.standbyClockSeconds(), config.neoPixelBrightness(),
    config.store.screensaverPlayingEnabled && config.store.screensaverPlayingBlank,
    config.oledMasterCurrent()
  };
  static int drawn[displaySettingCount];
  static uint8_t drawnSelection;
  if (!force && _displaySetting==drawnSelection && memcmp(values, drawn, sizeof(values))==0) return;
  memcpy(drawn, values, sizeof(values));
  drawnSelection=_displaySetting;

  const char* const labels[displaySettingCount] = {
    "VISUALIZATION", "BAR STYLE", "PEAK MARKERS", "STANDBY CLOCK", "LED BRIGHTNESS",
    "BLANK WHILE PLAYING", "OLED MASTER CURRENT"
  };
  const char* const modes[] = {"OFF", "VU", "FFT"};
  char standby[12] = "OFF", brightness[8] = "OFF", oledCurrent[4];
  snprintf(oledCurrent, sizeof(oledCurrent), "%d", values[6]);
  if (values[3] && values[3] % 60 == 0) snprintf(standby, sizeof(standby), "%d MIN", values[3]/60);
  else if (values[3]) snprintf(standby, sizeof(standby), "%d S", values[3]);
  if (values[4]) snprintf(brightness, sizeof(brightness), "%d%%", values[4]);
  const char* const text[displaySettingCount] = {
    modes[values[0]], values[1] ? "SEGMENTED" : "SOLID", values[2] ? "ON" : "OFF",
    standby, brightness, values[5] ? "ON" : "OFF", oledCurrent
  };

  const uint16_t background = config.theme.background;
  dsp.clearClipping();
  dsp.fillRect(0, 0, dsp.width(), dsp.height(), background);
  dsp.setFont();
  dsp.setTextSize(title1Conf.widget.textsize);
  dsp.setTextColor(GRAY_9, background);
  dsp.setCursor(7, 3);
  dsp.print("DISPLAY & LIGHTS");
  dsp.setCursor(dsp.width() - 7 - 3 * CHARWIDTH, 3);
  dsp.print(_displaySetting + 1);
  dsp.print("/");
  dsp.print(displaySettingCount);

  constexpr int visibleRows = 5;
  const int first = constrain(int(_displaySetting) - visibleRows + 1, 0, displaySettingCount - visibleRows);
  for (int row = 0; row < visibleRows; ++row) {
    const int index = first + row;
    const int y = 14 + 10 * row;
    const bool selected = index == _displaySetting;
    const uint16_t rowBackground = selected ? config.theme.plcurrentbg : background;
    if (selected) dsp.fillRect(0, y - 1, dsp.width(), 10, rowBackground);
    dsp.setTextColor(selected ? config.theme.plcurrent : GRAY_7, rowBackground);
    dsp.setCursor(7, y);
    dsp.print(labels[index]);
    dsp.setCursor(dsp.width() - 7 - int(strlen(text[index]) * CHARWIDTH), y);
    dsp.print(text[index]);
  }
}

void Display::_adjustDisplaySetting(int delta) {
  _touchMenuTimeout();
  switch (_displaySetting) {
    case 0: {
      const int current = config.store.vumeter ? (Visualizer::spectrum() ? 2 : 1) : 0;
      const int next = constrain(current + delta, 0, 2);
      if (next == current) return;
      if (next && (next == 2) != Visualizer::spectrum()) Visualizer::setOption("spectrum", next == 2);
      config.saveValue(&config.store.vumeter, next != 0);
      if (_vuwidget) _vuwidget->lock(!config.store.vumeter);
      _layoutChange(player.isRunning());
      break;
    }
    case 1:
      if ((delta > 0) != Visualizer::segmented()) Visualizer::setOption("fftmode", delta > 0);
      break;
    case 2:
      if ((delta > 0) != Visualizer::peaks()) Visualizer::setOption("peak", delta > 0);
      break;
    case 3: {
      constexpr int count = sizeof(standbyChoices) / sizeof(standbyChoices[0]);
      int index = 0;
      while (index < count - 1 && standbyChoices[index] < config.standbyClockSeconds()) ++index;
      config.setStandbyClockSeconds(standbyChoices[constrain(index + delta, 0, count - 1)]);
      return;
    }
    case 4:
      config.setNeoPixelBrightness(constrain(int(config.neoPixelBrightness()) + 25 * delta, 0, 100));
      return;
    case 5: {
      const bool enabled = delta > 0;
      const bool blanking = config.store.screensaverPlayingEnabled && config.store.screensaverPlayingBlank;
      if (enabled == blanking) return;
      if (enabled) {
        config.saveValue(&config.store.screensaverPlayingBlank, true, false);
        config.saveValue(&config.store.screensaverPlayingEnabled, true, false);
      } else {
        config.saveValue(&config.store.screensaverPlayingEnabled, false, false);
      }
      EEPROM.commit();
      netserver.requestOnChange(GETSCREEN, 0);
      return;
    }
    case 6:
      config.setOledMasterCurrent(constrain(int(config.oledMasterCurrent()) + delta, 0, 15));
      break;
  }
  netserver.requestOnChange(GETSYSTEM, 0);
}

void Display::_drawEqualizer(bool force) {
  constexpr int segments = 24;
  constexpr int columns = Equalizer::BANDS + 2;
  const char* const labels[columns] = {"Gain", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k", "Bal"};
  int8_t bands[Equalizer::BANDS];
  const int gain = Equalizer::getGains(bands) + 6;
  const int balance = -config.store.balance; // Positive display values favor the right channel.
  // Local and web edits use the same settings. Only paint when the page changes.
  static int8_t drawnBands[Equalizer::BANDS];
  static int drawnGain, drawnBalance;
  static uint8_t drawnSelection;
  if (!force && gain==drawnGain && balance==drawnBalance && _eqSelected==drawnSelection &&
      memcmp(bands, drawnBands, sizeof(bands))==0) return;
  memcpy(drawnBands, bands, sizeof(bands));
  drawnGain=gain;
  drawnBalance=balance;
  drawnSelection=_eqSelected;

  const uint16_t background = config.theme.background;
  dsp.clearClipping();
  dsp.fillRect(0, 0, dsp.width(), dsp.height(), background);
  dsp.setFont();
  dsp.setTextSize(1);
  dsp.setTextColor(TFT_FG, background);
  const auto centered = [](int x, int y, const char* text) {
    dsp.setCursor(x - int(strlen(text) * CHARWIDTH) / 2, y);
    dsp.print(text);
  };
  for (int i = 0; i < columns; ++i) {
    const int center = 13 + 23 * i;
    const bool balanceColumn = i == columns - 1;
    const int value = i == 0 ? gain : balanceColumn ? balance : bands[i - 1];
    char number[6];
    if (balanceColumn) {
      if (value) snprintf(number, sizeof(number), "%c%d", value < 0 ? 'L' : 'R', abs(value));
      else strlcpy(number, "C", sizeof(number));
    } else {
      snprintf(number, sizeof(number), value > 0 ? "+%d" : "%d", value);
    }
    const int filled = i == 0 ? ((value + 12) * segments + 9) / 18 :
                       balanceColumn ? ((value + 16) * segments + 16) / 32 : value + 12;
    centered(center, 0, number);
    centered(center, 56, labels[i]);
    const bool selected = i == _eqSelected;
    const int solid = selected ? max(1, filled) : 0;
    for (int n = solid; n < segments; ++n)
      dsp.drawFastHLine(center - 7, 54 - 2 * n, 15, n < filled ? GRAY_9 : GRAY_1);
    if (solid)
      dsp.fillRect(center - 7, 54 - 2 * (solid - 1), 15, 2 * solid - 1, TFT_FG);
  }
}

void Display::_adjustEqualizer(int delta) {
  _touchMenuTimeout();
  int8_t bands[Equalizer::BANDS];
  const int gain = Equalizer::getGains(bands, false);
  if (_eqSelected == 0) {
    Equalizer::setInputGain(constrain(gain + delta, GraphicEq::MIN_INPUT_GAIN_DB, GraphicEq::MAX_INPUT_GAIN_DB));
  } else if (_eqSelected <= Equalizer::BANDS) {
    const unsigned band = _eqSelected - 1;
    Equalizer::setBand(band, bands[band] + delta);
  } else {
    config.setBalance(constrain(config.store.balance - delta, -16, 16));
  }
}

void Display::_drawStudioVolume() {
  const IPAddress address=WiFi.localIP();
  char ip[16];
  snprintf(ip,sizeof(ip),"%u.%u.%u.%u",address[0],address[1],address[2],address[3]);
  StudioVolume::draw(dsp,config.store.volume,ip,&Robo14pt7b);
}
#endif

void Display::_touchMenuTimeout() {
  if(_mode==VOL || _mode==STATIONS || _mode==EQMENU || _mode==DISPLAYLIGHTS) {
    timekeeper.cancelReturnPlayer();
    _menuTimeout.touch(millis());
  }
}
void Display::_serviceMenuTimeout() {
  if(_mode!=VOL && _mode!=STATIONS && _mode!=EQMENU && _mode!=DISPLAYLIGHTS) {_menuTimeout.cancel();return;}
  if(_menuTimeout.due(millis(), _mode==VOL ? 3000 : DisplayMenuTimeout::IDLE_MS)) {
    _menuTimeout.cancel();
    _swichMode(PLAYER); // Display owner: no queue insertion/drop or player action.
  }
}

void Display::_volume() {
#if DSP_MODEL==DSP_SSD1322
  if (_fullbitrate) _fullbitrate->setMuted(config.store.volume == 0);
#endif
  if(_volbar) _volbar->setValue(config.store.volume);
  #ifndef HIDE_VOL
    if(_voltxt) _voltxt->setText(config.store.volume, voltxtFmt);
  #endif
  if(_mode==VOL) {
    _touchMenuTimeout();
#if DSP_MODEL==DSP_SSD1322
    _drawStudioVolume();
#else
    _nums->setText(config.store.volume, numtxtFmt);
#endif
  }
  /*#ifdef USE_NEXTION
    nextion.setVol(config.store.volume, _mode == VOL);
  #endif*/
}

void Display::flip(){ dsp.flip(); }

void Display::invert(){ dsp.invert(); }

void  Display::setContrast(){
  #if DSP_MODEL==DSP_NOKIA5110
    dsp.setContrast(config.store.contrast);
  #endif
}

bool Display::deepsleep(){
#if defined(LCD_I2C) || defined(DSP_OLED) || BRIGHTNESS_PIN!=255
  dsp.sleep();
  return true;
#endif
  return false;
}

void Display::wakeup(){
#if defined(LCD_I2C) || defined(DSP_OLED) || BRIGHTNESS_PIN!=255
  dsp.wake();
#endif
}
//============================================================================================================================
#else // !DUMMYDISPLAY
//============================================================================================================================
void Display::init(){
  if(!_createDspTask()) _startupFailed=true;
  #ifdef USE_NEXTION
  nextion.begin(true);
  #endif
}
void Display::_start(){
  #ifdef USE_NEXTION
  //nextion.putcmd("page player");
  nextion.start();
  #endif
  config.setTitle(LANG::const_PlReady);
}

void Display::putRequest(displayRequestType_e type, int payload){
  if(type==DSP_START) _start();
  #ifdef USE_NEXTION
    requestParams_t request;
    request.type = type;
    request.payload = payload;
    nextion.putRequest(request);
  #else
    if(type==NEWMODE) mode((displayMode_e)payload);
  #endif
}
//============================================================================================================================
#endif // DUMMYDISPLAY
