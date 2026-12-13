#include "../../core/options.h"
#if DSP_MODEL!=DSP_DUMMY
#include "../dspcore.h"
#include "Arduino.h"
#include "widgets.h"
#include "../../core/display.h"
#include "../../core/player.h"    //  for VU widget
#include "../../core/network.h"   //  for Clock widget
#include "../../core/config.h"
#include "../tools/l10n.h"
#include "../tools/psframebuffer.h"

/************************
      FILL WIDGET
 ************************/
void FillWidget::init(FillConfig conf, uint16_t bgcolor){
  Widget::init(conf.widget, bgcolor, bgcolor);
  _width = conf.width;
  _height = conf.height;
  
}

void FillWidget::_draw(){
  if(!_active || _locked) return;
  dsp.fillRect(_config.left, _config.top, _width, _height, _bgcolor);
}

void FillWidget::setHeight(uint16_t newHeight){
  _height = newHeight;
  //_draw();
}
/************************
      TEXT WIDGET
 ************************/
TextWidget::~TextWidget() {
  free(_text);
  free(_oldtext);
}

void TextWidget::_charSize(uint8_t textsize, uint8_t& width, uint16_t& height){
#ifndef DSP_LCD
  width = textsize * CHARWIDTH;
  height = textsize * CHARHEIGHT;
#else
  width = 1;
  height = 1;
#endif
}

void TextWidget::init(WidgetConfig wconf, uint16_t buffsize, bool uppercase, uint16_t fgcolor, uint16_t bgcolor) {
  Widget::init(wconf, fgcolor, bgcolor);
  _buffsize = buffsize;
  _text = (char *) malloc(sizeof(char) * _buffsize);
  memset(_text, 0, _buffsize);
  _oldtext = (char *) malloc(sizeof(char) * _buffsize);
  memset(_oldtext, 0, _buffsize);
  _charSize(_config.textsize, _charWidth, _textheight);
  _textwidth = _oldtextwidth = _oldleft = 0;
  _uppercase = uppercase;
}

void TextWidget::setText(const char* txt) {
  strlcpy(_text, utf8Rus(txt, _uppercase), _buffsize);
  _textwidth = strlen(_text) * _charWidth;
  if (strcmp(_oldtext, _text) == 0) return;
  if (_active && !_locked) dsp.fillRect(_oldleft == 0 ? _realLeft() : min(_oldleft, _realLeft()),  _config.top, max(_oldtextwidth, _textwidth), _textheight, _bgcolor);
  _oldtextwidth = _textwidth;
  _oldleft = _realLeft();
  if (_active && !_locked) _draw();
}

void TextWidget::setText(int val, const char *format){
  char buf[_buffsize];
  snprintf(buf, _buffsize, format, val);
  setText(buf);
}

void TextWidget::setText(const char* txt, const char *format){
  char buf[_buffsize];
  snprintf(buf, _buffsize, format, txt);
  setText(buf);
}

uint16_t TextWidget::_realLeft(bool w_fb) {
  uint16_t realwidth = (_width>0 && w_fb)?_width:dsp.width();
  switch (_config.align) {
    case WA_CENTER: return (realwidth - _textwidth) / 2; break;
    case WA_RIGHT: return (realwidth - _textwidth - (!w_fb?_config.left:0)); break;
    default: return !w_fb?_config.left:0; break;
  }
}

void TextWidget::_draw() {
  if(!_active || _locked) return;
  dsp.setTextColor(_fgcolor, _bgcolor);
  dsp.setCursor(_realLeft(), _config.top);
  dsp.setFont();
  dsp.setTextSize(_config.textsize);
  dsp.print(_text);
  strlcpy(_oldtext, _text, _buffsize);
}

/************************
      SCROLL WIDGET
 ************************/
ScrollWidget::ScrollWidget(const char* separator, ScrollConfig conf, uint16_t fgcolor, uint16_t bgcolor) {
  init(separator, conf, fgcolor, bgcolor);
}

ScrollWidget::~ScrollWidget() {
  free(_fb);
  free(_sep);
  free(_window);
}

void ScrollWidget::init(const char* separator, ScrollConfig conf, uint16_t fgcolor, uint16_t bgcolor) {
  TextWidget::init(conf.widget, conf.buffsize, conf.uppercase, fgcolor, bgcolor);
  _sep = (char *) malloc(sizeof(char) * 4);
  memset(_sep, 0, 4);
  snprintf(_sep, 4, " %.*s ", 1, separator);
  _x = conf.widget.left;
  _startscrolldelay = conf.startscrolldelay;
  _scrolldelta = conf.scrolldelta;
  _scrolltime = conf.scrolltime;
  _charSize(_config.textsize, _charWidth, _textheight);
  _sepwidth = strlen(_sep) * _charWidth;
  _width = conf.width;
  _backMove.width = _width;
  _window = (char *) malloc(sizeof(char) * (MAX_WIDTH / _charWidth + 1));
  memset(_window, 0, (MAX_WIDTH / _charWidth + 1));  // +1?
  _doscroll = false;
  #ifdef PSFBUFFER
  _fb = new psFrameBuffer(dsp.width(), dsp.height());
  uint16_t _rl = (_config.align==WA_CENTER)?(dsp.width()-_width)/2:_config.left;
  _fb->begin(&dsp, _rl, _config.top, _width, _textheight, _bgcolor);
  #endif
}

void ScrollWidget::_setTextParams() {
  if (_config.textsize == 0) return;
  if(_fb->ready()){
  #ifdef PSFBUFFER
    _fb->setTextSize(_config.textsize);
    _fb->setTextColor(_fgcolor, _bgcolor);
  #endif
  }else{
    dsp.setFont();
    dsp.setTextSize(_config.textsize);
    dsp.setTextColor(_fgcolor, _bgcolor);
  }
}

bool ScrollWidget::_checkIsScrollNeeded() {
  return _textwidth > _width;
}

void ScrollWidget::setText(const char* txt) {
  strlcpy(_text, utf8Rus(txt, _uppercase), _buffsize - 1);
  if (strcmp(_oldtext, _text) == 0) return;
  _textwidth = strlen(_text) * _charWidth;
  _x = _fb->ready()?0:_config.left;
  _doscroll = _checkIsScrollNeeded();
  if (dsp.getScrollId() == this) dsp.setScrollId(NULL);
  _scrolldelay = millis();
  if (_active && !_locked) {
    _setTextParams();
    if (_doscroll) {
      if(_fb->ready()){
      #ifdef PSFBUFFER
        _fb->fillRect(0, 0, _width, _textheight, _bgcolor);
        _fb->setCursor(0, 0);
        snprintf(_window, _width / _charWidth + 1, "%s", _text); //TODO
        _fb->print(_window);
        _fb->display();
      #endif
      } else {
        dsp.fillRect(_config.left,  _config.top, _width, _textheight, _bgcolor);
        dsp.setCursor(_config.left, _config.top);
        snprintf(_window, _width / _charWidth + 1, "%s", _text); //TODO
        dsp.setClipping({_config.left, _config.top, _width, _textheight});
        dsp.print(_window);
        dsp.clearClipping();
      }
    } else {
      if(_fb->ready()){
      #ifdef PSFBUFFER
        _fb->fillRect(0, 0, _width, _textheight, _bgcolor);
        _fb->setCursor(_realLeft(true), 0);
        _fb->print(_text);
        _fb->display();
      #endif
      } else {
        dsp.fillRect(_config.left, _config.top, _width, _textheight, _bgcolor);
        dsp.setCursor(_realLeft(), _config.top);
        //dsp.setClipping({_config.left, _config.top, _width, _textheight});
        dsp.print(_text);
        //dsp.clearClipping();
      }
    }
  }
  strlcpy(_oldtext, _text, _buffsize);
}

void ScrollWidget::setText(const char* txt, const char *format){
  char buf[_buffsize];
  snprintf(buf, _buffsize, format, txt);
  setText(buf);
}

void ScrollWidget::loop() {
  if(!_active || _locked) return;
  if (!_doscroll || _config.textsize == 0 || (dsp.getScrollId() != NULL && dsp.getScrollId() != this)) return;
  uint16_t fbl = _fb->ready()?0:_config.left;
  if (_checkDelay(_x == fbl ? _startscrolldelay : _scrolltime, _scrolldelay)) {
    _calcX();
    if (_active) _draw();
  }
}

void ScrollWidget::_clear(){
  if(_fb->ready()){
    #ifdef PSFBUFFER
    _fb->fillRect(0, 0, _width, _textheight, _bgcolor);
    _fb->display();
    #endif
  } else {
    dsp.fillRect(_config.left, _config.top, _width, _textheight, _bgcolor);
  }
}

