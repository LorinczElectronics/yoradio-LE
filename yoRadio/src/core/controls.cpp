#include <atomic>
#include "Arduino.h"
#include "options.h"
#include "../displays/widgets/studio_volume.h"
#include "controls.h"
#include "config.h"
#include "player.h"
#include "display.h"
#include "network.h"
#include "netserver.h"
#include "neopixels.h"
#include "../pluginsManager/pluginsManager.h"

long encOldPosition  = 0;
long enc2OldPosition  = 0;
int lpId = -1;

#if DSP_MODEL==DSP_DUMMY
#define DUMMYDISPLAY
#endif

#define ISPUSHBUTTONS BTN_LEFT!=255 || BTN_CENTER!=255 || BTN_RIGHT!=255 || ENC_BTNB!=255 || BTN_UP!=255 || BTN_DOWN!=255 || ENC2_BTNB!=255 || BTN_MODE!=255
#if ISPUSHBUTTONS
#include "../OneButton/OneButton.h"
OneButton button[] {{BTN_LEFT, true, BTN_INTERNALPULLUP}, {BTN_CENTER, true, BTN_INTERNALPULLUP}, {BTN_RIGHT, true, BTN_INTERNALPULLUP}, {ENC_BTNB, true, ENC_INTERNALPULLUP}, {BTN_UP, true, BTN_INTERNALPULLUP}, {BTN_DOWN, true, BTN_INTERNALPULLUP}, {ENC2_BTNB, true, ENC2_INTERNALPULLUP}, {BTN_MODE, true, BTN_INTERNALPULLUP}};
constexpr uint8_t nrOfButtons = sizeof(button) / sizeof(button[0]);
namespace {
enum class ButtonEventType : uint8_t { Click, DoubleClick, HoldStart, HoldStop };
struct ButtonEvent { ButtonEventType type; uint8_t id; };
QueueHandle_t buttonEvents = nullptr;
bool samplerAttempted = false, samplerRunning = false;
TaskHandle_t buttonSamplerHandle=nullptr;
std::atomic<bool> acceptButtonEvents{false};
std::atomic<unsigned> droppedButtonEvents{0};

void dispatchButtonEvent(const ButtonEvent& event) {
#if DSP_MODEL==DSP_SSD1322
  static uint8_t standbyWakeHolds=0;
  const uint8_t buttonMask = uint8_t(1U << event.id);
  if (event.type == ButtonEventType::HoldStop && (standbyWakeHolds & buttonMask)) {
    standbyWakeHolds &= ~buttonMask;
    return;
  }
  if (display.wakeStandbyClock()) {
    if (event.type == ButtonEventType::HoldStart) standbyWakeHolds |= buttonMask;
    return;
  }
#endif
  switch (event.type) {
    case ButtonEventType::Click: onBtnClick(event.id); break;
    case ButtonEventType::DoubleClick: onBtnDoubleClick(event.id); break;
    case ButtonEventType::HoldStart: onBtnLongPressStart(event.id); break;
    case ButtonEventType::HoldStop: onBtnLongPressStop(event.id); break;
  }
}
void postButtonEvent(ButtonEventType type, uint8_t id) {
  if (!acceptButtonEvents.load()) return;
  const ButtonEvent event = {type, id};
  if (!buttonEvents) { dispatchButtonEvent(event); return; } // Main-loop fallback only.
  if (xQueueSend(buttonEvents, &event, 0) != pdTRUE) droppedButtonEvents.fetch_add(1);
}
void sampleButtons() {
  const uint8_t pins[]={BTN_LEFT,BTN_CENTER,BTN_RIGHT,ENC_BTNB,BTN_UP,BTN_DOWN,ENC2_BTNB,BTN_MODE};
  for (uint8_t i=0;i<nrOfButtons;++i) if (pins[i]!=255) button[i].tick();
}
void buttonSamplerTask(void*) {
  TickType_t lastWake = xTaskGetTickCount();
  const TickType_t interval = pdMS_TO_TICKS(5) ? pdMS_TO_TICKS(5) : 1;
  for (;;) {
    if (!acceptButtonEvents.load()) {
      ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
      for (auto& input:button) input.reset();
      lastWake=xTaskGetTickCount();
      continue;
    }
    sampleButtons();
    vTaskDelayUntil(&lastWake, interval);
  }
}
void startButtonSampler() {
  if (samplerAttempted) return;
  samplerAttempted = true;
  if (!buttonEvents) return;
  samplerRunning = xTaskCreatePinnedToCore(buttonSamplerTask, "buttons", 2048, nullptr,
                                           1, &buttonSamplerHandle, 0) == pdPASS;
  if (!samplerRunning) (void)0;
}
}
#endif

