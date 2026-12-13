#include <atomic>
#ifndef display_h
#define display_h
#include "common.h"
#include "display_menu_timeout.h"

#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

#ifndef DUMMYDISPLAY
class ScrollWidget;
class PlayListWidget;
class BitrateWidget;
class FillWidget;
class SliderWidget;
class Pager;
class Page;
class VuWidget;
class NumWidget;
class ClockWidget;
class TextWidget;
    
class Display {
  public:
    uint16_t currentPlItem;
    uint16_t numOfNextStation;
    displayMode_e _mode;
  public:
    Display() {};
    ~Display();
    displayMode_e mode() { return _mode; }
    void mode(displayMode_e m) { _mode=m; }
    void init();
    void loop();
    void _start();
    bool ready() { return _bootStep==2; }
    bool startupFailed() const { return _startupFailed; }
    void resetQueue();
    void putRequest(displayRequestType_e type, int payload=0);
    bool tryPutRequest(displayRequestType_e type, int payload=0);
    void requestVolume() { _volumeDirty.store(true); }
#if DSP_MODEL==DSP_SSD1322
    bool standbyClockActive() const { return _standbyClockActive.load(); }
    bool wakeStandbyClock();
    void requestCloseMenu() { _closeVolumeRequested.store(true); }
#endif
    void flip();
    void invert();
    bool deepsleep();
    void wakeup();
    void setContrast();
    void lock()   { _locked=true; }
    void unlock() { _locked=false; }
    uint16_t width();
    uint16_t height();
  private:
    ScrollWidget *_meta, *_title1, *_plcurrent, *_title2;
    PlayListWidget *_plwidget;
    BitrateWidget *_fullbitrate;
    FillWidget *_metabackground, *_plbackground;
    SliderWidget *_volbar, *_heapbar;
    Pager *_pager;
    Page *_footer;
#if DSP_MODEL==DSP_SSD1322
    Page *_studioVolumePage=nullptr;
    void _drawStudioVolume();
    uint8_t _eqSelected=0;
    void _drawEqualizer(bool force = false);
    void _adjustEqualizer(int delta);
    uint8_t _displaySetting=0;
    void _drawDisplaySettings(bool force = false);
    void _adjustDisplaySetting(int delta);
    void _serviceStandbyClock();
    void _drawStandbyClock(bool force = false);
    std::atomic<bool> _standbyClockActive{false}, _standbyWakeRequested{false};
    std::atomic<bool> _closeVolumeRequested{false};
    bool _standbyTiming=false;
    uint32_t _standbySince=0;
#endif
    VuWidget *_vuwidget;
    NumWidget *_nums;
    ClockWidget *_clock;
    Page *_boot=nullptr;
    TextWidget *_bootstring=nullptr, *_volip, *_voltxt, *_rssi, *_bitrate;
    std::atomic<bool> _volumeDirty{false};
    uint32_t _lastVolumeDraw=0;
    bool _locked = false;
    bool _startupFailed = false;
    uint8_t _bootStep;
    void _time(bool redraw = false);
    void _apScreen();
    void _swichMode(displayMode_e newmode);
    void _drawPlaylist();
    DisplayMenuTimeout _menuTimeout;
    void _touchMenuTimeout();
    void _serviceMenuTimeout();
    void _volume();
    void _title();
    void _station();
    void _drawNextStationNum(uint16_t num);
    bool _createDspTask();
    void _showDialog(const char *title);
    void _buildPager();
    void _bootScreen();
    void _layoutChange(bool played);
    void _setRSSI(int rssi);
};

#else

class Display {
  public:
    uint16_t currentPlItem;
    uint16_t numOfNextStation;
    displayMode_e _mode;
  public:
    Display() {};
    displayMode_e mode() { return _mode; }
    void mode(displayMode_e m) { _mode=m; }
    void init();
    void _start();
    void putRequest(displayRequestType_e type, int payload=0);
    void loop(){}
    bool ready() { return true; }
    bool startupFailed() const { return _startupFailed; }
    void resetQueue(){}
    void centerText(const char* text, uint8_t y, uint16_t fg, uint16_t bg){}
    void rightText(const char* text, uint8_t y, uint16_t fg, uint16_t bg){}
    void flip(){}
    void invert(){}
    void setContrast(){}
    bool deepsleep(){return true;}
    void wakeup(){}
    void printPLitem(uint8_t pos, const char* item){}
    void lock()   {}
    void unlock() {}
    uint16_t width(){ return 0; }
    uint16_t height(){ return 0; }
  private:
    bool _startupFailed=false;
    bool _createDspTask();
};

#endif

extern Display display;


#endif
