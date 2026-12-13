#ifndef common_gfx_h
#define common_gfx_h
#include "../widgets/widgetsconfig.h" // displayXXXDDDDconf.h
#include "utf8Rus.h"
#include "frame_limiter.h"

typedef struct clipArea {
  uint16_t left; 
  uint16_t top; 
  uint16_t width;  
  uint16_t height;
} clipArea;

class psFrameBuffer;

class DspCore: public yoDisplay {
  public:
    DspCore();
    void initDisplay();
    void clearDsp(bool black=false);
    void printClock(){}
    #ifdef DSP_OLED
    #if DSP_MODEL==DSP_SSD1322
    static constexpr uint32_t OLED_FLUSH_MS = 20;
    #endif
    inline void loop(bool force=false){
      #if DSP_MODEL==DSP_NOKIA5110
        if(digitalRead(TFT_CS)==LOW) return;
        display();
      #elif DSP_MODEL==DSP_SSD1322
        if (_flushLimiter.due(millis(),force)) display(force);
      #else
        display();
        //delay(DSP_MODEL==DSP_ST7920?20:5);
        vTaskDelay(DSP_MODEL==DSP_ST7920?10:0);
      #endif
    }
    #if DSP_MODEL==DSP_SSD1322
    void drawLogo(uint16_t top);
    uint32_t clearGeneration() const { return _clearGeneration; }
    #else
    inline void drawLogo(uint16_t top) {
      #if DSP_MODEL!=DSP_SSD1306x32
        drawBitmap((width()  - LOGO_WIDTH ) / 2, top, logo, LOGO_WIDTH, LOGO_HEIGHT, 1);
      #else
        setTextSize(1); setCursor((width() - 6*CHARWIDTH) / 2, 0); setTextColor(TFT_FG, TFT_BG); print(utf8Rus("ёRadio", false));
      #endif
      display();
    }
    #endif // SSD1322 splash
    #else
      #ifndef DSP_LCD
      inline void loop(bool force=false){}
      inline void drawLogo(uint16_t top){ drawRGBBitmap((width() - LOGO_WIDTH) / 2, top, logo, LOGO_WIDTH, LOGO_HEIGHT); }
      #endif
    #endif
    #ifdef DSP_LCD
      uint16_t width();
      uint16_t height();
      void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);
      void drawRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color){}
      void setTextSize(uint8_t s){}
      void setTextSize(uint8_t sx, uint8_t sy){}
      void setTextColor(uint16_t c, uint16_t bg){}
      void setFont(){}
      void apScreen();
      void drawLogo(uint16_t top){}
      void loop(bool force=false){}
    #endif
    void flip();
    void invert();
    void sleep();
    void wake();
    void setScrollId(void * scrollid) { _scrollid = scrollid; }
    void * getScrollId() { return _scrollid; }
    uint16_t textWidth(const char *txt);
    #if !defined(DSP_LCD)
      inline void drawPixel(int16_t x, int16_t y, uint16_t color) {
        int16_t w=1, h=1;
        if (clipRect(x,y,w,h)) yoDisplay::drawPixel(x,y,color);
      }
      inline void writePixel(int16_t x, int16_t y, uint16_t color) {
        int16_t w=1, h=1;
        if (clipRect(x,y,w,h)) yoDisplay::writePixel(x,y,color);
      }
      inline void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
        if (clipRect(x,y,w,h)) yoDisplay::writeFillRect(x,y,w,h,color);
      }
      inline void drawFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
        int16_t h=1;
        if (clipRect(x,y,w,h)) yoDisplay::drawFastHLine(x,y,w,color);
      }
      inline void drawFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
        int16_t w=1;
        if (clipRect(x,y,w,h)) yoDisplay::drawFastVLine(x,y,h,color);
      }
      inline void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
        int16_t h=1;
        if (clipRect(x,y,w,h)) yoDisplay::writeFastHLine(x,y,w,color);
      }
      inline void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t color) {
        int16_t w=1;
        if (clipRect(x,y,w,h)) yoDisplay::writeFastVLine(x,y,h,color);
      }
    #else
      inline void writePixel(int16_t x, int16_t y, uint16_t color) { }
      inline void writeFillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) { }
    #endif
    inline void setClipping(clipArea ca){
      _cliparea = ca;
      _clipping = true;
    }
    inline void clearClipping(){
      _clipping = false;
      #ifdef DSP_LCD
      setClipping({0, 0, width(), height()});
      #endif
    }
  private:
    bool clipRect(int16_t& x, int16_t& y, int16_t& w, int16_t& h) const {
      if (w<=0 || h<=0) return false;
      if (!_clipping) return true;
      int32_t left=x, top=y, right=left+w, bottom=top+h;
      const int32_t clipRight=int32_t(_cliparea.left)+_cliparea.width;
      const int32_t clipBottom=int32_t(_cliparea.top)+_cliparea.height;
      if (left<_cliparea.left) left=_cliparea.left;
      if (top<_cliparea.top) top=_cliparea.top;
      if (right>clipRight) right=clipRight;
      if (bottom>clipBottom) bottom=clipBottom;
      if (right<=left || bottom<=top) return false;
      x=left; y=top; w=right-left; h=bottom-top;
      return true;
    }
    #if DSP_MODEL==DSP_SSD1322
    uint32_t _clearGeneration = 0;
    DisplayTiming::FrameLimiter _flushLimiter{OLED_FLUSH_MS};
    #endif
    bool _clipping=false;
    clipArea _cliparea{};
    void * _scrollid=nullptr;
    #ifdef PSFBUFFER
    psFrameBuffer* _fb=nullptr;
    #endif
};

extern DspCore dsp;
#endif