#if ENC_HALFQUARD==false
#define ENCODER_STEPS 4
#elif ENC_HALFQUARD==true
#define ENCODER_STEPS 2
#elif ENC_HALFQUARD==255
#define ENCODER_STEPS 1
#endif
#if ENC2_HALFQUARD==false
#define ENCODER2_STEPS 4
#elif ENC2_HALFQUARD==true
#define ENCODER2_STEPS 2
#elif ENC2_HALFQUARD==255
#define ENCODER2_STEPS 1
#endif

#if (ENC_BTNL!=255 && ENC_BTNR!=255) || (ENC2_BTNL!=255 && ENC2_BTNR!=255)
  #include "../yoEncoder/yoEncoder.h"
  #if (ENC_BTNL!=255 && ENC_BTNR!=255)
    yoEncoder encoder = yoEncoder(ENC_BTNL, ENC_BTNR, ENCODER_STEPS, ENC_INTERNALPULLUP);
  #endif
  #if (ENC2_BTNL!=255 && ENC2_BTNR!=255)
    yoEncoder encoder2 = yoEncoder(ENC2_BTNL, ENC2_BTNR, ENCODER2_STEPS, ENC2_INTERNALPULLUP);
  #endif
#endif

#if (TS_MODEL!=TS_MODEL_UNDEFINED) && (DSP_MODEL!=DSP_DUMMY)
  #include "touchscreen.h"
  TouchScreen touchscreen;
#endif

#if IR_PIN!=255
#include <assert.h>

#include "../IRremoteESP8266/IRrecv.h"
#include "../IRremoteESP8266/IRremoteESP8266.h"
#include "../IRremoteESP8266/IRac.h"
#include "../IRremoteESP8266/IRtext.h"
#include "../IRremoteESP8266/IRutils.h"
uint8_t irVolRepeat = 0;
//const uint16_t kCaptureBufferSize = 1024;
const uint16_t kMinUnknownSize = 12;
#define LEGACY_TIMING_INFO false

IRrecv irrecv(IR_PIN, IR_BUFSIZE, IR_TIMEOUT, true);
decode_results irResults;
#endif

#if ENC_BTNL!=255
void IRAM_ATTR readEncoderISR()
{
  if((SDC_CS==255 && display.mode()==LOST) || display.mode()==UPDATING) return;
  encoder.readEncoder_ISR();
}
#endif
#if ENC2_BTNL!=255
void IRAM_ATTR readEncoder2ISR()
{
  if((SDC_CS==255 && display.mode()==LOST) || display.mode()==UPDATING) return;
  encoder2.readEncoder_ISR();
}
#endif

