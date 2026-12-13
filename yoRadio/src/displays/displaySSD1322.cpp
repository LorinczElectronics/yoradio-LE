#include "../core/options.h"
#if DSP_MODEL==DSP_SSD1322
#include "dspcore.h"
#include "../core/config.h"
#include "../core/neopixels.h"
#include "fonts/FreeSans9pt7b.h"
#include "fonts/lorincz_logo.h"

#ifndef SSD1322_GRAYSCALE
  #define SSD1322_GRAYSCALE   false
#endif

#if DSP_HSPI
  DspCore::DspCore(): Jamis_SSD1322(256, 64, &SPI2, TFT_DC, TFT_RST, TFT_CS) {}
#else
  DspCore::DspCore(): Jamis_SSD1322(256, 64, &SPI, TFT_DC, TFT_RST, TFT_CS) {}
#endif

void DspCore::initDisplay() {
#if !SSD1322_GRAYSCALE
  #include "tools/oledcolorfix.h"
#else
  config.theme.background = TFT_BG;
#if DSP_INVERT_TITLE
  config.theme.meta = TFT_FG;
  config.theme.metabg = TFT_BG;
  config.theme.metafill = TFT_BG;
  config.theme.clock = TFT_FG;  //white czcionka
  config.theme.clockbg = TFT_BG;
#else
  config.theme.meta = TFT_BG;
  config.theme.metabg = GRAY_9;
  config.theme.metafill = GRAY_9;
  config.theme.clock = TFT_BG;  //white czcionka
  config.theme.clockbg = TFT_FG;
#endif
  config.theme.title1 = GRAY_9;
  config.theme.title2 = GRAY_3;
  config.theme.rssi = GRAY_5;
  config.theme.ip = GRAY_3;
  config.theme.vol = GRAY_9;
  config.theme.bitrate = GRAY_7;
  config.theme.digit = GRAY_9;
  config.theme.buffer = TFT_FG;
  config.theme.volbarout = GRAY_9;
  config.theme.volbarin = GRAY_9;
  config.theme.plcurrent = TFT_BG;      //-------literki
  config.theme.plcurrentbg = TFT_FG;    //-------tło literek
  config.theme.plcurrentfill = TFT_FG;  //-------tłopod napisem

  for (byte i = 0; i < 5; i++) config.theme.playlist[i] = GRAY_9;//-------pozostale napisy playlisty
#endif  //!SSD1322_GRAYSCALE

  if(begin()) setMasterCurrent(config.oledMasterCurrent());
  cp437(true);
  flip();
  invert();
  setTextWrap(false);
}

void DspCore::drawLogo(uint16_t /*top*/) {
  const auto splashWait=[](uint32_t duration) {
    const uint32_t started=millis();
    while(uint32_t(millis()-started)<duration) {
      NeoPixels::startupTick();
      const uint32_t remaining=duration-uint32_t(millis()-started);
      if(remaining<=duration) delay(remaining<10?remaining:10);
    }
  };
  static const char brand[] = "LorinczElectronics";
  constexpr int16_t gap = 14;
  clearClipping();
  clearDsp(true);
  setFont(&FreeSans9pt7b);
  setTextSize(1);
  setTextWrap(false);
  setTextColor(TFT_FG, TFT_BG);

  int16_t textLeft, textTop;
  uint16_t textWidth, textHeight;
  getTextBounds(brand, 0, 0, &textLeft, &textTop, &textWidth, &textHeight);
  const int16_t logoX = (width() - LorinczSplash::WIDTH - gap - textWidth) / 2;
  const int16_t logoY = (height() - LorinczSplash::HEIGHT) / 2;
  for (uint8_t y = 0; y < LorinczSplash::HEIGHT; ++y) {
    for (uint8_t x = 0; x < LorinczSplash::WIDTH; ++x) {
      const uint8_t packed = pgm_read_byte(LorinczSplash::PIXELS + y * LorinczSplash::STRIDE + x / 2);
      const uint8_t shade = (x & 1) ? packed & 0x0f : packed >> 4;
      if (shade) drawPixel(logoX + x, logoY + y, shade);
    }
  }
  setCursor(logoX + LorinczSplash::WIDTH + gap - textLeft,
            (height() - textHeight) / 2 - textTop);
  display();
  splashWait(150);
  // Startup-only animation: no extra task, heap allocation or playback work.
  for (const char* cursor = brand; *cursor; ++cursor) {
    NeoPixels::startupTick();
    write(static_cast<uint8_t>(*cursor));
    display();
    splashWait(65);
  }
  splashWait(350);
  setFont();
  setTextSize(1); // Restore the boot status/progress widgets' normal font.
}


void DspCore::clearDsp(bool black){ clearDisplay(); ++_clearGeneration; }
void DspCore::flip(){ setRotation(config.store.flipscreen?2:0); }
void DspCore::invert(){ invertDisplay(config.store.invertdisplay); }
void DspCore::sleep(void){ oled_command(SSD1322_DISPLAYOFF); }
void DspCore::wake(void){ oled_command(SSD1322_DISPLAYON); }

#endif
