/*************************************************************************************
    SSD1305 265x64 displays configuration file.
    Copy this file to yoRadio/src/displays/conf/displaySSD1322conf_custom.h
    and modify it
    More info on https://github.com/e2002/yoradio/wiki/Widgets#widgets-description
*************************************************************************************/

#ifndef displaySSD1322conf_h
#define displaySSD1322conf_h

#define DSP_WIDTH       256
#define TFT_FRAMEWDT    1
#define MAX_WIDTH       DSP_WIDTH-TFT_FRAMEWDT*2

#define HIDE_HEAPBAR
#define HIDE_VOL
#define HIDE_IP
#define HIDE_VOLBAR

//#define HIDE_TITLE2

#if BITRATE_FULL
  #define TITLE_FIX 44
#else
  #define TITLE_FIX 0
#endif

#define bootLogoTop     8

/* SROLLS  */                            /* {{ left, top, fontsize, align }, buffsize, uppercase, width, scrolldelay, scrolldelta, scrolltime } */
const ScrollConfig metaConf       PROGMEM = {{ TFT_FRAMEWDT, TFT_FRAMEWDT, 2, WA_LEFT }, 140, true, DSP_WIDTH-80, 5000, 1, 20 };//pasek z tytulem stacji
const ScrollConfig title1Conf     PROGMEM = {{ 1, 18, 1, WA_LEFT }, 140, true, DSP_WIDTH/2+50, 5000, 1, 20 };        //pierwszy pasek RDS
const ScrollConfig title2Conf     PROGMEM = {{ 1, 28, 1, WA_LEFT }, 140, true, DSP_WIDTH/2+50, 5000, 1, 20 };        //drugi pasek WYKONAWCA UTWORU
const ScrollConfig playlistConf   PROGMEM = {{ TFT_FRAMEWDT, 30, 1, WA_LEFT }, 140, true, MAX_WIDTH, 500, 1, 20 };
const ScrollConfig apTitleConf    PROGMEM = {{ TFT_FRAMEWDT+1, TFT_FRAMEWDT+1, 1, WA_CENTER }, 140, false, MAX_WIDTH-2, 0, 1, 20 };
const ScrollConfig apSettConf     PROGMEM = {{ TFT_FRAMEWDT, 64-7, 1, WA_LEFT }, 140, false, MAX_WIDTH, 0, 1, 20 };

/* BACKGROUNGC9106DS  */                       /* {{ left, top, fontsize, align }, width, height, outlined } */
const FillConfig   metaBGConf     PROGMEM = {{ 0, 0, 0, WA_LEFT }, DSP_WIDTH-120, 11, false };                   //tlo po tytulu stacji
const FillConfig metaBGConfInv PROGMEM = {{ 0, 0, 0, WA_LEFT }, DSP_WIDTH-120, 11, false };
const FillConfig   volbarConf     PROGMEM = {{ 0, 0, 0, WA_LEFT }, DSP_WIDTH, 0, false };                        //konfiguracja paska VOL
const FillConfig  playlBGConf     PROGMEM = {{ 0, 66, 0, WA_LEFT }, DSP_WIDTH, 12, false };
//const FillConfig  heapbarConf     PROGMEM = {{ 0, 63, 0, WA_LEFT }, DSP_WIDTH, 1, false };

/* WIDGETS  */                           /* { left, top, fontsize, align } */
const WidgetConfig bootstrConf    PROGMEM = { 0, 64-8, 1, WA_CENTER };
//const WidgetConfig bitrateConf    PROGMEM = { 0, 3, 1, WA_RIGHT };    //wskaznik kodeke dzwieku { 30, 3, 1, WA_RIGHT};
const WidgetConfig voltxtConf     PROGMEM = { 0 ,56, 1, WA_CENTER };     //wskaznik volume
const WidgetConfig  iptxtConf     PROGMEM = { TFT_FRAMEWDT, 56, 1, WA_LEFT };
const WidgetConfig   rssiConf     PROGMEM = { 0, 28, 1, WA_RIGHT }; //56 polozenie znaczka zasiegu WiFi
const WidgetConfig numConf        PROGMEM = { 0, 40, 1, WA_CENTER };
const WidgetConfig apNameConf     PROGMEM = { 0, 18, 1, WA_CENTER };
const WidgetConfig apName2Conf    PROGMEM = { 0, 26, 1, WA_CENTER };
const WidgetConfig apPassConf     PROGMEM = { 0, 37, 1, WA_CENTER };
const WidgetConfig apPass2Conf    PROGMEM = { 0, 45, 1, WA_CENTER };
const WidgetConfig clockConf      PROGMEM = { 0, 25, 1, WA_RIGHT };  /*62 x0 y63  35 is a fixed font size. do not change 14 wys czcionki*/
const WidgetConfig vuConf         PROGMEM = { 0, 35, 1, WA_LEFT };  //polozenie wskaznika VU 

const WidgetConfig bootWdtConf    PROGMEM = { 0, 64-8*2-5, 1, WA_CENTER };
const ProgressConfig bootPrgConf  PROGMEM = { 90, 10, 4 };
//                                             {left,top,fontsize,align},wielkość widgetu
const BitrateConfig fullbitrateConf PROGMEM = {{DSP_WIDTH-28, 40, 1, WA_RIGHT}, 22, 28 };

const VUBandsConfig bandsConf     PROGMEM = { 12, 28, 2, 2, 8, 5 };
//{ fftwidth, fftheight, bandsHspace, bandsVspace, numofbands, fadespeed } */

/* STRINGS  */
const char         numtxtFmt[]    PROGMEM = "%d";
const char           rssiFmt[]    PROGMEM = "%d";
const char          iptxtFmt[]    PROGMEM = "%s";//\010 znaczek ip
const char         voltxtFmt[]    PROGMEM = "\023\025%d";
const char        bitrateFmt[]    PROGMEM = "%dkBs";

/* MOVES  */                             /* { left, top, width } */
const MoveConfig    clockMove     PROGMEM = { 0, 0, -1 };

#endif