void initControls() {
  
#if ENC_BTNL!=255
  encoder.disableAcceleration();
  encoder.begin();
  encoder.setup(readEncoderISR);
#if ENC_BTNL!=255 && ENC2_BTNL!=255 && !defined(DUMMYDISPLAY)
  encoder.setBoundaries(-1000000, 1000000, false);
#else
  encoder.setBoundaries(0, 254, true);
#endif
#endif
#if ENC2_BTNL!=255
  encoder2.disableAcceleration();
  encoder2.begin();
  encoder2.setup(readEncoder2ISR);
#if ENC_BTNL!=255 && ENC2_BTNL!=255 && !defined(DUMMYDISPLAY)
  encoder2.setBoundaries(-1000000, 1000000, false);
#else
  encoder2.setBoundaries(0, 254, true);
#endif
#endif

#if ISPUSHBUTTONS
  buttonEvents=xQueueCreate(32,sizeof(ButtonEvent));
  if (!buttonEvents) (void)0;
  for (int i = 0; i < nrOfButtons; i++)
  {
    if ((i == 0 && BTN_LEFT == 255) || (i == 1 && BTN_CENTER == 255) || (i == 2 && BTN_RIGHT == 255) || (i == 3 && ENC_BTNB == 255) || (i == 4 && BTN_UP == 255) || (i == 5 && BTN_DOWN == 255) || (i == 6 && ENC2_BTNB == 255) || (i == 7 && BTN_MODE == 255)) continue;
    button[i].attachClick([](void* p) {
      postButtonEvent(ButtonEventType::Click, static_cast<uint8_t>(reinterpret_cast<uintptr_t>(p)));
    }, (void*)i);
    button[i].attachDoubleClick([](void* p) {
      postButtonEvent(ButtonEventType::DoubleClick, static_cast<uint8_t>(reinterpret_cast<uintptr_t>(p)));
    }, (void*)i);
    button[i].attachLongPressStart([](void* p) {
      postButtonEvent(ButtonEventType::HoldStart, static_cast<uint8_t>(reinterpret_cast<uintptr_t>(p)));
    }, (void*)i);
    button[i].attachLongPressStop([](void* p) {
      postButtonEvent(ButtonEventType::HoldStop, static_cast<uint8_t>(reinterpret_cast<uintptr_t>(p)));
    }, (void*)i);
    button[i].setClickTicks(BTN_CLICK_TICKS);
    button[i].setPressTicks(BTN_PRESS_TICKS);
  }
#endif
#if (TS_MODEL!=TS_MODEL_UNDEFINED) && (DSP_MODEL!=DSP_DUMMY)
  touchscreen.init(display.width(), display.height());
#endif
#if IR_PIN!=255
  pinMode(IR_PIN, INPUT);
  assert(irutils::lowLevelSanityCheck() == 0);
#if DECODE_HASH
  irrecv.setUnknownThreshold(kMinUnknownSize);
#endif  // DECODE_HASH
  irrecv.setTolerance(config.store.irtlp);
  irrecv.enableIRIn();
#endif // IR_PIN!=255
}