void ScrollWidget::_draw() {
  if(!_active || _locked) return;
  _setTextParams();
  if (_doscroll) {
    uint16_t fbl = _fb->ready()?0:_config.left;
    uint16_t _newx = fbl - _x;
    const char* _cursor = _text + _newx / _charWidth;
    uint16_t hiddenChars = _cursor - _text;
    uint8_t addChars = _fb->ready()?2:1;
    if (hiddenChars < strlen(_text)) {
    //TODO
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wformat-truncation="
      snprintf(_window, _width / _charWidth + addChars, "%s%s%s", _cursor, _sep, _text);
    #pragma GCC diagnostic pop
    } else {
      const char* _scursor = _sep + (_cursor - (_text + strlen(_text)));
      snprintf(_window, _width / _charWidth + addChars, "%s%s", _scursor, _text);
    }
    if(_fb->ready()){
    #ifdef PSFBUFFER
      _fb->fillRect(0, 0, _width, _textheight, _bgcolor);
      _fb->setCursor(_x + hiddenChars * _charWidth, 0);
      _fb->print(_window);
      _fb->display();
    #endif
    } else {
      dsp.setCursor(_x + hiddenChars * _charWidth, _config.top);
      dsp.setClipping({_config.left, _config.top, _width, _textheight});
      dsp.print(_window);
      #ifndef DSP_LCD
        dsp.print(" ");
      #endif
      dsp.clearClipping();
    }
  } else {
    if(_fb->ready()){
    #ifdef PSFBUFFER
      _fb->fillRect(0, 0, _width, _textheight, _bgcolor);
      _fb->setCursor(_realLeft(true), 0);
      _fb->print(_text);
      _fb->display();
    #endif
    } else {
      dsp.fillRect(_config.left, _config.top, _width, _textheight, _bgcolor);
      dsp.setCursor(_realLeft(), _config.top);
      dsp.setClipping({_realLeft(), _config.top, _width, _textheight});
      dsp.print(_text);
      dsp.clearClipping();
    }
  }
}

void ScrollWidget::_calcX() {
  if (!_doscroll || _config.textsize == 0) return;
  _x -= _scrolldelta;
  uint16_t fbl = _fb->ready()?0:_config.left;
  if (-_x > _textwidth + _sepwidth - fbl) {
    _x = fbl;
    dsp.setScrollId(NULL);
  } else {
    dsp.setScrollId(this);
  }
}

bool ScrollWidget::_checkDelay(int m, uint32_t &tstamp) {
  const uint32_t now = millis();
  if (now - tstamp >= static_cast<uint32_t>(m)) {
    tstamp = now;
    return true;
  } else {
    return false;
  }
}

void ScrollWidget::_reset(){
  dsp.setScrollId(NULL);
  _x = _fb->ready()?0:_config.left;
  _scrolldelay = millis();
  _doscroll = _checkIsScrollNeeded();
  #ifdef PSFBUFFER
  _fb->freeBuffer(_active && !_locked);
  uint16_t _rl = (_config.align==WA_CENTER)?(dsp.width()-_width)/2:_config.left;
  _fb->begin(&dsp, _rl, _config.top, _width, _textheight, _bgcolor);
  #endif
}

/************************
      SLIDER WIDGET
 ************************/
void SliderWidget::init(FillConfig conf, uint16_t fgcolor, uint16_t bgcolor, uint32_t maxval, uint16_t oucolor) {
  Widget::init(conf.widget, fgcolor, bgcolor);
  _width = conf.width; _height = conf.height; _outlined = conf.outlined; _oucolor = oucolor, _max = maxval;
  _oldvalwidth = _value = 0;
}

void SliderWidget::setValue(uint32_t val) {
  _value = val;
  if (_active && !_locked) _drawslider();

}

void SliderWidget::_drawslider() {
  uint16_t valwidth = map(_value, 0, _max, 0, _width - _outlined * 2);
  if (_oldvalwidth == valwidth) return;
  dsp.fillRect(_config.left + _outlined + min(valwidth, _oldvalwidth), _config.top + _outlined, abs(_oldvalwidth - valwidth), _height - _outlined * 2, _oldvalwidth > valwidth ? _bgcolor : _fgcolor);
  _oldvalwidth = valwidth;
}

void SliderWidget::_draw() {
  if(_locked || !_active) return;
  _clear();
  if (_outlined) dsp.drawRect(_config.left, _config.top, _width, _height, _oucolor);
  uint16_t valwidth = map(_value, 0, _max, 0, _width - _outlined * 2);
  dsp.fillRect(_config.left + _outlined, _config.top + _outlined, valwidth, _height - _outlined * 2, _fgcolor);
  _oldvalwidth = valwidth;
}

void SliderWidget::_clear() {
//  _oldvalwidth = 0;
  dsp.fillRect(_config.left, _config.top, _width, _height, _bgcolor);
}
void SliderWidget::_reset() {
  _oldvalwidth = 0;
}
/************************
      VU WIDGET
 ************************/
#if DSP_MODEL==DSP_SSD1322
#include "arduinoFFT.h"
#include "spectrum_levels.h"
#include "spectrum_peaks.h"
#include "../../core/visualizer.h"
#include <new>
#include "../fonts/icons.h"
#include "../fonts/TinyFont3.h"
#include "../fonts/TinyFont5.h"
std::atomic<bool> VuWidget::_spectrumEnabled{true};
std::atomic<uint32_t> VuWidget::_spectrumGeneration{0};
static portMUX_TYPE spectrumMux = portMUX_INITIALIZER_UNLOCKED;
static SpectrumPeaks::Peak spectrumPeaks[16];
// Accessed only under spectrumMux, alongside the peak states.
static bool fftPeaksEnabled=true;
static uint32_t fftPeaksChangedAt=0;

void VuWidget::setFftPeaksEnabled(bool enabled) {
    portENTER_CRITICAL(&spectrumMux);
    if (fftPeaksEnabled!=enabled) {
        fftPeaksEnabled=enabled;
        fftPeaksChangedAt=millis();
        for (auto& peak : spectrumPeaks) peak.reset();
    }
    portEXIT_CRITICAL(&spectrumMux);
}

static uint32_t spectrumPublishedAt = 0, spectrumPublishedGeneration = 0;
static bool spectrumValid = false;
constexpr int16_t visualizerBadgeGap = 4;
constexpr int16_t visualizerTop = 37; // Track text ends at row 35; row 36 is a gap.
struct VisualizerDisplayCounters {
    std::atomic<uint32_t> samples{0}, badgeChanges{0}, gapWrites{0};
};
static VisualizerDisplayCounters visualizerCounters[2];

VuWidget::VisualizerDisplayChecks VuWidget::visualizerDisplayChecks(bool spectrum) {
    const auto& counters = visualizerCounters[spectrum];
    return {counters.samples.load(), counters.badgeChanges.load(), counters.gapWrites.load()};
}

VuWidget::~VuWidget() {
    endSpectrumWorker();
}

void VuWidget::endSpectrumWorker() {
    if (!_fftTask && !_FFT && !_fftInput && !_vReal && !_vImag && !_windowCoefficients) return;
    // The producer and lifecycle manager are the same main/audio task. No new
    // PCM capture can start while this waits for an in-flight FFT to finish.
    if (_fftTask) {
        _fftWorkerStop.store(true);
        xTaskNotifyGive(_fftTask);
        while (!_fftWorkerStopped.load()) vTaskDelay(1);
        // Worker acknowledged stop and no longer accesses buffers. Delete it from
        // its owner rather than racing a self-delete with buffer teardown.
        vTaskDelete(_fftTask);
        _fftTask = nullptr;
    }
    delete _FFT;
    _FFT = nullptr;
    free(_vReal); free(_vImag); free(_windowCoefficients); free(_fftInput);
    _vReal = _vImag = _windowCoefficients = nullptr;
    _fftInput = nullptr;
    _windowReady = false;
    _bandCacheRate = 0;
    _fftWindowSum = 0.0f;
    _captureRate = 0;
    _captureSequence = 0;
    resetAudioAnalysis();
}

float VuWidget::_bandValues[MAX_BANDS] = {0};


void VuWidget::init(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor) {
  
    Widget::init(wconf, bgcolor, bgcolor);
    _vumaxcolor = vumaxcolor;
    _vumincolor = vumincolor;
    _bands = bands;

    // Nowe przypisania z struktury bands
    fft_height     = 63 - visualizerTop;
    fft_hspace     = 2;
    fft_vspace     = 2;
		
	// Processor and renderer use the same fixed 16-band spectrum.

    memset(_bandValues, 0, sizeof(_bandValues));

    _fftSampleCount = 0;
    _vuDecorationsDrawn = false;
    _sampleRate = 44100;
    
    // Only the separate PCM receiver starts a worker; the display allocates none.
}


void VuWidget::resetAudioAnalysis() {
    _fftSampleCount = 0;
    _lastAudioMillis = 0;
    _captureGeneration = _spectrumGeneration.load();
    portENTER_CRITICAL(&_fftInputMux);
    _captureSlot = -1;
    for (auto& frame : _fftFrames)
        if (frame.state != FrameState::Reading) frame.state = FrameState::Free;
    portEXIT_CRITICAL(&_fftInputMux);
    portENTER_CRITICAL(&spectrumMux);
    _analysisEpoch.fetch_add(1);
    memset(_bandValues, 0, sizeof(_bandValues));
    for (auto& peak : spectrumPeaks) peak.reset();
    spectrumValid = false;
    portEXIT_CRITICAL(&spectrumMux);
}

