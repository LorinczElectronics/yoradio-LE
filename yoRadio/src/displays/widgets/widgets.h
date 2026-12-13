#include <atomic>
#include "../tools/frame_limiter.h"
template <typename T> class ArduinoFFT;
#include "../../core/vu_meter.h"
#ifndef widgets_h
#define widgets_h
#if DSP_MODEL!=DSP_DUMMY
#include "widgetsconfig.h"

#ifndef DSP_LCD
  #define CHARWIDTH   6
  #define CHARHEIGHT  8
#else
  #define CHARWIDTH   1
  #define CHARHEIGHT  1
#endif

class psFrameBuffer;

class Widget{
  public:
    Widget(){ _active   = false; }
    virtual ~Widget(){}
    virtual void loop(){}
    virtual void init(WidgetConfig conf, uint16_t fgcolor, uint16_t bgcolor){
      _config = conf;
      _fgcolor  = fgcolor;
      _bgcolor  = bgcolor;
      _width = _backMove.width = 0;
      _backMove.x = _config.left;
      _backMove.y = _config.top;
      _moved = _locked = false;
    }
    void setAlign(WidgetAlign align){
      _config.align = align;
    }
    void setActive(bool act, bool clr=false) { _active = act; if(_active && !_locked) _draw(); if(clr && !_locked) _clear(); }
    void lock(bool lck=true) { _locked = lck; if(_locked) _reset(); if(_locked && _active) _clear();  }
    void unlock() { _locked = false; }
    bool locked() { return _locked; }
    void moveTo(MoveConfig mv){
      if(mv.width<0) return;
      _moved = true;
      if(_active && !_locked) _clear();
      _config.left = mv.x;
      _config.top = mv.y;
      if(mv.width>0) _width = mv.width;
      _reset();
      _draw();
    }
    void moveBack(){
      if(!_moved) return;
      if(_active && !_locked) _clear();
      _config.left = _backMove.x;
      _config.top = _backMove.y;
      _width = _backMove.width;
      _moved = false;
      _reset();
      _draw();
    }
  protected:
    bool _active, _moved, _locked;
    uint16_t _fgcolor, _bgcolor, _width;
    WidgetConfig _config;
    MoveConfig   _backMove;
    virtual void _draw() {}
    virtual void _clear() {}
    virtual void _reset() {}
};

class TextWidget: public Widget {
  public:
    TextWidget() {}
    TextWidget(WidgetConfig wconf, uint16_t buffsize, bool uppercase, uint16_t fgcolor, uint16_t bgcolor) { init(wconf, buffsize, uppercase, fgcolor, bgcolor); }
    ~TextWidget();
    using Widget::init;
    void init(WidgetConfig wconf, uint16_t buffsize, bool uppercase, uint16_t fgcolor, uint16_t bgcolor);
    void setText(const char* txt);
    void setText(int val, const char *format);
    void setText(const char* txt, const char *format);
    bool uppercase() { return _uppercase; }
  protected:
    char *_text;
    char *_oldtext;
    bool _uppercase;
    uint16_t  _buffsize, _textwidth, _oldtextwidth, _oldleft, _textheight;
    uint8_t _charWidth;
  protected:
    void _draw();
    uint16_t _realLeft(bool w_fb=false);
    void _charSize(uint8_t textsize, uint8_t& width, uint16_t& height);
};

class FillWidget: public Widget {
  public:
    FillWidget() {}
    FillWidget(FillConfig conf, uint16_t bgcolor) { init(conf, bgcolor); }
    using Widget::init;
    void init(FillConfig conf, uint16_t bgcolor);
    void setHeight(uint16_t newHeight);
  protected:
    uint16_t _height;
    void _draw();
};

class ScrollWidget: public TextWidget {
  public:
    ScrollWidget(){}
    ScrollWidget(const char* separator, ScrollConfig conf, uint16_t fgcolor, uint16_t bgcolor);
    ~ScrollWidget();
    using Widget::init;
    void init(const char* separator, ScrollConfig conf, uint16_t fgcolor, uint16_t bgcolor);
    void loop();
    void setText(const char* txt);
    void setText(const char* txt, const char *format);
  private:
    char *_sep;
    char *_window;
    int16_t _x;
    bool _doscroll;
    uint8_t _scrolldelta;
    uint16_t _scrolltime;
    uint32_t _scrolldelay;
    uint16_t _sepwidth, _startscrolldelay;
    uint8_t _charWidth;
    psFrameBuffer* _fb=nullptr;
  private:
    void _setTextParams();
    void _calcX();
    void _drawFrame();
    void _draw();
    bool _checkIsScrollNeeded();
    bool _checkDelay(int m, uint32_t &tstamp);
    void _clear();
    void _reset();
};