void loopControls() {
  const bool enabled=display.mode()!=UPDATING && display.mode()!=SDCHANGE &&
    !(SDC_CS==255 && display.mode()==LOST);
#if ISPUSHBUTTONS
  const bool wasEnabled=acceptButtonEvents.exchange(enabled);
  if (enabled && !wasEnabled && buttonSamplerHandle) xTaskNotifyGive(buttonSamplerHandle);
  if (!enabled) {
    if (buttonEvents) xQueueReset(buttonEvents);
    lpId=-1;
    return;
  }
  startButtonSampler();
#else
  if (!enabled) return;
#endif
  if(ctrls_on_loop) ctrls_on_loop();
#if ENC_BTNL!=255
  encoder1Loop();
#endif
#if ENC2_BTNL!=255
  encoder2Loop();
#endif
#if ISPUSHBUTTONS
  if (!samplerRunning) sampleButtons();
  ButtonEvent event;
  if (buttonEvents && xQueueReceive(buttonEvents,&event,0)==pdTRUE) dispatchButtonEvent(event);
  if (droppedButtonEvents.exchange(0)) {
    if (buttonEvents) xQueueReset(buttonEvents);
    lpId=-1;
  }
  if (lpId>=0 && !(DSP_MODEL==DSP_DUMMY && (lpId==4 || lpId==5)))
    onBtnDuringLongPress(lpId);
#endif
#if IR_PIN!=255
  irLoop();
#endif
#if (TS_MODEL!=TS_MODEL_UNDEFINED) && (DSP_MODEL!=DSP_DUMMY)
  if (network.status == CONNECTED || network.status==SDREADY) touchscreen.loop();
#endif
}
#if ENC_BTNL!=255 || ENC2_BTNL!=255
void encodersLoop(yoEncoder *enc, bool first){
  if (network.status != CONNECTED && network.status!=SDREADY) return;
  if(display.mode()==LOST) return;
#if ENC_BTNL!=255 && ENC2_BTNL!=255 && !defined(DUMMYDISPLAY)
  // Dedicated encoder roles. Wait for page transitions without blocking loop().
  static bool waitingForStations=false;
  static long pendingStationDelta=0;
  static uint32_t stationRequestedAt=0;
  auto stepStation=[](long delta) {
    const uint16_t count=config.playlistLength();
    if (!count || !delta) return;
    int station=display.currentPlItem+(delta>0?1:-1);
    if (station<1) station=count;
    if (station>count) station=1;
    display.currentPlItem=station;
    display.tryPutRequest(DRAWPLAYLIST,station);
  };
#if DSP_MODEL==DSP_SSD1322
  if (display.mode()==EQMENU || display.mode()==DISPLAYLIGHTS) {
    waitingForStations=false;
    pendingStationDelta=0;
    const long delta=enc->takeRelativeChange();
    if (delta && display.tryPutRequest(first ? MENUADJUST : MENUSELECT, constrain(delta, -32L, 32L))) {
      NeoPixels::rotateRing(!first,delta>0);
    }
    return;
  }
#endif
  if (first) {
    const long delta=enc->takeRelativeChange();
    if (!delta) return;
#if DSP_MODEL==DSP_SSD1322
    if (display.wakeStandbyClock()) return;
#endif
    waitingForStations=false;
    pendingStationDelta=0;
    display.numOfNextStation=0;
    if (display.mode()==VOL || display.tryPutRequest(NEWMODE,VOL))
      NeoPixels::rotateRing(false,delta>0);
    const long percent = static_cast<long>(StudioVolume::percent(player.requestedVolume()));
    const long next = constrain(percent + delta, 0L, 100L);
    player.setVol(static_cast<uint8_t>(StudioVolume::rawFromPercent(next)));
    return;
  }
  if (waitingForStations) {
    if (display.mode()==STATIONS) {
      waitingForStations=false;
      stepStation(pendingStationDelta);
      pendingStationDelta=0;
    } else if (uint32_t(millis()-stationRequestedAt)>=1000) {
      waitingForStations=false;
      pendingStationDelta=0;
    } else return;
  }
  const long delta=enc->takeRelativeChange();
  if (!delta) return;
#if DSP_MODEL==DSP_SSD1322
  if (display.wakeStandbyClock()) return;
#endif
  if (display.mode()!=STATIONS) {
    if (!display.tryPutRequest(NEWMODE,STATIONS)) return;
    waitingForStations=true;
    pendingStationDelta=delta;
    stationRequestedAt=millis();
  } else stepStation(delta);
  NeoPixels::rotateRing(true,delta>0);
  return;
#else
#if !defined(DUMMYDISPLAY) || defined(USE_NEXTION)
  static long pendingDelta = 0;
  static uint32_t requestedAt = 0;
  if (!first && pendingDelta) {
    if (display.mode() == STATIONS) {
      controlsEvent(pendingDelta > 0, pendingDelta);
      pendingDelta = 0;
    } else if (uint32_t(millis()-requestedAt) >= 1000) {
      pendingDelta = 0;
    } else return;
  }
#endif
  const long encoderDelta = enc->encoderChanged();
  if (encoderDelta!=0)
  {
#if DSP_MODEL==DSP_SSD1322
    if (display.wakeStandbyClock()) return;
#endif
    NeoPixels::rotateRing(!first,encoderDelta>0);
    uint8_t encBtnState = digitalRead(first?ENC_BTNB:ENC2_BTNB);
#   if defined(DUMMYDISPLAY) && !defined(USE_NEXTION)
    first = first?(first && encBtnState):(!encBtnState);
    if(first){
      int64_t nv = static_cast<int64_t>(config.store.volume)+encoderDelta;
      if(nv<0) nv=0;
      if(nv>254) nv=254;
      player.setVol((uint8_t)nv);  
    }else{
      if(encoderDelta > 0) player.next(); else player.prev();
    }
#   else
    if(first){
      controlsEvent(encoderDelta > 0, encoderDelta);
    }else{
      if (encBtnState == HIGH && display.mode() == PLAYER) {
        if(config.store.skipPlaylistUpDown){
          if(encoderDelta > 0) player.next(); else player.prev();
          return;
        }
        if (display.tryPutRequest(NEWMODE, STATIONS)) {
          pendingDelta = encoderDelta;
          requestedAt = millis();
        }
        return;
      }
      controlsEvent(encoderDelta > 0, encoderDelta);
    }
#   endif
  }
#endif // dedicated dual encoder routing
}
#endif