bool VuWidget::beginSpectrumWorker() {
    if (_fftTask) return true;
    _fftWorkerStop.store(false);
    _fftWorkerStopped.store(false);
    _windowReady = false;
    _bandCacheRate = 0;
    // Lifecycle changes run between audio-service calls, never in the web task.
    // Retain the original memory preference and FFT math while spectrum is on.
    _fftInput = static_cast<int16_t*>(ps_calloc(FFT_INPUT_BLOCKS * FFT_SIZE, sizeof(int16_t)));
    if (!_fftInput) _fftInput = static_cast<int16_t*>(calloc(FFT_INPUT_BLOCKS * FFT_SIZE, sizeof(int16_t)));
    _vReal = static_cast<float*>(ps_calloc(FFT_SIZE, sizeof(float)));
    if (!_vReal) _vReal = static_cast<float*>(calloc(FFT_SIZE, sizeof(float)));
    _vImag = static_cast<float*>(ps_calloc(FFT_SIZE, sizeof(float)));
    if (!_vImag) _vImag = static_cast<float*>(calloc(FFT_SIZE, sizeof(float)));
    _windowCoefficients = static_cast<float*>(calloc(FFT_SIZE / 2, sizeof(float)));
    if (!_windowCoefficients)
        _windowCoefficients = static_cast<float*>(ps_calloc(FFT_SIZE / 2, sizeof(float)));
    if (_fftInput && _vReal && _vImag && _windowCoefficients) {
        // Fixed-size transforms and explicit window/magnitude calls do not use
        // ArduinoFFT's stored sampling frequency. Band mapping uses _sampleRate.
        // Keep these resources until spectrum is disabled; never reallocate on rate changes.
        _FFT = new (std::nothrow) ArduinoFFT<float>(_vReal, _vImag, FFT_SIZE, _sampleRate);
        _fftWindowSum = SpectrumLevels::windowSum(FFT_SIZE, FFT_SIZE);
    }
    // CPU1 also runs Arduino loopTask/audio at priority 1. Keep FFT below it.
    if (_FFT &&
        xTaskCreatePinnedToCore(_fftWorkerEntry, "fft", 4096, this, tskIDLE_PRIORITY, &_fftTask, 1) == pdPASS)
        return true;
    _fftTask = nullptr;
    endSpectrumWorker();
    return false;
}

int VuWidget::_claimCaptureSlot() {
    int slot = -1;
    portENTER_CRITICAL(&_fftInputMux);
    for (int i = 0; i < FFT_INPUT_BLOCKS; ++i) {
        if (_fftFrames[i].state == FrameState::Free) { slot = i; break; }
        if (_fftFrames[i].state == FrameState::Ready &&
            (slot < 0 || int32_t(_fftFrames[i].sequence - _fftFrames[slot].sequence) < 0))
            slot = i;
    }
    if (slot >= 0) _fftFrames[slot].state = FrameState::Writing;
    portEXIT_CRITICAL(&_fftInputMux);
    return slot; // Never overwrite the worker's Reading block or wait for it.
}

void VuWidget::processAudioData(const int16_t* samples, size_t numSamples, uint32_t sampleRate, uint8_t channels) {
    if (!_fftTask || !spectrumEnabled() || !samples || !numSamples || !sampleRate) return;
    if (channels!=1 && channels!=2) return;
    const size_t frames=numSamples/channels;
    if (!frames) return;
    const uint32_t now = millis();
    const uint32_t generation = _spectrumGeneration.load();
    if (_captureRate != sampleRate || _captureGeneration != generation ||
        (_lastAudioMillis && now - _lastAudioMillis > 100))
        resetAudioAnalysis(); // Do not mix rates, sessions or playback gaps.
    _captureRate = sampleRate;
    _lastAudioMillis = now;
    size_t offset = 0;
    while (offset < frames) {
        if (_captureSlot < 0) _captureSlot = _claimCaptureSlot();
        if (_captureSlot < 0) { _fftSampleCount = 0; return; }
        const size_t space = FFT_SIZE - _fftSampleCount;
        const size_t count = frames - offset < space ? frames - offset : space;
        int16_t* destination=_fftInput + _captureSlot * FFT_SIZE + _fftSampleCount;
        if (channels==1) {
            memcpy(destination,samples+offset,count*sizeof(int16_t));
        } else {
            // Same signed 32-bit L/R average and truncation as the former
            // temporary mono array, written directly into the owned input slot.
            const int16_t* source=samples+offset*2;
            for (size_t i=0;i<count;++i)
                destination[i]=(int32_t(source[i*2])+source[i*2+1])/2;
        }
        offset += count;
        _fftSampleCount += count;
        if (_fftSampleCount == FFT_SIZE) {
            portENTER_CRITICAL(&_fftInputMux);
            auto& frame = _fftFrames[_captureSlot];
            frame.rate = sampleRate;
            frame.generation = _captureGeneration;
            frame.epoch = _analysisEpoch.load();
            frame.capturedAt = now;
            frame.sequence = ++_captureSequence;
            frame.state = FrameState::Ready;
            portEXIT_CRITICAL(&_fftInputMux);
            _captureSlot = -1;
            _fftSampleCount = 0;
            xTaskNotifyGive(_fftTask);
        }
    }
}

void VuWidget::_fftWorkerEntry(void* context) {
    static_cast<VuWidget*>(context)->_runSpectrumWorker();
}

void VuWidget::_runSpectrumWorker() {
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (_fftWorkerStop.load()) break;
        int slot = -1;
        FftFrame frame;
        portENTER_CRITICAL(&_fftInputMux);
        for (int i = 0; i < FFT_INPUT_BLOCKS; ++i)
            if (_fftFrames[i].state == FrameState::Ready &&
                (slot < 0 || int32_t(_fftFrames[i].sequence - _fftFrames[slot].sequence) > 0))
                slot = i;
        if (slot >= 0) {
            frame = _fftFrames[slot];
            for (auto& queued : _fftFrames)
                if (queued.state == FrameState::Ready) queued.state = FrameState::Free;
            _fftFrames[slot].state = FrameState::Reading;
        }
        portEXIT_CRITICAL(&_fftInputMux);
        if (slot < 0) continue;

        if (spectrumEnabled() && frame.generation == _spectrumGeneration.load() &&
            frame.epoch == _analysisEpoch.load() &&
            uint32_t(millis() - frame.capturedAt) <= SpectrumPeaks::STALE_MS) {
            _sampleRate = frame.rate; // Rebuild band bins on rate changes, without heap churn.
            const int16_t* pcm = _fftInput + slot * FFT_SIZE;
            for (size_t i = 0; i < FFT_SIZE; ++i) _vReal[i] = pcm[i] / 32768.0f;
            _frameGeneration = frame.generation;
            _frameEpoch = frame.epoch;
            _frameCapturedAt = frame.capturedAt;
            _processFFT();
        }
        portENTER_CRITICAL(&_fftInputMux);
        _fftFrames[slot].state = FrameState::Free;
        portEXIT_CRITICAL(&_fftInputMux);
        vTaskDelay(1); // Yield between FFT frames; audio can preempt throughout.
    }
    _fftWorkerStopped.store(true);
    // Owner joins and deletes the task. Do not self-delete: the owner must
    // know there is no remaining buffer access before releasing PSRAM.
    for (;;) vTaskSuspend(nullptr);
}

void VuWidget::_processFFT() {
    if (!_FFT) return; // Only the worker calls this, with a complete 2048-sample block.
    float mean = 0.0f;
    for (size_t i = 0; i < FFT_SIZE; ++i) mean += _vReal[i];
    mean /= FFT_SIZE;
    for (size_t i = 0; i < FFT_SIZE; ++i) {
        _vReal[i] -= mean;
        _vImag[i] = 0.0f;
    }
    if (!_windowReady) {
        // Generate the library's exact Hann factors once while applying the window.
        _FFT->windowing(_vReal, FFT_SIZE, FFT_WIN_TYP_HANN, FFT_FORWARD, _windowCoefficients);
        _windowReady = true;
    } else {
        _FFT->windowing(_vReal, FFT_SIZE, FFTWindow::Precompiled, FFT_FORWARD, _windowCoefficients);
    }
    _FFT->compute(FFT_FORWARD);
    // Keep complex bins: band selection below computes magnitudes only for
    // the winners, avoiding a separate magnitude pass over all 1025 bins.
    _calculateBands();
}