class SliderWidget: public Widget {
  public:
    SliderWidget(){}
    SliderWidget(FillConfig conf, uint16_t fgcolor, uint16_t bgcolor, uint32_t maxval, uint16_t oucolor=0){
      init(conf, fgcolor, bgcolor, maxval, oucolor);
    }
    using Widget::init;
    void init(FillConfig conf, uint16_t fgcolor, uint16_t bgcolor, uint32_t maxval, uint16_t oucolor=0);
    void setValue(uint32_t val);
  protected:
    uint16_t _height, _oucolor, _oldvalwidth;
    uint32_t _max, _value;
    bool _outlined;
    void _draw();
    void _drawslider();
    void _clear();
    void _reset();
};

#if DSP_MODEL==DSP_SSD1322
class VuWidget : public Widget {
public:
  VuWidget() : 
    _fftSampleCount(0),
    _sampleRate(0)
		
  {}
    
  ~VuWidget();
  
  void init(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor);
  void loop();
  // numSamples counts interleaved scalar samples; channel pairs become mono frames.
  void processAudioData(const int16_t* samples, size_t numSamples, uint32_t sampleRate, uint8_t channels=1);
  bool beginSpectrumWorker(); // PCM/main-loop owner only; allocate on entering spectrum.
  void endSpectrumWorker(); // Same owner; join the worker before freeing its buffers.
  void resetAudioAnalysis(); // PCM receiver only; never called by the display task.
  static float amplifyWeakSignal(float value, uint8_t profile = 1);
    void _calculateBands();
  
  VuWidget(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor) {
    init(wconf, bands, vumaxcolor, vumincolor, bgcolor);
  }
  //static float amplifyWeakSignal(float value, uint8_t profile = 1);
  static float* getBandValues() { return _bandValues; }
  static void setSpectrumEnabled(bool on) {
    if (_spectrumEnabled.exchange(on) != on) _spectrumGeneration.fetch_add(1);
  }
  static bool spectrumEnabled() { return _spectrumEnabled.load(); }
  static void setFftPeaksEnabled(bool enabled);
  struct VisualizerDisplayChecks { uint32_t samples, badgeChanges, gapWrites; };
  static VisualizerDisplayChecks visualizerDisplayChecks(bool spectrum);
  bool _peakOn = false;
  bool _fftMode1 = false;
  
private:

	//uint8_t singleBarHeight;
	uint16_t fft_height;
	uint8_t fft_hspace;
	uint8_t fft_vspace;

    //float amplifyWeakSignal(float value);
    static constexpr uint8_t MAX_BANDS = 64;
	
    
	size_t _fftSampleCount;
    static constexpr uint16_t FFT_SIZE = 2048;
    static constexpr uint8_t NUM_BANDS = 16;
    uint16_t _bandStarts[NUM_BANDS] = {};
    uint16_t _bandEnds[NUM_BANDS] = {};
    uint32_t _bandCacheRate = 0;
    void _cacheBandBins();
    float* _vReal = nullptr;
    float* _vImag = nullptr;
    float* _windowCoefficients = nullptr;
    bool _windowReady = false;
    static constexpr uint8_t FFT_INPUT_BLOCKS = 3;
    enum class FrameState : uint8_t { Free, Writing, Ready, Reading };
    struct FftFrame {
      FrameState state = FrameState::Free;
      uint32_t rate = 0, generation = 0, epoch = 0, capturedAt = 0, sequence = 0;
    };
    int16_t* _fftInput = nullptr;
    FftFrame _fftFrames[FFT_INPUT_BLOCKS];
    portMUX_TYPE _fftInputMux = portMUX_INITIALIZER_UNLOCKED;
    int8_t _captureSlot = -1;
    uint32_t _captureRate = 0, _captureGeneration = 0, _captureSequence = 0;
    std::atomic<uint32_t> _analysisEpoch{0};
    uint32_t _frameEpoch = 0, _frameCapturedAt = 0;
    TaskHandle_t _fftTask = nullptr;
    std::atomic<bool> _fftWorkerStop{false}, _fftWorkerStopped{false};
    static void _fftWorkerEntry(void* context);
    void _runSpectrumWorker();
    int _claimCaptureSlot();
    static float _bandValues[MAX_BANDS];
      
    uint32_t _sampleRate = 44100;
    ArduinoFFT<float>* _FFT = nullptr;
    static std::atomic<uint32_t> _spectrumGeneration;
    uint32_t _frameGeneration = 0;
    uint32_t _lastAudioMillis = 0;
    float _fftWindowSum = 0.0f;
    static std::atomic<bool> _spectrumEnabled;
    bool _lastSpectrum = true;
    DisplayTiming::FrameLimiter _drawLimiter;
    int16_t _peakL = 0, _peakR = 0, _measL = 0, _measR = 0;
    VuMeter::Peak _vuPeakL, _vuPeakR;
    uint16_t _maxDimension = VuMeter::WIDTH;
    bool _vuDecorationsDrawn = false;
    uint32_t _vuClearGeneration = 0;
    void _drawVu();
    void _drawFFT();
  
    VUBandsConfig _bands;
    uint16_t _vumaxcolor, _vumincolor;
   
    void _processFFT();
    void _draw();
    //void _calculateBands();
    void _clear();
	float bandSensitivity[MAX_BANDS];
protected:
  #if !defined(DSP_LCD) && !defined(DSP_OLED)
  //Canvas *_canvas;
  #endif
};




