#include "options.h"
#include "auto_sleep.h"
#include <esp_sleep.h>
namespace AutoSleep {
void begin() {
  // Preserve the existing encoder-button wake source for manual sleep.
  // No stopped-playback timer or automatic deep-sleep transition.
#if ENC2_BTNB!=255
  esp_sleep_enable_ext0_wakeup(static_cast<gpio_num_t>(ENC2_BTNB),0);
#endif
}
}
