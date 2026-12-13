#include "web_file_guard.h"
#include <atomic>
#include <esp_heap_caps.h>
namespace WebFileGuard {
namespace { std::atomic<unsigned> slots{0}, refused{0}; }
bool acquire() {
  unsigned current=slots.load();
  while (current<MAX_OPEN) {
    if (slots.compare_exchange_weak(current,current+1)) {
      const uint32_t caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
      if (heap_caps_get_free_size(caps)>=MIN_INTERNAL_FREE &&
          heap_caps_get_largest_free_block(caps)>=MIN_INTERNAL_BLOCK) return true;
      slots.fetch_sub(1);
      break;
    }
  }
  refused.fetch_add(1);
  return false;
}
void release() { slots.fetch_sub(1); }
unsigned active() { return slots.load(); }
unsigned rejected() { return refused.load(); }
}