#if ENC_BTNL!=255
void encoder1Loop() {
  encodersLoop(&encoder, true);
}
#endif

#if ENC2_BTNL!=255
void encoder2Loop() {
  encodersLoop(&encoder2, false);
}
#endif

#if IR_PIN!=255
void irNumber(uint8_t num) {
  uint16_t s;
  if (display.numOfNextStation == 0 && num == 0) return;
  display.putRequest(NEWMODE, NUMBERS);
  if (display.numOfNextStation > UINT16_MAX / 10) return;
  s = display.numOfNextStation * 10 + num;
  if (s > config.playlistLength()) return;
  display.numOfNextStation = s;
  display.putRequest(NEXTSTATION, s);
}

void irLoop() {
  if (irrecv.decode(&irResults)) {
    irrecv.resume();
    if(irResults.value<256) return;
    if (netserver.irRecordEnable) {
      if (irResults.repeat || irResults.value == kRepeat) return;
      if (config.irindex < 0 || config.irindex >= IR_BUTTON_COUNT || config.irchck >= IR_CODE_SLOTS) return;
      config.ircodes.irVals[config.irindex][config.irchck]=irResults.value;
      netserver.irToWs(typeToString(irResults.decode_type, irResults.repeat).c_str(), irResults.value);
      return;
    }
    if (!irResults.repeat/* && irResults.command!=0*/) {
      irVolRepeat = 0;
    }
    switch (irVolRepeat) {
      case 1: {
          controlsEvent(display.mode() == STATIONS ? false : true);
          break;
        }
      case 2: {
          controlsEvent(display.mode() == STATIONS ? true : false);
          break;
        }
    }
    for(int target=0; target<17; target++){
      for(int j=0; j<3; j++){
        if(config.ircodes.irVals[target][j]==irResults.value){
          if (network.status != CONNECTED && network.status!=SDREADY && target!=IR_AST) return;
          if(target!=IR_AST && display.mode()==LOST) return;
          if (display.mode() == SCREENSAVER || display.mode() == SCREENBLANK) {
            display.putRequest(NEWMODE, PLAYER);
            return;
          }
          switch (target){
            case IR_PLAY: {
                if (display.mode() == NUMBERS) {
                  display.putRequest(NEWMODE, PLAYER);
                  player.sendCommand({PR_PLAY, display.numOfNextStation});
                  display.numOfNextStation = 0;
                  break;
                }
                onBtnClick(1);
                break;
              }
            case IR_PREV: {
                player.prev();
                break;
              }
            case IR_NEXT: {
                player.next();
                break;
              }
            case IR_UP: {
                controlsEvent(display.mode() == STATIONS ? false : true);
                irVolRepeat = 1;
                break;
              }
            case IR_DOWN: {
                controlsEvent(display.mode() == STATIONS ? true : false);
                irVolRepeat = 2;
                break;
              }
            case IR_HASH: {
                if (display.mode() == NUMBERS) {
                  display.putRequest(NEWMODE, PLAYER);
                  display.numOfNextStation = 0;
                  break;
                }
                display.putRequest(NEWMODE, display.mode() == PLAYER ? STATIONS : PLAYER);
                break;
              }
            case IR_0: {
                irNumber(0);
                break;
              }
            case IR_1: {
                irNumber(1);
                break;
              }
            case IR_2: {
                irNumber(2);
                break;
              }
            case IR_3: {
                irNumber(3);
                break;
              }
            case IR_4: {
                irNumber(4);
                break;
              }
            case IR_5: {
                irNumber(5);
                break;
              }
            case IR_6: {
                irNumber(6);
                break;
              }
            case IR_7: {
                irNumber(7);
                break;
              }
            case IR_8: {
                irNumber(8);
                break;
              }
            case IR_9: {
                irNumber(9);
                break;
              }
            case IR_AST: {
                //ESP.restart();
                onBtnClick(EVT_BTNMODE);
                break;
              }
          } /* switch (target) */
          target=17;
          break;
        } /* if(config.ircodes.irVals[target][j]==irResults.value) */
      }   /* for(int j=0; j<3; j++) */
    }     /* for(int target=0; target<16; target++) */
  }       /* if (irrecv.decode(&irResults)) */
}
#endif // if IR_PIN!=255