void VuWidget::_cacheBandBins() {
    // Nominal centers; shared logarithmic boundaries avoid gaps or double counting.
    static constexpr float centers[] = {
        30, 60, 100, 160, 250, 500, 750, 1000,
        1500, 2000, 3000, 4000, 6000, 8000, 12000, 16000
    };
    static_assert(sizeof(centers) / sizeof(centers[0]) == NUM_BANDS,
                  "FFT center count must match the display bands");
    float bandFreqLimits[NUM_BANDS + 1];
    bandFreqLimits[0] = 20.0f;
    for (int i = 1; i < NUM_BANDS; ++i)
        bandFreqLimits[i] = sqrtf(centers[i - 1] * centers[i]);
    bandFreqLimits[NUM_BANDS] = 20000.0f; // bandBins also limits to Nyquist.
    for (int band = 0; band < NUM_BANDS; band++) {
        int startIdx, endIdx;
        const bool valid = SpectrumLevels::bandBins(bandFreqLimits[band], bandFreqLimits[band + 1],
                                                    _sampleRate, FFT_SIZE, startIdx, endIdx);
        _bandStarts[band] = valid ? startIdx : 0;
        _bandEnds[band] = valid ? endIdx : 0;
    }
    _bandCacheRate = _sampleRate;
}

void VuWidget::_calculateBands() {
    float nextBands[MAX_BANDS] = {};
    if (_bandCacheRate != _sampleRate) _cacheBandBins();
    for (int band = 0; band < NUM_BANDS; band++) {
        const int startIdx = _bandStarts[band], endIdx = _bandEnds[band];
        if (startIdx >= endIdx) continue;

        // Magnitude ordering follows squared complex magnitude. Scan only
        // this band's cached AC bins, retaining the original strongest-bin rule.
        float peakPower=0.0f;
        int peakBin=startIdx;
        for (int i=startIdx;i<endIdx;++i) {
            const float real=_vReal[i], imag=_vImag[i];
            const float power=real*real+imag*imag;
            if (power>peakPower) { peakPower=power; peakBin=i; }
        }
        if (!(peakPower>0.0f)) continue;
        float peakMagnitude=_vReal[peakBin];
        float peakImaginary=_vImag[peakBin];
        // In the bundled arduinoFFT 2.0.4 this overload converts (samples/2)+1
        // bins. samples=1 converts exactly one scalar pair, using the same
        // magnitude approximation as the former full-spectrum pass.
        _FFT->complexToMagnitude(&peakMagnitude,&peakImaginary,1);
        nextBands[band] = SpectrumLevels::magnitudeToLevel(peakMagnitude, _fftWindowSum);
    }
    portENTER_CRITICAL(&spectrumMux);
    const uint32_t now = millis();
    if (!spectrumEnabled() || _frameGeneration != _spectrumGeneration.load() ||
        _frameEpoch != _analysisEpoch.load() ||
        uint32_t(now - _frameCapturedAt) > SpectrumPeaks::STALE_MS) {
        portEXIT_CRITICAL(&spectrumMux);
        return;
    }
    memcpy(_bandValues, nextBands, sizeof(nextBands));
    if (fftPeaksEnabled && int32_t(_frameCapturedAt-fftPeaksChangedAt)>=0) {
        for (int band = 0; band < NUM_BANDS; ++band)
            spectrumPeaks[band].observe(nextBands[band], _frameCapturedAt);
    }
    spectrumPublishedAt = _frameCapturedAt;
    spectrumPublishedGeneration = _frameGeneration;
    spectrumValid = true;
    portEXIT_CRITICAL(&spectrumMux);
}


//////////////////////////////////////////////////////////////////////////////////////////
void VuWidget::_drawFFT() {
    float snapshot[MAX_BANDS] = {}, peakSnapshot[NUM_BANDS] = {};
    portENTER_CRITICAL(&spectrumMux);
    const bool drawPeaks=fftPeaksEnabled;
    const uint32_t currentTime = millis();
    const bool fresh = spectrumValid &&
        spectrumPublishedGeneration == _spectrumGeneration.load() &&
        uint32_t(currentTime - spectrumPublishedAt) <= SpectrumPeaks::STALE_MS;
    if (fresh) {
        memcpy(snapshot, _bandValues, sizeof(snapshot));
        if (drawPeaks) {
            for (int band = 0; band < NUM_BANDS; ++band)
                peakSnapshot[band] = spectrumPeaks[band].value(currentTime);
        }
    }
    portEXIT_CRITICAL(&spectrumMux);
	
    constexpr int16_t startX = 2;
    constexpr int16_t bottomY = 63;
    const int16_t badgeLeft = fullbitrateConf.widget.left;
    const int16_t availableWidth = badgeLeft - visualizerBadgeGap - startX;
    const int16_t barWidth = (availableWidth - (NUM_BANDS - 1) * fft_hspace) / NUM_BANDS;
    if (barWidth <= 0) return;

    const int16_t pitch = barWidth + fft_hspace;
    const int16_t firstX = badgeLeft - visualizerBadgeGap - (NUM_BANDS * pitch - fft_hspace);
    const uint8_t singleBarHeight = fft_height;
    const uint8_t spacing = fft_vspace ? fft_vspace : 1;

    // Clear the spectrum and its gap together, up to the badge's left edge.
    dsp.fillRect(0, bottomY - singleBarHeight, badgeLeft, singleBarHeight + 1, _bgcolor);
    for (int band = 0; band < NUM_BANDS; band++) {
        const int16_t barX = firstX + band * pitch;
        float targetValue = player.isRunning() ? snapshot[band] : 0.0f;
        if (targetValue > 1.0f) targetValue = 1.0f;
        if (targetValue < 0.0f) targetValue = 0.0f;

        // Equal immediate rise/fall: only the separate peak markers hold/decay.
        const float currentValue = targetValue;
        uint8_t barHeight = SpectrumLevels::steps(currentValue, singleBarHeight);

        // Peaks are captured independently, once per actual FFT frame.
        const float peakLevel = drawPeaks && player.isRunning() ? peakSnapshot[band] : 0.0f;
        const uint8_t peakHeight = drawPeaks ? SpectrumLevels::steps(peakLevel, singleBarHeight) : 0;

        if (barHeight > 0) {
            if (_fftMode1) {
                // Use the same pixel height and baseline as solid bars. Gaps
                // affect appearance only, never the displayed dB level.
                const int topY = bottomY - barHeight;
                for (int y = bottomY - 1; y >= topY; y -= spacing) {
                    dsp.fillRect(barX, y, barWidth, 1, _vumaxcolor);
                }
                // A partial top segment retains single-pixel levels between grid lines.
                if ((barHeight - 1) % spacing)
                    dsp.fillRect(barX, topY, barWidth, 1, _vumaxcolor);
            } else {
                dsp.fillRect(barX, bottomY - barHeight, barWidth, barHeight, GRAY_5);
            }
        }

        if (drawPeaks) {
            if (peakHeight > barHeight && peakHeight > 0) {
                uint8_t peakY = bottomY - peakHeight;
                dsp.fillRect(barX, peakY, barWidth, 1, TFT_FG);
            }
        }
    }
}
float mapFloat(float x, float in_min, float in_max, float out_min, float out_max);

