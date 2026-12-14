#include "web_asset_cache.h"
#include "web_file_guard.h"
#include "tls_memory.h"
#include <esp_heap_caps.h>
#include <esp_flash.h>
#if CONFIG_SPIRAM
#include <esp_psram.h>
#endif
#include "options.h"
#include "restart_diagnostics.h"
#include "config.h"
#include "player.h"
#if DSP_MODEL==DSP_SSD1322
#include "../displays/dspcore.h"
#include "../displays/widgets/widgets.h"
#endif
#include <Arduino.h>
#include <Preferences.h>
#include <esp_system.h>
#include <esp_app_desc.h>
#include <esp_core_dump.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/idf_additions.h>
#include <atomic>
#include "../AsyncWebServer/ESPAsyncWebServer.h"

namespace RestartDiagnostics {
namespace {
String bootRecord, previousBoot, lastAbnormal, dumpReport;
bool storageSaved=false;
struct UiEvent { uint32_t ms; char text[72]; };
UiEvent uiEvents[16];
uint8_t uiEventHead=0, uiEventCount=0;
portMUX_TYPE uiEventMux=portMUX_INITIALIZER_UNLOCKED;
#if configGENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && !CONFIG_FREERTOS_SMP
// Reuse the ESP timer service and FreeRTOS accounting. No additional task,
// idle hook, calibration loop, task enumeration or allocation per sample.
esp_timer_handle_t cpuTimer=nullptr;
std::atomic<uint32_t> cpuLoad[portNUM_PROCESSORS]; // Tenths of a percent.
std::atomic<bool> cpuSampleReady{false};
uint32_t previousIdle[portNUM_PROCESSORS]={};
int64_t previousCpuSample=0;
void sampleCpuLoad(void*) {
  const int64_t now=esp_timer_get_time();
  const uint64_t elapsed=now-previousCpuSample;
  if (!elapsed) return;
  for (int core=0; core<portNUM_PROCESSORS; ++core) {
    const uint32_t idle=uint32_t(ulTaskGetIdleRunTimeCounterForCore(core));
    // Unsigned difference also handles the runtime counter's 32-bit wrap.
    const uint32_t idleDelta=idle-previousIdle[core];
    previousIdle[core]=idle;
    const uint32_t idlePermille=uint64_t(idleDelta)*1000/elapsed;
    cpuLoad[core].store(idlePermille>=1000 ? 0 : 1000-idlePermille);
  }
  previousCpuSample=now;
  cpuSampleReady.store(true);
}
void beginCpuLoad() {
  if (cpuTimer) return;
  previousCpuSample=esp_timer_get_time();
  for (int core=0; core<portNUM_PROCESSORS; ++core)
    previousIdle[core]=uint32_t(ulTaskGetIdleRunTimeCounterForCore(core));
  esp_timer_create_args_t args={};
  args.callback=sampleCpuLoad;
  args.dispatch_method=ESP_TIMER_TASK;
  args.name="cpu-load";
  args.skip_unhandled_events=true;
  if (esp_timer_create(&args,&cpuTimer)==ESP_OK &&
      esp_timer_start_periodic(cpuTimer,1000000)!=ESP_OK) {
    esp_timer_delete(cpuTimer); cpuTimer=nullptr;
  }
}
#endif
const char* reasonName(esp_reset_reason_t reason) {
  switch(reason) {
    case ESP_RST_POWERON: return "Power-on";
    case ESP_RST_EXT: return "External reset";
    case ESP_RST_SW: return "Software restart";
    case ESP_RST_PANIC: return "Panic / exception";
    case ESP_RST_INT_WDT: return "Interrupt watchdog";
    case ESP_RST_TASK_WDT: return "Task watchdog";
    case ESP_RST_WDT: return "Other watchdog";
    case ESP_RST_DEEPSLEEP: return "Deep-sleep wake";
    case ESP_RST_BROWNOUT: return "Brownout / low supply voltage";
    case ESP_RST_SDIO: return "SDIO reset";
    default: return "Unknown / other reset";
  }
}
bool abnormal(esp_reset_reason_t reason) {
  return reason==ESP_RST_PANIC || reason==ESP_RST_INT_WDT ||
    reason==ESP_RST_TASK_WDT || reason==ESP_RST_WDT || reason==ESP_RST_BROWNOUT;
}
String address(uint32_t value) {
  char text[12]; snprintf(text,sizeof(text),"0x%08lx",(unsigned long)value); return String(text);
}
bool authenticated(AsyncWebServerRequest* request) {
#if defined(HTTP_USER) && defined(HTTP_PASS)
  if (!request->authenticate(HTTP_USER,HTTP_PASS)) {
    request->requestAuthentication(); return false;
  }
#endif
  return true;
}
String report() {
  String text; text.reserve(3500);
  text="yoRadio LE restart diagnostics\n\nCURRENT BOOT\n";
  text+=bootRecord;
#ifdef ARDUINO_FQBN
  text+="\nArduino board target: " ARDUINO_FQBN "\n";
#elif defined(ARDUINO_BOARD)
  text+="\nArduino board target: " ARDUINO_BOARD "\n";
#endif
  text+="ESP32 chip model: "+String(ESP.getChipModel())+"; revision: "+String(ESP.getChipRevision())+"\n";
#if CONFIG_IDF_TARGET_ESP32
  text+="Module variant: check the physical module marking for the exact part number\n";
#endif
  uint32_t flashBytes=0;
  if (esp_flash_get_physical_size(esp_flash_default_chip,&flashBytes)==ESP_OK && flashBytes) {
    text+="Detected flash: "+String(flashBytes)+" bytes ("+String(flashBytes/1048576.0f,2)+" MiB)\n";
  } else text+="Detected flash: unavailable\n";
#if CONFIG_SPIRAM
  const size_t psramBytes=esp_psram_get_size();
  if (psramBytes) {
    text+="Detected PSRAM: "+String(psramBytes)+" bytes ("+String(psramBytes/1048576.0f,2)+" MiB)\n";
  } else text+="Detected PSRAM: unavailable (not initialized)\n";
#else
  text+="Detected PSRAM: disabled in this build\n";
#endif
  text+="PSRAM heap capacity: "+String(ESP.getPsramSize())+" bytes\n";
  text+="\nUptime: "+String(millis()/1000)+" seconds\n";
#if configGENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && !CONFIG_FREERTOS_SMP
  if (cpuSampleReady.load()) {
    for (int core=0; core<portNUM_PROCESSORS; ++core)
      text+="CPU"+String(core)+" load (last ~1 second): "+String(cpuLoad[core].load()/10.0f,1)+"%\n";
    text+="CPU load is estimated from non-idle time; polling counts as busy.\n";
  } else text+=cpuTimer ? "CPU load: waiting for first sample\n" : "CPU load: sampler unavailable\n";
#else
  text+="CPU load: runtime accounting unavailable in this ESP32 core build\n";
#endif
#if DSP_MODEL==DSP_SSD1322
  for (const bool spectrum : {false,true}) {
    const auto checks = VuWidget::visualizerDisplayChecks(spectrum);
    text+=spectrum ? "FFT" : "VU";
    text+=" framebuffer samples: "+String(checks.samples)+
          "; badge changes: "+String(checks.badgeChanges)+
          "; gap writes: "+String(checks.gapWrites)+"\n";
  }
#endif
  text+="Free internal/default heap: "+String(ESP.getFreeHeap())+" bytes\n";
  text+="Minimum free heap this boot: "+String(ESP.getMinFreeHeap())+" bytes\n";
  text+="Free PSRAM: "+String(ESP.getFreePsram())+" bytes\n";
  const uint32_t internalCaps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
  text+="Free internal 8-bit heap: "+String(heap_caps_get_free_size(internalCaps))+" bytes\n";
  text+="Largest free internal 8-bit block: "+String(heap_caps_get_largest_free_block(internalCaps))+" bytes\n";
  text+="Web assets cached in PSRAM: "+String(WebAssetCache::count())+"\n";
  text+="Active web file responses: "+String(WebFileGuard::active())+" / "+String(WebFileGuard::MAX_OPEN)+"\n";
  text+="Web file requests deferred/rejected this boot: "+String(WebFileGuard::rejected())+"\n";
  // Read driver state; no scan, reconnect or change to Wi-Fi configuration.
  wifi_ap_record_t ap={};
  if (esp_wifi_sta_get_ap_info(&ap)==ESP_OK)
    text+="Wi-Fi RSSI: "+String(ap.rssi)+" dBm; channel: "+String(ap.primary)+"\n";
  else text+="Wi-Fi: not associated with an access point\n";
  wifi_phy_mode_t phy;
  if (esp_wifi_sta_get_negotiated_phymode(&phy)==ESP_OK) {
    const char* mode="unknown";
    switch (phy) {
      case WIFI_PHY_MODE_LR: mode="long range"; break;
      case WIFI_PHY_MODE_11B: mode="802.11b"; break;
      case WIFI_PHY_MODE_11G: mode="802.11g"; break;
      case WIFI_PHY_MODE_11A: mode="802.11a"; break;
      case WIFI_PHY_MODE_HT20: mode="802.11n HT20 (20 MHz)"; break;
      case WIFI_PHY_MODE_HT40: mode="802.11n HT40 (40 MHz)"; break;
      case WIFI_PHY_MODE_HE20: mode="802.11ax HE20 (20 MHz)"; break;
      case WIFI_PHY_MODE_VHT20: mode="802.11ac VHT20 (20 MHz)"; break;
    }
    text+=String("Wi-Fi negotiated link mode: ")+mode+"\n";
  } else text+="Wi-Fi negotiated link mode: unavailable\n";
  text+="Wi-Fi per-packet PHY speed: not exposed by driver API; stream throughput is reported below\n";
  wifi_ps_type_t ps;
  if (esp_wifi_get_ps(&ps)==ESP_OK)
    text+=String("Wi-Fi power saving: ")+(ps==WIFI_PS_NONE ? "OFF" : "ON")+"\n";
  int8_t txPower;
  if (esp_wifi_get_max_tx_power(&txPower)==ESP_OK)
    text+="Wi-Fi configured TX power limit: "+String(txPower/4.0f,2)+" dBm\n";
  wifi_country_t country={};
  if (esp_wifi_get_country(&country)==ESP_OK) {
    const char code[]={country.cc[0],country.cc[1],0};
    text+=String("Wi-Fi regulatory country: ")+code+"; allowed channels "+String(country.schan)+".."+
      String(int(country.schan)+int(country.nchan)-1)+"\n";
  }
#if I2S_DOUT!=255
  text+=TlsMemory::report();
  text+=player.connectionReport();
  text+=player.oggFlacReport();
#endif

  text+=player.recoveryReport();
  text+=storageSaved?"Boot record saved to NVS.\n":"Boot record could not be saved to NVS.\n";
  text+="\nPREVIOUS BOOT RECORD\n"+previousBoot;
  text+="\n\nLAST RECORDED ABNORMAL RESET\n"+lastAbnormal;
  text+="\n\nRETAINED CRASH DUMP\n"+dumpReport;
  UiEvent events[16]; uint8_t count, start;
  portENTER_CRITICAL(&uiEventMux);
  count=uiEventCount; start=(uiEventHead+16-count)%16;
  for(uint8_t i=0;i<count;++i) events[i]=uiEvents[(start+i)%16];
  portEXIT_CRITICAL(&uiEventMux);
  text+="\n\nUI / WEBSOCKET TRACE (last "+String(count)+", RAM since boot)\n";
  if(!count) text+="No navigation, redirect, command, or socket events recorded.\n";
  for(uint8_t i=0;i<count;++i)
    text+="+"+String(events[i].ms/1000)+"s "+events[i].text+"\n";
  text+="\nA retained dump can be older than the current reset. Match its ELF SHA with the crashing build.\n";
  text+="Power loss/brownout may leave no crash dump. No full serial log is recorded.\n";
  return text;
}
String htmlEscape(String value) {
  value.replace("&","&amp;"); value.replace("<","&lt;"); value.replace(">","&gt;");
  return value;
}
}
void recordUiEvent(const char* event) {
  if(!event) return;
  portENTER_CRITICAL(&uiEventMux);
  UiEvent& slot=uiEvents[uiEventHead];
  slot.ms=millis();
  strlcpy(slot.text,event,sizeof(slot.text));
  uiEventHead=(uiEventHead+1)%16;
  if(uiEventCount<16) ++uiEventCount;
  portEXIT_CRITICAL(&uiEventMux);
}
void begin() {
#if configGENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && !CONFIG_FREERTOS_SMP
  beginCpuLoad();
#endif
  const esp_reset_reason_t reason=esp_reset_reason();
  Preferences prefs;
  const bool opened=prefs.begin("le-restarts",false);
  uint32_t boots=0;
  if (opened) {
    boots=prefs.getUInt("boots",0);
    previousBoot=prefs.getString("lastboot","No previous record (first diagnostics-enabled boot).");
    lastAbnormal=prefs.getString("abnormal","None recorded since diagnostics was installed.");
  } else {
    previousBoot="Persistent storage unavailable.";
    lastAbnormal="Persistent storage unavailable.";
  }
  bootRecord="Boot number: "+String(boots+1)+"\nReset reason: "+reasonName(reason)+
    " ("+String((int)reason)+")\nFirmware: " YOVERSION "\nBuild: " __DATE__ " " __TIME__ "\nELF SHA256: ";
  const esp_app_desc_t* app=esp_app_get_description();
  for (size_t i=0;i<sizeof(app->app_elf_sha256);++i) {
    char byte[3]; snprintf(byte,sizeof(byte),"%02x",app->app_elf_sha256[i]); bootRecord+=byte;
  }
  bootRecord+="\n";
  if (abnormal(reason)) {
    lastAbnormal="Reset observed at startup:\n"+bootRecord+
      "\nPrevious boot/build record (the session that ended):\n"+previousBoot;
  }
  if (opened) {
    const bool countSaved=prefs.putUInt("boots",boots+1)==sizeof(uint32_t);
    const bool bootSaved=prefs.putString("lastboot",bootRecord)>0;
    const bool abnormalSaved=!abnormal(reason) || prefs.putString("abnormal",lastAbnormal)>0;
    storageSaved=countSaved && bootSaved && abnormalSaved;
    prefs.end();
  }
#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
  size_t dumpAddress=0, dumpSize=0;
  if (esp_core_dump_image_get(&dumpAddress,&dumpSize)==ESP_OK) {
    dumpReport="Flash dump present: "+String((unsigned)dumpSize)+" bytes\n";
    esp_core_dump_summary_t summary={};
    if (esp_core_dump_get_summary(&summary)==ESP_OK) {
      summary.exc_task[sizeof(summary.exc_task)-1]=0;
      summary.app_elf_sha256[sizeof(summary.app_elf_sha256)-1]=0;
      dumpReport+="Task: "+String(summary.exc_task)+"\nPC: "+address(summary.exc_pc)+"\n";
      dumpReport+="Crashing ELF SHA256: "+String((const char*)summary.app_elf_sha256)+"\n";
      char panicReason[160]={};
      if (esp_core_dump_get_panic_reason(panicReason,sizeof(panicReason))==ESP_OK) {
        panicReason[sizeof(panicReason)-1]=0;
        dumpReport+="Panic: "+String(panicReason)+"\n";
      }
      dumpReport+="Backtrace:";
      const size_t capacity=sizeof(summary.exc_bt_info.bt)/sizeof(summary.exc_bt_info.bt[0]);
      for(size_t i=0;i<summary.exc_bt_info.depth && i<capacity;++i)
        dumpReport+=" "+address(summary.exc_bt_info.bt[i]);
      dumpReport+=summary.exc_bt_info.corrupted?"\nBacktrace marked corrupted.\n":"\n";
    } else dumpReport+="Summary unavailable: dump may be incomplete or invalid.\n";
  } else dumpReport="No readable flash crash dump found.\n";
#else
  dumpReport="Flash ELF crash recording is not enabled in this build.\n";
#endif
}
void performanceSnapshot(char* output, size_t capacity) {
  int coreLoad[2]={-1,-1}; // -1 means unavailable or still warming up.
#if configGENERATE_RUN_TIME_STATS && CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && !CONFIG_FREERTOS_SMP
  if(cpuSampleReady.load()) {
    for(int core=0;core<portNUM_PROCESSORS && core<2;++core)
      coreLoad[core]=cpuLoad[core].load();
  }
#endif
  const auto usedPermille=[](uint32_t caps) -> int {
    const size_t total=heap_caps_get_total_size(caps);
    if(!total) return -1;
    const size_t free=heap_caps_get_free_size(caps);
    return free>=total ? 0 : int(uint64_t(total-free)*1000/total);
  };
  // Small stack-only reply; never build the full diagnostics report per poll.
  snprintf(output,capacity,
      "{\"performance\":{\"cpu0\":%d,\"cpu1\":%d,\"ram\":%d,\"psram\":%d}}",
      coreLoad[0],coreLoad[1],
      usedPermille(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
      usedPermille(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
}
void registerRoutes(AsyncWebServer& server) {
  server.on("/diagnostics.txt",HTTP_GET,[](AsyncWebServerRequest* request) {
    if (!authenticated(request)) return;
    auto* response=request->beginResponse(200,"text/plain; charset=utf-8",report());
    response->addHeader("Cache-Control","no-store");
    request->send(response);
  });
  server.on("/diagnostics",HTTP_GET,[](AsyncWebServerRequest* request) {
    if (!authenticated(request)) return;
    String html="<!doctype html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>Restart diagnostics</title><style>@font-face{font-family:'LE';src:url('/le-roman.woff') format('woff');font-weight:400;font-style:normal;font-display:swap;}body{background:#010101;color:#ddd;font:16px 'LE',Arial,sans-serif;max-width:1000px;margin:24px auto;padding:16px}a{color:#25d4c3}a:hover{text-decoration:underline}pre{font-family:inherit;white-space:pre-wrap;overflow-wrap:anywhere;line-height:1.45}</style></head><body><h1>Restart diagnostics</h1><p><a href='/settings.html'>Settings</a> &nbsp; <a href='/diagnostics.txt'>Plain text report</a></p><pre>";
    html+=htmlEscape(report()); html+="</pre></body></html>";
    auto* response=request->beginResponse(200,"text/html; charset=utf-8",html);
    response->addHeader("Cache-Control","no-store");
    request->send(response);
  });
}
}