void onBtnLongPressStart(int id) {
#if ENC_BTNL!=255 && ENC2_BTNL!=255 && !defined(DUMMYDISPLAY)
  if (id==EVT_ENCBTNB) {
#if DSP_MODEL==DSP_SSD1322
    if (display.mode()==PLAYER || display.mode()==VOL) display.tryPutRequest(NEWMODE,EQMENU);
#else
    display.tryPutRequest(NEWMODE,display.mode()==VOL?PLAYER:VOL);
#endif
    return;
  }
  if (id==EVT_ENC2BTNB) {
#if DSP_MODEL==DSP_SSD1322
    if (display.mode()==PLAYER) display.tryPutRequest(NEWMODE,DISPLAYLIGHTS);
    else if (display.mode()==STATIONS) display.tryPutRequest(NEWMODE,PLAYER);
#else
    display.tryPutRequest(NEWMODE,display.mode()==STATIONS?PLAYER:STATIONS);
#endif
    return;
  }
#endif
  switch ((controlEvt_e)id) {
    case EVT_BTNLEFT:
    case EVT_BTNRIGHT:
    case EVT_BTNUP:
    case EVT_BTNDOWN: {
        lpId = id;
        break;
      }
    case EVT_BTNCENTER:
    case EVT_ENCBTNB: {
#       if defined(DUMMYDISPLAY) && !defined(USE_NEXTION)
        break;
#       endif
        display.putRequest(NEWMODE, display.mode() == PLAYER ? STATIONS : PLAYER);
        break;
      }
    case EVT_ENC2BTNB: {
#       if defined(DUMMYDISPLAY) && !defined(USE_NEXTION)
        break;
#       endif
        display.putRequest(NEWMODE, display.mode() == PLAYER ? VOL : PLAYER);
        break;
      }
    case EVT_BTNMODE: {
        //config.doSleepW();
        display.putRequest(NEWMODE, SLEEPING);
        break;
      }
    default: break;
  }
}

void onBtnLongPressStop(int id) {
  switch ((controlEvt_e)id) {
    case EVT_BTNLEFT:
    case EVT_BTNRIGHT:
    case EVT_BTNUP:
    case EVT_BTNDOWN: {
        lpId = -1;
        break;
      }
    case EVT_BTNMODE: {
        config.doSleepW();
        break;
      }
    default:
        break;
  }
}