void VuWidget::_drawVu() {
  const WidgetConfig vuConfig = {2, 49, 1, WA_CENTER};
  const int16_t barLeft = vuConfig.left + (_fftMode1 ? 12 : 10);
  constexpr uint16_t segments = 20;
  constexpr uint16_t pitch = VuMeter::WIDTH / segments;
  constexpr uint16_t segmentWidth = pitch - 2;
  constexpr uint16_t segmentHeight = 4;
  constexpr uint16_t verticalGap = 2;
  const int16_t segmentTopL = vuConfig.top - 2 + 1 + verticalGap;
  const int16_t segmentTopR = segmentTopL + segmentHeight + verticalGap;
  const uint16_t frameHeight = _fftMode1 ? 2 * segmentHeight + 3 * verticalGap + 2 : 17;
  if (!_active || _locked) return;
  // Direct 0..VuMeter::WIDTH dB-scaled widths; no inversion or moving reference.
  const bool played = player.isRunning();
  const auto vu = config.store.vumeter && played ? VuMeter::levels() : VuMeter::Levels{};
  const uint32_t now = millis();
  _vuPeakL.observe(vu.rmsLeft, now);
  _vuPeakR.observe(vu.rmsRight, now);
  _peakL = _vuPeakL.pixels(now);
  _peakR = _vuPeakR.pixels(now);
  _measL = vu.rmsLeft;
  _measR = vu.rmsRight;
  if (!played) {
    _peakL = 0;
    _peakR = 0;
    _vuPeakL.reset();
    _vuPeakR.reset();
  }
  if (_measL < 0) _measL = 0;
  if (_measL > _maxDimension) _measL = _maxDimension;
  if (_measR < 0) _measR = 0;
  if (_measR > _maxDimension) _measR = _maxDimension;
  if (!_vuDecorationsDrawn || _vuClearGeneration != dsp.clearGeneration()) {
    // In standard mode the left border sits directly beside the first bar pixel.
    constexpr int16_t frameInset = 9;
    dsp.drawRect(vuConfig.left + frameInset, vuConfig.top - 2,
                 _maxDimension + 13 - frameInset, frameHeight, GRAY_5);
    dsp.setTextSize(vuConfig.textsize);
    dsp.setFont(&TinyFont5);
    dsp.setTextColor(TFT_FG, _bgcolor);
    dsp.setCursor(vuConfig.left + 1, vuConfig.top + 4);
    dsp.print("L");
    dsp.setCursor(vuConfig.left + 1, vuConfig.top + 7 + 6);
    dsp.print("R");
    // Match the L/R font and center each label over its actual dB position.
    dsp.setFont(&TinyFont5);
    const char* const scaleLabels[] = {"-60", "-45", "-30", "-15", "0dB"};
    const int16_t scaleBaseline = vuConfig.top - 6;
    for (uint8_t mark = 0; mark < 5; ++mark) {
      const int16_t tickX = vuConfig.left + 12 + (_maxDimension * mark) / 4 - (mark == 0 ? 3 : 0);
      int16_t boundsLeft, boundsTop;
      uint16_t labelWidth, labelHeight;
      dsp.getTextBounds(scaleLabels[mark], 0, 0,
                        &boundsLeft, &boundsTop, &labelWidth, &labelHeight);
      dsp.setCursor(tickX - static_cast<int16_t>(labelWidth) / 2 - boundsLeft,
                    scaleBaseline);
      dsp.print(scaleLabels[mark]);
      dsp.drawLine(tickX, vuConfig.top - 2, tickX, vuConfig.top - 5, GRAY_9);
    }
    dsp.setFont();
    _vuDecorationsDrawn = true;
    _vuClearGeneration = dsp.clearGeneration();
  }
  if (vuConfig.align) {
#ifndef BOOMBOX_STYLE
    const uint16_t clearWidth = _maxDimension + (_fftMode1 ? 0 : 1);
    dsp.fillRect(barLeft, vuConfig.top, clearWidth, 6, _bgcolor);
    dsp.fillRect(barLeft, vuConfig.top + 7, clearWidth, 6, _bgcolor);
    if (_fftMode1) {
      // The shared "Segmented bars" option also selects the VU appearance.
      // Twenty 10-pixel cells cover 200 pixels: 8x4 blocks + a 2-pixel gap.
      for (uint16_t segment = 0; segment < segments; ++segment) {
        const uint16_t threshold = (segment + 1) * pitch;
        const int16_t left = barLeft + segment * pitch;
        if (_measL >= threshold)
          dsp.fillRect(left, segmentTopL, segmentWidth, segmentHeight, GRAY_3);
        if (_measR >= threshold)
          dsp.fillRect(left, segmentTopR, segmentWidth, segmentHeight, GRAY_3);
      }
    } else {
      for (int x = 0; x < _measL; x++) {
        for (int y = 0; y < 6; y++) {
          if ((x + y) % 2 == 0) {
            dsp.drawPixel(barLeft + x, vuConfig.top + y, GRAY_3);
          } else {
            dsp.drawPixel(barLeft + x, vuConfig.top + y, _bgcolor);
          }
        }
      }
      for (int x = 0; x < _measR; x++) {
        for (int y = 0; y < 6; y++) {
          if ((x + y) % 2 == 0) {
            dsp.drawPixel(barLeft + x, vuConfig.top + 7 + y, GRAY_3);
          } else {
            dsp.drawPixel(barLeft + x, vuConfig.top + 7 + y, _bgcolor);
          }
        }
      }
    }
#endif
  } else {
    dsp.fillRect(vuConfig.left, vuConfig.top, 210, _maxDimension + 7 + 6, _bgcolor);
    for (int y_offset = 0; y_offset < _measL; y_offset++) {
      int y = vuConfig.top + _maxDimension - 1 - y_offset;
      for (int x = 0; x < 210; x++) {
        if ((x + y_offset) % 2 == 0) {
          dsp.drawPixel(vuConfig.left + x, y, GRAY_3);
        } else {
          dsp.drawPixel(vuConfig.left + x, y, _bgcolor);
        }
      }
    }
    for (int y_offset = 0; y_offset < _measR; y_offset++) {
      int y = vuConfig.top + 7 + _maxDimension - 1 - y_offset;
      for (int x = 0; x < 210; x++) {
        if ((x + y_offset) % 2 == 0) {
          dsp.drawPixel(vuConfig.left + x, y, GRAY_3);
        } else {
          dsp.drawPixel(vuConfig.left + x, y, _bgcolor);
        }
      }
    }
  }
  if (vuConfig.align) {
    if (!_peakOn) return;
    if (_fftMode1) {
      // Match the last fully reached segment, with the same shape and gaps.
      const uint16_t peakSegmentsL = _peakL / pitch;
      const uint16_t peakSegmentsR = _peakR / pitch;
      if (peakSegmentsL)
        dsp.fillRect(barLeft + (peakSegmentsL - 1) * pitch,
                     segmentTopL, segmentWidth, segmentHeight, GRAY_5);
      if (peakSegmentsR)
        dsp.fillRect(barLeft + (peakSegmentsR - 1) * pitch,
                     segmentTopR, segmentWidth, segmentHeight, GRAY_5);
    } else {
      dsp.fillRect(barLeft + _peakL, vuConfig.top, 1, 6, TFT_FG);
      dsp.fillRect(barLeft + _peakR, vuConfig.top + 7, 1, 6, TFT_FG);
    }
  } else if (_peakOn) {
    dsp.fillRect(vuConfig.left, vuConfig.top + _maxDimension - _peakL - 1, 210, 1, TFT_FG);
    dsp.fillRect(vuConfig.left, vuConfig.top + 7 + _maxDimension - _peakR - 1, 210, 1, TFT_FG);
  }
}

void VuWidget::_draw() {
    if (!_active || _locked) { _drawLimiter.reset(); return; }
    if (!_drawLimiter.due(millis())) return;
    const bool segmented = Visualizer::segmented();
    const bool spectrum = spectrumEnabled();

    // Compare each mode on the display task before and after rendering.
    static uint32_t lastDisplayCheck[2] = {};
    const uint32_t now = millis();
    const bool checkDisplay = player.isRunning() &&
                              uint32_t(now - lastDisplayCheck[spectrum]) >= 1000;
    const int16_t badgeLeft = fullbitrateConf.widget.left;
    const auto badgeHash = [badgeLeft]() {
        uint32_t hash = 2166136261u;
        for (int16_t y = fullbitrateConf.widget.top; y < dsp.height(); ++y)
            for (int16_t x = badgeLeft; x < dsp.width(); ++x)
                hash = (hash ^ dsp.grayPixel(x,y)) * 16777619u;
        return hash;
    };
    const uint32_t before = checkDisplay ? badgeHash() : 0;

    // The segmented VU frame has equal 2-pixel vertical gaps. Rebuild its
    // decorations when switching styles, including the former bottom border.
    if (!spectrum && _fftMode1 != segmented) _clear();
    _fftMode1 = segmented;
    _peakOn = Visualizer::peaks();
    if (_lastSpectrum != spectrum) {
        _clear();
        _peakL = _peakR = _measL = _measR = 0;
        _vuPeakL.reset();
        _vuPeakR.reset();
        _lastSpectrum = spectrum;
    }
    if (spectrum) _drawFFT(); else _drawVu();

    if (checkDisplay) {
        lastDisplayCheck[spectrum] = now;
        auto& counters = visualizerCounters[spectrum];
        if (badgeHash() != before) counters.badgeChanges.fetch_add(1);
        bool gapWritten = false;
        for (int16_t y = fullbitrateConf.widget.top; y < dsp.height(); ++y)
            for (int16_t x = badgeLeft - visualizerBadgeGap; x < badgeLeft; ++x)
                gapWritten |= dsp.grayPixel(x,y) != (_bgcolor & 0x0F);
        if (gapWritten) counters.gapWrites.fetch_add(1);
        counters.samples.fetch_add(1);
    }
}

void VuWidget::loop() {
    if (_active && !_locked) _draw(); else _drawLimiter.reset();
}

void VuWidget::_clear() {
    // Clear both visualizations through row 63, stopping before the codec badge.
    _vuDecorationsDrawn = false;
    dsp.fillRect(0, visualizerTop, fullbitrateConf.widget.left, 64 - visualizerTop, _bgcolor);
}

#else
#if !defined(DSP_LCD) && !defined(DSP_OLED)
VuWidget::~VuWidget() {
  if(_canvas) free(_canvas);
}

void VuWidget::init(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor) {
  Widget::init(wconf, bgcolor, bgcolor);
  _vumaxcolor = vumaxcolor;
  _vumincolor = vumincolor;
  _bands = bands;
  _canvas = new Canvas(_bands.width * 2 + _bands.space, _bands.height);
}