#else
class VuWidget: public Widget {
  public:
    VuWidget() {}
    VuWidget(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor)
            { init(wconf, bands, vumaxcolor, vumincolor, bgcolor); }
    ~VuWidget();
    using Widget::init;
    void init(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor);
    void loop();
  protected:
    #if !defined(DSP_LCD) && !defined(DSP_OLED)
      Canvas *_canvas;
    #endif
    #if DSP_MODEL==DSP_SSD1322
    VuMeter::Peak _vuPeakL, _vuPeakR;
    int16_t _peakL=0, _peakR=0, _measL=0, _measR=0;
    uint16_t _maxDimension=VuMeter::WIDTH;
    bool _vuDecorationsDrawn=false;
    uint32_t _vuClearGeneration=0, _lastVuDraw=0;
    void _drawVu();
    #endif
    VUBandsConfig _bands;
    uint16_t _vumaxcolor, _vumincolor;
    void _draw();
    void _clear();
};

#endif

class NumWidget: public TextWidget {
  public:
    using Widget::init;
    void init(WidgetConfig wconf, uint16_t buffsize, bool uppercase, uint16_t fgcolor, uint16_t bgcolor);
    void setText(const char* txt);
    void setText(int val, const char *format);
  protected:
    void _getBounds();
    void _draw();
};

class ProgressWidget: public TextWidget {
  public:
    ProgressWidget() {}
    ProgressWidget(WidgetConfig conf, ProgressConfig pconf, uint16_t fgcolor, uint16_t bgcolor) { 
      init(conf, pconf, fgcolor, bgcolor);
    }
    using Widget::init;
    void init(WidgetConfig conf, ProgressConfig pconf, uint16_t fgcolor, uint16_t bgcolor){
      TextWidget::init(conf, pconf.width, false, fgcolor, bgcolor);
      _speed = pconf.speed; _width = pconf.width; _barwidth = pconf.barwidth;
      _pg = 0; 
      _scrolldelay = millis();
    }
    void loop();
  private:
    uint8_t _pg;
    uint16_t _speed, _barwidth;
    uint32_t _scrolldelay;
    void _progress();
    bool _checkDelay(int m, uint32_t &tstamp);
};

class ClockWidget: public Widget {
  public:
    using Widget::init;
    void init(WidgetConfig wconf, uint16_t fgcolor, uint16_t bgcolor);
    void draw(bool force=false);
    uint8_t textsize(){ return _config.textsize; }
    void clear(){ if(_active && !_locked) _clearClock(); }
    inline uint16_t dateSize(){ return _space+ _dateheight; }
    inline uint16_t clockWidth(){ return _clockwidth; }
  private:
  #ifndef DSP_LCD
    Adafruit_GFX &getRealDsp();
  #endif
  protected:
    char  _timebuffer[20]="00:00";
    char _tmp[30], _datebuf[30];
    uint8_t _superfont;
    uint16_t _clockleft, _clockwidth, _timewidth, _dotsleft, _linesleft;
    uint8_t  _clockheight, _timeheight, _dateheight, _space;
    uint16_t _forceflag = 0;
    bool dots = true;
    bool _fullclock;
    psFrameBuffer* _fb=nullptr;
    void _draw();
    void _clear();
    void _reset();
    void _getTimeBounds();
    void _printClock(bool force=false);
    void _clearClock();
    bool _getTime();
    uint16_t _left();
    uint16_t _top();
    void _begin();
};

class BitrateWidget: public Widget {
  public:
    BitrateWidget() {}
    BitrateWidget(BitrateConfig bconf, uint16_t fgcolor, uint16_t bgcolor) { init(bconf, fgcolor, bgcolor); }
    ~BitrateWidget(){}
    using Widget::init;
    void init(BitrateConfig bconf, uint16_t fgcolor, uint16_t bgcolor);
    void setAudioInfo(uint16_t bitrate, BitrateFormat format);
    void setMuted(bool muted);
    void setClipping(bool clipping);
  protected:
    bool _muted = false;
    bool _clipping = false;
    BitrateFormat _format;
    char _buf[6];
    uint8_t _charWidth;
    uint16_t _dimension, _width, _bitrate, _textheight;
    void _draw();
    void _clear();
    void _charSize(uint8_t textsize, uint8_t& width, uint16_t& height);
};

class PlayListWidget: public Widget {
  public:
    using Widget::init;
    void init(ScrollWidget* current);
    void drawPlaylist(uint16_t currentItem);
    inline uint16_t itemHeight(){ return _plItemHeight; }
    inline uint16_t currentTop(){ return _plYStart+_plCurrentPos*_plItemHeight; }
  private:
    ScrollWidget* _current;
    uint16_t _plItemHeight, _plTtemsCount, _plCurrentPos;
    int _plYStart;
    uint8_t _fillPlMenu(int from, uint8_t count);
    void _printPLitem(uint8_t pos, const char* item);
    
};


#endif
#endif