unsigned long lpdelay;
boolean checklpdelay(int m, unsigned long &tstamp) {
  if (millis() - tstamp > m) {
    tstamp = millis();
    return true;
  } else {
    return false;
  }
}

void onBtnDuringLongPress(int id) {
  if (network.status != CONNECTED && network.status!=SDREADY) return;
  if (checklpdelay(BTN_LONGPRESS_LOOP_DELAY, lpdelay)) {
    switch ((controlEvt_e)id) {
      case EVT_BTNLEFT: {
          controlsEvent(false);
          break;
        }
      case EVT_BTNRIGHT: {
          controlsEvent(true);
          break;
        }
      case EVT_BTNUP:
      case EVT_BTNDOWN: {
          if (display.mode() == PLAYER) {
            display.putRequest(NEWMODE, STATIONS);
          }
          if (display.mode() == STATIONS) {
            controlsEvent(id == EVT_BTNDOWN);
          }
          break;
        }
      default:
          break;
    }
  }
}

void controlsEvent(bool toRight, long volDelta) {
  if (display.mode() == NUMBERS) {
    display.numOfNextStation = 0;
    display.putRequest(NEWMODE, PLAYER);
  }
  if (display.mode() != STATIONS) {
    #if !defined(DUMMYDISPLAY) || defined(USE_NEXTION)
      display.putRequest(NEWMODE, VOL);
    #endif
    if(volDelta!=0){
      int64_t nv = static_cast<int64_t>(config.store.volume)+volDelta;
      if(nv<0) nv=0;
      if(nv>254) nv=254;
      player.setVol((uint8_t)nv);
    }else{
      player.stepVol(toRight);
    }
  }
  if (display.mode() == STATIONS) {
    display.resetQueue();
    int p = toRight ? display.currentPlItem + 1 : display.currentPlItem - 1;
    uint16_t cs = config.playlistLength();
    if (p < 1) p = cs;
    if (p > cs) p = 1;
    display.currentPlItem = p;
    display.putRequest(DRAWPLAYLIST, p);
  }
}

void onBtnClick(int id) {
  bool passBnCenter = (controlEvt_e)id==EVT_BTNCENTER || (controlEvt_e)id==EVT_ENCBTNB || (controlEvt_e)id==EVT_ENC2BTNB;
  controlEvt_e btnid = static_cast<controlEvt_e>(id);
  pm.on_btn_click(btnid);
  if (network.status != CONNECTED && network.status!=SDREADY && (controlEvt_e)id!=EVT_BTNMODE && !passBnCenter) return;
#if DSP_MODEL==DSP_SSD1322
  if ((display.mode()==EQMENU || display.mode()==DISPLAYLIGHTS) && passBnCenter) {
    if (btnid==EVT_ENCBTNB) display.requestCloseMenu();
    return;
  }
  if (passBnCenter && display.mode() == VOL) {
    display.requestCloseMenu();
    return;
  }
#endif
  if (btnid == EVT_ENCBTNB && display.mode() == PLAYER &&
      (network.status == CONNECTED || network.status == SDREADY)) {
    static uint8_t previousVolume = 0;
    const uint8_t volume = player.requestedVolume();
    if (volume) {
      previousVolume = volume;
      player.setVol(0);
    } else if (previousVolume) {
      player.setVol(previousVolume);
    }
    return;
  }
  switch (btnid) {
    case EVT_BTNLEFT: {
        controlsEvent(false);
        break;
      }
    case EVT_BTNCENTER:
    case EVT_ENCBTNB:
    case EVT_ENC2BTNB: {
        if (display.mode() == NUMBERS) {
          display.numOfNextStation = 0;
          display.putRequest(NEWMODE, PLAYER);
        }
        if (display.mode() == PLAYER) {
          player.toggle();
        }
        if (display.mode() == SCREENSAVER || display.mode() == SCREENBLANK) {
          display.putRequest(NEWMODE, PLAYER);
          #ifdef DSP_LCD
            delay(200);
          #endif
        }
        if (display.mode() == STATIONS) {
          display.putRequest(NEWMODE, PLAYER);
          if (btnid == EVT_ENCBTNB) break; // Right encoder cancels the selection.
          #ifdef DSP_LCD
            delay(200);
          #endif
          display.putRequest(CLOSEPLAYLIST, display.currentPlItem);
          //player.sendCommand({PR_PLAY, display.currentPlItem});
        }
        if(network.status==SOFT_AP || display.mode()==LOST){
          #ifdef USE_SD
            config.changeMode();
          #endif
        }
        break;
      }
    case EVT_BTNRIGHT: {
        controlsEvent(true);
        break;
      }
    case EVT_BTNUP:
    case EVT_BTNDOWN: {
        if (DSP_MODEL == DSP_DUMMY) {
          if (id == EVT_BTNUP) {
            player.next();
          } else {
            player.prev();
          }
        } else {
          if (display.mode() == PLAYER) {
            if(config.store.skipPlaylistUpDown || ENC2_BTNL!=255){
              if (id == EVT_BTNUP) {
                player.prev();
              } else {
                player.next();
              }
            }else{
              display.putRequest(NEWMODE, STATIONS);
            }
          }
          if (display.mode() == STATIONS) {
            controlsEvent(id == EVT_BTNDOWN);
          }
        }
        break;
      }
    #ifdef USE_SD
    case EVT_BTNMODE: {
      config.changeMode();
      break;
    }
    #endif
    default: break;
  }
}