void VuWidget::_draw(){
  if(!_active || _locked) return;
#if !defined(USE_NEXTION) && I2S_DOUT==255
/*  static uint8_t cc = 0;
  cc++;
  if(cc>0){
    player.getVUlevel();
    cc=0;
  }*/
#endif
  static uint16_t measL, measR;
  uint16_t bandColor;
  uint16_t dimension = _config.align?_bands.width:_bands.height;
  uint16_t vulevel = player.get_VUlevel(dimension);
  
  uint8_t L = (vulevel >> 8) & 0xFF;
  uint8_t R = vulevel & 0xFF;
  
  bool played = player.isRunning();
  if(played){
    measL=(L>=measL)?measL + _bands.fadespeed:L;
    measR=(R>=measR)?measR + _bands.fadespeed:R;
  }else{
    if(measL<dimension) measL += _bands.fadespeed;
    if(measR<dimension) measR += _bands.fadespeed;
  }
  if(measL>dimension) measL=dimension;
  if(measR>dimension) measR=dimension;
  uint8_t h=(dimension/_bands.perheight)-_bands.vspace;
  _canvas->fillRect(0,0,_bands.width * 2 + _bands.space,_bands.height, _bgcolor);
  for(int i=0; i<dimension; i++){
    if(i%(dimension/_bands.perheight)==0){
      if(_config.align){
        #ifndef BOOMBOX_STYLE
          bandColor = (i>_bands.width-(_bands.width/_bands.perheight)*4)?_vumaxcolor:_vumincolor;
          _canvas->fillRect(i, 0, h, _bands.height, bandColor);
          _canvas->fillRect(i + _bands.width + _bands.space, 0, h, _bands.height, bandColor);
        #else
          bandColor = (i>(_bands.width/_bands.perheight))?_vumincolor:_vumaxcolor;
          _canvas->fillRect(i, 0, h, _bands.height, bandColor);
          bandColor = (i>_bands.width-(_bands.width/_bands.perheight)*3)?_vumaxcolor:_vumincolor;
          _canvas->fillRect(i + _bands.width + _bands.space, 0, h, _bands.height, bandColor);
        #endif
      }else{
        bandColor = (i<(_bands.height/_bands.perheight)*3)?_vumaxcolor:_vumincolor;
        _canvas->fillRect(0, i, _bands.width, h, bandColor);
        _canvas->fillRect(_bands.width + _bands.space, i, _bands.width, h, bandColor);
      }
    }
  }
  if(_config.align){
    #ifndef BOOMBOX_STYLE
      _canvas->fillRect(_bands.width-measL, 0, measL, _bands.width, _bgcolor);
      _canvas->fillRect(_bands.width * 2 + _bands.space - measR, 0, measR, _bands.width, _bgcolor);
      dsp.drawRGBBitmap(_config.left, _config.top, _canvas->getBuffer(), _bands.width * 2 + _bands.space, _bands.height);
    #else
      _canvas->fillRect(0, 0, _bands.width-(_bands.width-measL), _bands.width, _bgcolor);
      _canvas->fillRect(_bands.width * 2 + _bands.space - measR, 0, measR, _bands.width, _bgcolor);
      dsp.startWrite();
      dsp.setAddrWindow(_config.left, _config.top, _bands.width * 2 + _bands.space, _bands.height);
      dsp.writePixels((uint16_t*)_canvas->getBuffer(), (_bands.width * 2 + _bands.space)*_bands.height);
      dsp.endWrite();
    #endif
  }else{
    _canvas->fillRect(0, 0, _bands.width, measL, _bgcolor);
    _canvas->fillRect(_bands.width + _bands.space, 0, _bands.width, measR, _bgcolor);
    dsp.startWrite();
    dsp.setAddrWindow(_config.left, _config.top, _bands.width * 2 + _bands.space, _bands.height);
    dsp.writePixels((uint16_t*)_canvas->getBuffer(), (_bands.width * 2 + _bands.space)*_bands.height);
    dsp.endWrite();
  }
}

void VuWidget::loop(){
  if(_active && !_locked) _draw();
}

void VuWidget::_clear(){
  dsp.fillRect(_config.left, _config.top, _bands.width * 2 + _bands.space, _bands.height, _bgcolor);
}
#else // DSP_LCD
VuWidget::~VuWidget() { }
void VuWidget::init(WidgetConfig wconf, VUBandsConfig bands, uint16_t vumaxcolor, uint16_t vumincolor, uint16_t bgcolor) {
  Widget::init(wconf, bgcolor, bgcolor);
}
void VuWidget::_draw(){ }
void VuWidget::loop(){ }
void VuWidget::_clear(){ }
#endif

#endif // SSD1322 VU

/************************
      NUM & CLOCK
 ************************/
#if !defined(DSP_LCD)
  #if TIME_SIZE<19 //19->NOKIA
  const GFXfont* Clock_GFXfontPtr = nullptr;
  #define CLOCKFONT5x7
  #else
  const GFXfont* Clock_GFXfontPtr = &Clock_GFXfont;
  #endif
#endif //!defined(DSP_LCD)

#if !defined(CLOCKFONT5x7) && !defined(DSP_LCD)
  inline GFXglyph *pgm_read_glyph_ptr(const GFXfont *gfxFont, uint8_t c) {
    return gfxFont->glyph + c;
  }
  uint8_t _charWidth(unsigned char c){
    GFXglyph *glyph = pgm_read_glyph_ptr(&Clock_GFXfont, c - 0x20);
    return pgm_read_byte(&glyph->xAdvance);
  }
  uint16_t _textHeight(){
    GFXglyph *glyph = pgm_read_glyph_ptr(&Clock_GFXfont, '8' - 0x20);
    return pgm_read_byte(&glyph->height);
  }
#else //!defined(CLOCKFONT5x7) && !defined(DSP_LCD)
  uint8_t _charWidth(unsigned char c){
  #ifndef DSP_LCD
    return CHARWIDTH * TIME_SIZE;
  #else
    return 1;
  #endif
  }
  uint16_t _textHeight(){
    return CHARHEIGHT * TIME_SIZE;
  }
#endif
uint16_t _textWidth(const char *txt){
  uint16_t w = 0, l=strlen(txt);
  for(uint16_t c=0;c<l;c++) w+=_charWidth(txt[c]);
//  #if DSP_MODEL==DSP_ILI9225
//  return w+l;
//  #else
  return w;
//  #endif
}

/************************
      NUM WIDGET
 ************************/
void NumWidget::init(WidgetConfig wconf, uint16_t buffsize, bool uppercase, uint16_t fgcolor, uint16_t bgcolor) {
  Widget::init(wconf, fgcolor, bgcolor);
  _buffsize = buffsize;
  _text = (char *) malloc(sizeof(char) * _buffsize);
  memset(_text, 0, _buffsize);
  _oldtext = (char *) malloc(sizeof(char) * _buffsize);
  memset(_oldtext, 0, _buffsize);
  _textwidth = _oldtextwidth = _oldleft = 0;
  _uppercase = uppercase;
  _textheight = _textHeight();
}

void NumWidget::setText(const char* txt) {
  strlcpy(_text, txt, _buffsize);
  _getBounds();
  if (strcmp(_oldtext, _text) == 0) return;
  if (_active && !_locked) {
#ifndef DSP_LCD
    dsp.setFont(Clock_GFXfontPtr);
    dsp.setTextSize(Clock_GFXfontPtr==nullptr?TIME_SIZE:1);
    int16_t left, top;
    uint16_t width, height;
    dsp.getTextBounds(_oldtext, _oldleft, _config.top, &left, &top, &width, &height);
    dsp.fillRect(left, top, width, height, _bgcolor);
    dsp.setFont();
#else
    dsp.fillRect(_oldleft, _config.top, _oldtextwidth, _textheight, _bgcolor);
#endif
  }

  _oldtextwidth = _textwidth;
  _oldleft = _realLeft();
  if (_active && !_locked) _draw();
}

void NumWidget::setText(int val, const char *format){
  char buf[_buffsize];
  snprintf(buf, _buffsize, format, val);
  setText(buf);
}

void NumWidget::_getBounds() {
  _textwidth= _textWidth(_text);
}

void NumWidget::_draw() {
#ifndef DSP_LCD
  if(!_active || _locked || TIME_SIZE<2) return;
  dsp.setTextSize(Clock_GFXfontPtr==nullptr?TIME_SIZE:1);
  dsp.setFont(Clock_GFXfontPtr);
  dsp.setTextColor(_fgcolor, _bgcolor);
#endif
  if(!_active || _locked) return;
  dsp.setCursor(_realLeft(), _config.top);
  dsp.print(_text);
  strlcpy(_oldtext, _text, _buffsize);
  dsp.setFont();
}

/**************************
      PROGRESS WIDGET
 **************************/
void ProgressWidget::_progress() {
  char buf[_width + 1];
  snprintf(buf, _width, "%*s%.*s%*s", _pg <= _barwidth ? 0 : _pg - _barwidth, "", _pg <= _barwidth ? _pg : 5, ".....", _width - _pg, "");
  _pg++; if (_pg >= _width + _barwidth) _pg = 0;
  setText(buf);
}

