#pragma once
#include <stdint.h>
#include <stdio.h>

namespace StudioVolume {
constexpr unsigned SEGMENTS=32;
constexpr unsigned level(unsigned raw) {return raw>254?254:raw;}
constexpr unsigned percent(unsigned raw) {return (level(raw)*100+127)/254;}
constexpr unsigned rawFromPercent(unsigned value) {return ((value>100?100:value)*254+50)/100;}
constexpr unsigned filledSegments(unsigned raw) {return (level(raw)*SEGMENTS+127)/254;}

// Reuse the display's existing framebuffer and digit font; no draw-time heap.
template<class Canvas,class Font>
void draw(Canvas& c,unsigned raw,const char* ip,const Font* digits) {
    constexpr uint16_t black=0,white=15,dim=3,label=9;
    const int width=c.width();
    c.clearClipping();
    c.fillRect(0,0,width,c.height(),black);
    c.setFont();c.setTextSize(1);c.setTextWrap(false);
    c.setTextColor(label,black);
    c.setCursor(39,13);c.print(raw?"OUTPUT LEVEL":"MUTED");

    // Hollow speaker silhouette and rounded pixel-grid wave contours,
    // matching the agreed Studio Meter concept. All strokes are white.
    c.drawLine(8,14,12,14,white);c.drawLine(12,14,20,8,white);
    c.drawLine(20,8,20,28,white);c.drawLine(20,28,12,22,white);
    c.drawLine(12,22,8,22,white);c.drawLine(8,22,8,14,white);
    if(level(raw)) {
        c.drawLine(23,13,25,15,white);c.drawLine(25,15,26,18,white);
        c.drawLine(26,18,25,21,white);c.drawLine(25,21,23,23,white);
        c.drawLine(26,9,29,12,white);c.drawLine(29,12,30,15,white);
        c.drawLine(30,15,31,18,white);c.drawLine(31,18,30,21,white);
        c.drawLine(30,21,29,24,white);c.drawLine(29,24,26,27,white);
    } else {
        c.drawLine(24,14,30,22,label);c.drawLine(30,14,24,22,label);
    }

    char value[4];snprintf(value,sizeof(value),"%u",percent(raw));
    int16_t left,top;uint16_t tw,th;
    c.setFont(digits);c.setTextSize(1);
    c.getTextBounds("%",0,0,&left,&top,&tw,&th);
    const int percentLeft=width-10-tw;
    c.setTextColor(white,black);c.setCursor(percentLeft-left,27);c.print("%");
    c.setTextSize(2);c.getTextBounds(value,0,0,&left,&top,&tw,&th);
    c.setCursor(percentLeft-4-tw-left,29);c.print(value);
    c.setFont();c.setTextSize(1);

    c.drawFastHLine(8,33,width-16,dim);
    constexpr int segmentWidth=6,spacing=1,barTop=38,barHeight=11;
    const int barWidth=SEGMENTS*(segmentWidth+spacing)-spacing;
    const int barLeft=(width-barWidth)/2;
    const unsigned filled=filledSegments(raw);
    for(unsigned i=0;i<SEGMENTS;++i){
        const int x=barLeft+i*(segmentWidth+spacing);
        if(i<filled)c.fillRect(x,barTop,segmentWidth,barHeight,white);
        else c.drawRect(x,barTop,segmentWidth,barHeight,dim);
    }
    c.setTextColor(label,black);
    c.setCursor(barLeft,55);c.print("0");
    c.setCursor(barLeft+barWidth-18,55);c.print("100");
    char footer[24];snprintf(footer,sizeof(footer),"IP %s",ip?ip:"0.0.0.0");
    c.getTextBounds(footer,0,0,&left,&top,&tw,&th);
    c.setCursor((width-tw)/2-left,55);c.print(footer);
    c.setTextColor(white,black);
}
}
