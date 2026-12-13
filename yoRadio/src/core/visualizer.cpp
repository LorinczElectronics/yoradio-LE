#include "options.h"
#if DSP_MODEL==DSP_SSD1322
#include "visualizer.h"
#include "../displays/dspcore.h"
#include "../displays/widgets/widgets.h"
#include "config.h"
#include "netserver.h"
#include <Preferences.h>
#include <atomic>
namespace Visualizer {
namespace {
VuWidget processor;
std::atomic<bool> segments{true}, peakMarkers{true};
bool workerReady=false;
int previousMode=-1;
}
bool spectrum() { return VuWidget::spectrumEnabled(); }
bool segmented() { return segments.load(); }
bool peaks() { return peakMarkers.load(); }
void begin() {
  Preferences prefs;
  if (prefs.begin("le-visualizer", true)) {
    VuWidget::setSpectrumEnabled(prefs.getBool("spectrum", true));
    segments.store(prefs.getBool("fftmode", true));
    peakMarkers.store(prefs.getBool("peak", true));
    prefs.end();
  }
  VuWidget::setFftPeaksEnabled(peakMarkers.load());
  processor.init({0,35,1,WA_LEFT}, {12,28,2,2,8,5}, GRAY_9,GRAY_9,BLACK);
  service(); // A VU/off boot allocates no FFT buffers or worker.
}
void service() {
  // setOption publishes the desired mode only. Allocation and deletion belong
  // to the same loop that feeds PCM, so a web callback cannot free live data.
  const bool wantWorker=spectrum() && config.store.vumeter;
  if(wantWorker && !workerReady) {
    workerReady=processor.beginSpectrumWorker();
    if(!workerReady) {
      VuWidget::setSpectrumEnabled(false); // VU remains available after OOM.
      netserver.requestOnChange(GETSYSTEM,0);
    }
    reset();
  } else if(!wantWorker && workerReady) {
    processor.endSpectrumWorker();
    workerReady=false;
    reset();
  }
}
bool setOption(const char* key, bool value) {
  if (strcmp(key,"spectrum") && strcmp(key,"fftmode") && strcmp(key,"peak")) return false;
  Preferences prefs;
  if (!prefs.begin("le-visualizer", false)) return true;
  const bool saved=prefs.putBool(key,value)==sizeof(bool);
  prefs.end();
  if (!saved) return true;
  if (!strcmp(key,"spectrum")) VuWidget::setSpectrumEnabled(value);
  else if (!strcmp(key,"fftmode")) segments.store(value);
  else {
    VuWidget::setFftPeaksEnabled(value);
    peakMarkers.store(value);
  }
  return true;
}
void reset() {
  processor.resetAudioAnalysis();
  VuMeter::process(nullptr,0,0,0,false);
  previousMode=-1;
}
void process(int16_t* samples,size_t count,uint32_t rate,uint8_t channels) {
  const int mode=!config.store.vumeter?0:(spectrum()?2:1);
  if (mode!=previousMode) { reset(); previousMode=mode; }
  if (!mode) return;
  if (mode==1) { VuMeter::process(samples,count,rate,channels,true); return; }
  if (!samples || !rate || (channels!=1 && channels!=2)) return;
  processor.processAudioData(samples,count,rate,channels);
}
}
#endif