bool ProgressWidget::_checkDelay(int m, uint32_t &tstamp) {
  if (millis() - tstamp > m) {
    tstamp = millis();
    return true;
  } else {
    return false;
  }
}

void ProgressWidget::loop() {
  if(!_active || _locked) return;
  if (_checkDelay(_speed, _scrolldelay)) {
    _progress();
  }
}

/**************************
      CLOCK WIDGET
 **************************/
void ClockWidget::init(WidgetConfig wconf, uint16_t fgcolor, uint16_t bgcolor){
  Widget::init(wconf, fgcolor, bgcolor);
  _timeheight = _textHeight();
  _fullclock = TIME_SIZE>35 || DSP_MODEL==DSP_ILI9225;
  if(_fullclock) _superfont = TIME_SIZE / 17; //magick
  else if(TIME_SIZE==19 || TIME_SIZE==2) _superfont=1;
  else _superfont=0;
  _space = (5*_superfont)/2; //magick
  #ifndef HIDE_DATE
  if(_fullclock){
    _dateheight = _superfont<4?1:2;
    _clockheight = _timeheight + _space + CHARHEIGHT * _dateheight;
  } else {
    _clockheight = _timeheight;
  }
  #else
    _clockheight = _timeheight;
  #endif
  _getTimeBounds();
#ifdef PSFBUFFER
  _fb = new psFrameBuffer(dsp.width(), dsp.height());
  _begin();
#endif
}

void ClockWidget::_begin(){
#ifdef PSFBUFFER
  _fb->begin(&dsp, _clockleft, _config.top-_timeheight, _clockwidth, _clockheight+1, config.theme.background);
#endif
}

bool ClockWidget::_getTime(){
  char current[sizeof(_timebuffer)] = {};
  strftime(current, sizeof(current), "%H:%M", &network.timeinfo);
  bool ret = strcmp(current, _timebuffer)!=0 || network.timeinfo.tm_sec==0 || _forceflag!=network.timeinfo.tm_year;
  strlcpy(_timebuffer, current, sizeof(_timebuffer));
  _forceflag = network.timeinfo.tm_year;
  return ret;
}

uint16_t ClockWidget::_left(){
  if(_fb->ready()) return 0; else return _clockleft;
}
uint16_t ClockWidget::_top(){
  if(_fb->ready()) return _timeheight; else return _config.top;
}

void ClockWidget::_getTimeBounds() {
  _timewidth = _textWidth(_timebuffer);
  uint8_t fs = _superfont>0?_superfont:TIME_SIZE;
  uint16_t rightside = CHARWIDTH * fs * 2; // seconds
  if(_fullclock){
    rightside += _space*2+1; //2space+vline
    _clockwidth = _timewidth+rightside;
  } else {
    if(_superfont==0)
      _clockwidth = _timewidth;
    else
      _clockwidth = _timewidth + rightside;
  }
  switch(_config.align){
    case WA_LEFT: _clockleft = _config.left; break;
    case WA_RIGHT: _clockleft = dsp.width()-_clockwidth-_config.left; break;
    default:
      _clockleft = (dsp.width()/2 - _clockwidth/2)+_config.left;
      break;
  }
  char buf[4];
  strftime(buf, 4, "%H", &network.timeinfo);
  _dotsleft=_textWidth(buf);
}

#ifndef DSP_LCD

Adafruit_GFX& ClockWidget::getRealDsp(){
#ifdef PSFBUFFER
  if (_fb && _fb->ready()) return *_fb;
#endif
  return dsp;
}

void ClockWidget::_printClock(bool force){
  auto& gfx = getRealDsp();
  gfx.setTextSize(Clock_GFXfontPtr==nullptr?TIME_SIZE:1);
  gfx.setFont(Clock_GFXfontPtr);
  bool clockInTitle=!config.isScreensaver && _config.top<_timeheight; //DSP_SSD1306x32
  if(force){
    _clearClock();
    _getTimeBounds();
    #ifndef DSP_OLED
    if(CLOCKFONT_MONO) {
      gfx.setTextColor(config.theme.clockbg, config.theme.background);
      gfx.setCursor(_left(), _top());
      gfx.print("88:88");
    }
    #endif
    if(clockInTitle)
      gfx.setTextColor(config.theme.meta, config.theme.metabg);
    else
      gfx.setTextColor(config.theme.clock, config.theme.background);
    gfx.setCursor(_left(), _top());
    gfx.print(_timebuffer);
    #if DSP_MODEL==DSP_SSD1322
    if (!config.isScreensaver) {
      gfx.setFont();
      gfx.setTextSize(1);
      snprintf(_tmp, sizeof(_tmp), "%02d.%02d.%04d", network.timeinfo.tm_mday,
               network.timeinfo.tm_mon + 1, network.timeinfo.tm_year + 1900);
      const char* date = utf8Rus(_tmp, true);
      const uint16_t dateWidth = strlen(date) * CHARWIDTH;
      // Fixed-width numeric date stays within the reserved right-hand area.
      gfx.fillRect(dsp.width() - 64, 0, 64, CHARHEIGHT + 1, config.theme.background);
      gfx.setCursor(dsp.width() - dateWidth, 1);
      gfx.setTextColor(config.theme.clock, config.theme.background);
      gfx.print(date);
    }
    #endif
    if(_fullclock){
      // lines, date & dow
      bool fullClockOnScreensaver = (!config.isScreensaver || (_fb->ready() && FULL_SCR_CLOCK));
      _linesleft = _left()+_timewidth+_space;
      if(fullClockOnScreensaver){
        gfx.drawFastVLine(_linesleft, _top()-_timeheight, _timeheight, config.theme.div);
        gfx.drawFastHLine(_linesleft, _top()-(_timeheight)/2, CHARWIDTH * _superfont * 2 + _space, config.theme.div);
        gfx.setFont();
        gfx.setTextSize(_superfont);
        gfx.setCursor(_linesleft+_space+1, _top()-CHARHEIGHT * _superfont);
        gfx.setTextColor(config.theme.dow, config.theme.background);
        gfx.print(utf8Rus(LANG::dow[network.timeinfo.tm_wday], false));
        sprintf(_tmp, "%2d %s %d", network.timeinfo.tm_mday,LANG::mnths[network.timeinfo.tm_mon], network.timeinfo.tm_year+1900);
        #ifndef HIDE_DATE
        strlcpy(_datebuf, utf8Rus(_tmp, true), sizeof(_datebuf));
        uint16_t _datewidth = strlen(_datebuf) * CHARWIDTH*_dateheight;
        gfx.setTextSize(_dateheight);
        #if DSP_MODEL==DSP_GC9A01A
        gfx.setCursor((dsp.width()-_datewidth)/2, _top() + _space);
        #else
        gfx.setCursor(_left()+_clockwidth-_datewidth, _top() + _space);
        #endif
        gfx.setTextColor(config.theme.date, config.theme.background);
        gfx.print(_datebuf);
        #endif
      }
    }
  }
  if(_fullclock || _superfont>0){
    gfx.setFont();
    gfx.setTextSize(_superfont);
    if(!_fullclock){
      #ifndef CLOCKFONT5x7
      gfx.setCursor(_left()+_timewidth+_space, _top()-_timeheight+_space);
      #else
      gfx.setCursor(_left()+_timewidth+_space, _top());
      #endif
    }else{
      gfx.setCursor(_linesleft+_space+1, _top()-_timeheight);
    }
    gfx.setTextColor(config.theme.seconds, config.theme.background);
    sprintf(_tmp, "%02d", network.timeinfo.tm_sec);
    gfx.print(_tmp);
  }
  gfx.setTextSize(Clock_GFXfontPtr==nullptr?TIME_SIZE:1);
  gfx.setFont(Clock_GFXfontPtr);
  #ifndef DSP_OLED
  gfx.setTextColor(dots ? config.theme.clock : (CLOCKFONT_MONO?config.theme.clockbg:config.theme.background), config.theme.background);
  #else
  if(clockInTitle)
    gfx.setTextColor(dots ? config.theme.meta:config.theme.metabg, config.theme.metabg);
  else
    gfx.setTextColor(dots ? config.theme.clock:config.theme.background, config.theme.background);
  #endif
  dots=!dots;
  gfx.setCursor(_left()+_dotsleft, _top());
  gfx.print(":");
  gfx.setFont();
  if(_fb->ready()) _fb->display();
}

void ClockWidget::_clearClock(){
#ifdef PSFBUFFER
  if(_fb->ready()) _fb->clear();
  else
#endif
#ifndef CLOCKFONT5x7
  dsp.fillRect(_left(), _top()-_timeheight, _clockwidth, _clockheight+1, config.theme.background);
#else
  dsp.fillRect(_left(), _top(), _clockwidth+1, _clockheight+1, config.theme.background);
#endif
}

void ClockWidget::draw(bool force){
  if(!_active || _locked) return;
  _printClock(_getTime() || force);
}