void onBtnDoubleClick(int id) {
#if DSP_MODEL==DSP_SSD1322
  if ((display.mode()==EQMENU || display.mode()==DISPLAYLIGHTS) && (id==EVT_ENCBTNB || id==EVT_ENC2BTNB)) {
    if (id==EVT_ENCBTNB) display.requestCloseMenu();
    return;
  }
#endif
  if (display.mode() == SCREENSAVER || display.mode() == SCREENBLANK) {
    display.putRequest(NEWMODE, PLAYER);
    return;
  }
#if ENC_BTNL!=255 && ENC2_BTNL!=255 && !defined(DUMMYDISPLAY)
  if (id==EVT_ENCBTNB && display.mode()==VOL) {
    display.tryPutRequest(NEWMODE,PLAYER);
    return;
  }
  if (id==EVT_ENC2BTNB && (display.mode()==VOL || display.mode()==NUMBERS)) {
    display.numOfNextStation=0;
    display.tryPutRequest(NEWMODE,PLAYER);
    player.toggle();
    return;
  }
#endif
  switch ((controlEvt_e)id) {
    case EVT_BTNLEFT: {
        if (display.mode() != PLAYER) return;
        if (network.status != CONNECTED && network.status!=SDREADY) return;
        player.prev();
        break;
      }
    case EVT_BTNCENTER:
    case EVT_ENCBTNB:
    case EVT_ENC2BTNB: {
        //display.putRequest(NEWMODE, display.mode() == PLAYER ? VOL : PLAYER);
        onBtnClick(EVT_BTNMODE);
        break;
      }
    case EVT_BTNRIGHT: {
        if (display.mode() != PLAYER) return;
        if (network.status != CONNECTED && network.status!=SDREADY) return;
        player.next();
        break;
      }
    default:
        break;
  }
}
void setIRTolerance(uint8_t tl){
  config.saveValue(&config.store.irtlp, tl);
#if IR_PIN!=255
  irrecv.setTolerance(config.store.irtlp);
#endif
}
void flipTS(){
#if (TS_MODEL!=TS_MODEL_UNDEFINED) && (DSP_MODEL!=DSP_DUMMY)
  touchscreen.flip();
#endif
}