void ClockWidget::_draw(){
  if(!_active || _locked) return;
  _getTime();
  _printClock(true);
}

void ClockWidget::_reset(){
#ifdef PSFBUFFER
  if(_fb->ready()) {
    _fb->freeBuffer(_active && !_locked);
    _getTimeBounds();
    _begin();
  }
#endif
}

void ClockWidget::_clear(){
  _clearClock();
}
#else //#ifndef DSP_LCD

void ClockWidget::_printClock(bool force){
  strftime(_timebuffer, sizeof(_timebuffer), "%H:%M", &network.timeinfo);
  if(force){
    dsp.setCursor(dsp.width()-5, 0);
    dsp.print(_timebuffer);
  }
  dsp.setCursor(dsp.width()-5+2, 0);
  dsp.print((network.timeinfo.tm_sec % 2 == 0)?":":" ");
}

void ClockWidget::_clearClock(){}

void ClockWidget::draw(bool force){
  if(!_active || _locked) return;
  _printClock(true);
}
void ClockWidget::_draw(){
  if(!_active || _locked) return;
  _printClock(true);
}
void ClockWidget::_reset(){}
void ClockWidget::_clear(){}
#endif //#ifndef DSP_LCD

/**************************
      BITRATE WIDGET
 **************************/
void BitrateWidget::init(BitrateConfig bconf, uint16_t fgcolor, uint16_t bgcolor){
  Widget::init(bconf.widget, fgcolor, bgcolor);
  _dimension = bconf.dimension;
  _width = bconf.width ? bconf.width : bconf.dimension;
  _bitrate = 0;
  _format = BF_UNKNOWN;
  _charSize(bconf.widget.textsize, _charWidth, _textheight);
  memset(_buf, 0, 6);
}

void BitrateWidget::setAudioInfo(uint16_t bitrate, BitrateFormat format){
  _bitrate = bitrate;
  // Retain the three-digit limit only for legacy, narrower badges.
  if (_width < _charWidth * 4 + 2 && _bitrate > 999) _bitrate = 999;
  _format = format;
  if (!_muted && !_clipping) _draw();
}

void BitrateWidget::setMuted(bool muted){
  if (_muted == muted) return;
  _muted = muted;
  _draw();
}

void BitrateWidget::setClipping(bool clipping){
  if (_clipping == clipping) return;
  _clipping = clipping;
  if (!_muted) _draw();
}

//TODO move to parent
void BitrateWidget::_charSize(uint8_t textsize, uint8_t& width, uint16_t& height){
#ifndef DSP_LCD
  width = textsize * CHARWIDTH;
  height = textsize * CHARHEIGHT;
#else
  width = 1;
  height = 1;
#endif
}

void BitrateWidget::_draw(){
  if(!_active || _locked) return; // Hidden widgets must not erase the active page.
  _clear();
  if (_muted || _clipping) {
    dsp.fillRect(_config.left, _config.top, _width, _dimension, _fgcolor);
    dsp.setFont();
    dsp.setTextSize(_config.textsize);
    dsp.setTextColor(_bgcolor, _fgcolor);
    dsp.setCursor(_config.left + (_width - 4 * _charWidth) / 2,
                  _config.top + (_dimension - _textheight) / 2);
    dsp.print(_muted ? "MUTE" : "CLIP");
    return;
  }
  if (_format == BF_UNKNOWN || _bitrate==0) return;
  dsp.drawRect(_config.left, _config.top, _width, _dimension, _fgcolor);
  dsp.fillRect(_config.left, _config.top + _dimension/2, _width, _dimension/2, _fgcolor);
  dsp.setFont();
  dsp.setTextSize(_config.textsize);
  dsp.setTextColor(_fgcolor, _bgcolor);
  snprintf(_buf, sizeof(_buf), "%u", static_cast<unsigned>(_bitrate));
  dsp.setCursor(_config.left + (_width - _charWidth*strlen(_buf))/2,
                _config.top + _dimension/4 - _textheight/2+1);
  dsp.print(_buf);
  const char* format = "";
  switch(_format){
    case BF_MP3:  format = "MP3"; break;
    case BF_AAC:  format = "AAC"; break;
    case BF_AACP: format = "AAC+"; break;
    case BF_AACS: format = "AACs"; break;
    case BF_OPUS: format = "OPUS"; break;
    case BF_VORBIS: format = "VORB"; break;
    case BF_FLAC: format = _width >= _charWidth * 4 + 2 ? "FLAC" : "FLC"; break;
    case BF_OGG:  format = "OGG"; break;
    case BF_WAV:  format = "WAV"; break;
    default: break;
  }
  dsp.setTextColor(_bgcolor, _fgcolor);
  dsp.setCursor(_config.left + (_width - _charWidth*strlen(format))/2,
                _config.top + _dimension - _dimension/4 - _textheight/2);
  dsp.print(format);
}

void BitrateWidget::_clear() {
  dsp.fillRect(_config.left, _config.top, _width, _dimension, _bgcolor);
}


/**************************
      PLAYLIST WIDGET
 **************************/
void PlayListWidget::init(ScrollWidget* current){
  Widget::init({0, 0, 0, WA_LEFT}, 0, 0);
  _current = current;
  #ifndef DSP_LCD
  _plItemHeight = playlistConf.widget.textsize*(CHARHEIGHT-1)+playlistConf.widget.textsize*4;
  _plTtemsCount = round((float)dsp.height()/_plItemHeight);
  if(_plTtemsCount%2==0) _plTtemsCount++;
  _plCurrentPos = _plTtemsCount/2;
  _plYStart = (dsp.height() / 2 - _plItemHeight / 2) - _plItemHeight * (_plTtemsCount - 1) / 2 + playlistConf.widget.textsize*2;
  #else
  _plTtemsCount = PLMITEMS;
  _plCurrentPos = 1;
  #endif
}

uint8_t PlayListWidget::_fillPlMenu(int from, uint8_t count) {
  File playlist = config.SDPLFS()->open(REAL_PLAYL, "r");
  File index = config.SDPLFS()->open(REAL_INDEX, "r");
  const int first = from < 1 ? 1 : from;
  uint32_t pos = 0;
  const bool valid = playlist && index && first <= config.playlistLength() &&
    index.seek(uint32_t(first - 1) * sizeof(pos), SeekSet) &&
    index.readBytes(reinterpret_cast<char*>(&pos), sizeof(pos)) == sizeof(pos) &&
    pos < playlist.size() && playlist.seek(pos, SeekSet);
  index.close();
  // Paint every row, including the selected row, even if files are unavailable.
  for (uint8_t c = 0; c < count; ++c) {
    if (valid && from+c >= 1 && from+c <= config.playlistLength() && playlist.available()) {
      String stationName = playlist.readStringUntil('\n');
      stationName = stationName.substring(0, stationName.indexOf('\t'));
      if(config.store.numplaylist && stationName.length()>0) stationName = String(from+c)+" "+stationName;
      _printPLitem(c, stationName.c_str());
    } else _printPLitem(c, "");
  }
  playlist.close();
  return count;
}
#ifndef DSP_LCD
void PlayListWidget::drawPlaylist(uint16_t currentItem) {
  if(!_active || _locked) return;
  uint8_t lastPos = _fillPlMenu(currentItem - _plCurrentPos, _plTtemsCount);
  if(lastPos<_plTtemsCount){
    dsp.fillRect(0, lastPos*_plItemHeight+_plYStart, dsp.width(), dsp.height()/2, config.theme.background);
  }
}

void PlayListWidget::_printPLitem(uint8_t pos, const char* item){
  dsp.setTextSize(playlistConf.widget.textsize);
  if (pos == _plCurrentPos) {
    _current->setText(item);
  } else {
    uint8_t plColor = (abs(pos - _plCurrentPos)-1)>4?4:abs(pos - _plCurrentPos)-1;
    dsp.setTextColor(config.theme.playlist[plColor], config.theme.background);
    dsp.setCursor(TFT_FRAMEWDT, _plYStart + pos * _plItemHeight);
    dsp.fillRect(0, _plYStart + pos * _plItemHeight - 1, dsp.width(), _plItemHeight - 2, config.theme.background);
    dsp.print(utf8Rus(item, true));
  }
}
#else
void PlayListWidget::_printPLitem(uint8_t pos, const char* item){
  if (pos == _plCurrentPos) {
    _current->setText(item);
  } else {
    dsp.setCursor(1, pos);
    char tmp[dsp.width()] = {0};
    strlcpy(tmp, utf8Rus(item, true), dsp.width());
    dsp.print(tmp);
  }
}

void PlayListWidget::drawPlaylist(uint16_t currentItem) {
  if(!_active || _locked) return;
  dsp.clear();
  _fillPlMenu(currentItem - _plCurrentPos, _plTtemsCount);
  dsp.setCursor(0,1);
  dsp.write(uint8_t(126));
}
#endif


#endif // #if DSP_MODEL!=DSP_DUMMY
