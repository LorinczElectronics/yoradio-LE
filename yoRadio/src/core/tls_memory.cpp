#include "tls_memory.h"
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>
#include <atomic>
#include <stdint.h>

namespace TlsMemory {
namespace {
constexpr size_t PSRAM_THRESHOLD=4096;
enum class Policy { NOT_STARTED, ENABLED, NO_PSRAM, UNAVAILABLE, FAILED };
Policy policy=Policy::NOT_STARTED; // Setup writes before web/network tasks start.
std::atomic<uint32_t> psramCalls{0}, psramBytes{0}, internalCalls{0}, fallbacks{0};

#if defined(MBEDTLS_PLATFORM_MEMORY) && !defined(MBEDTLS_PLATFORM_CALLOC_MACRO) && !defined(MBEDTLS_PLATFORM_FREE_MACRO)
void* tlsCalloc(size_t count,size_t size) {
    if (!count || !size || size>SIZE_MAX/count) return nullptr;
    const size_t bytes=count*size;
    if (bytes>=PSRAM_THRESHOLD) {
        // Bulk TLS record/certificate storage can live in byte-addressable
        // PSRAM. Keep small control/crypto allocations internal. Payload sizes
        // are unchanged; no allocation header or staging buffer is added.
        void* memory=heap_caps_calloc(count,size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if (memory) {
            psramCalls.fetch_add(1,std::memory_order_relaxed);
            psramBytes.fetch_add(uint32_t(bytes),std::memory_order_relaxed);
            return memory;
        }
        fallbacks.fetch_add(1,std::memory_order_relaxed);
    }
    // Preserve this installed core's internal-only policy for small/fallback
    // requests. Do not call mbedtls_calloc here: that would recurse into us.
    void* memory=heap_caps_calloc(count,size,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
    if (memory) internalCalls.fetch_add(1,std::memory_order_relaxed);
    return memory;
}
void tlsFree(void* memory) {
    // Both heaps (including allocations made before hook installation) use
    // the same capability allocator; no pointer tagging is needed.
    if (memory) heap_caps_free(memory);
}
#endif
}

void begin() {
    if (policy!=Policy::NOT_STARTED) return;
    if (!psramFound()) { policy=Policy::NO_PSRAM; return; }
#if defined(MBEDTLS_PLATFORM_MEMORY) && !defined(MBEDTLS_PLATFORM_CALLOC_MACRO) && !defined(MBEDTLS_PLATFORM_FREE_MACRO)
    // Global MbedTLS hook: install before any network TLS connection and leave
    // this compatible calloc/free pair installed for the firmware lifetime.
    policy=mbedtls_platform_set_calloc_free(tlsCalloc,tlsFree)==0 ? Policy::ENABLED : Policy::FAILED;
#else
    policy=Policy::UNAVAILABLE;
#endif
}

String report() {
    if (policy!=Policy::ENABLED) {
        const char* reason=policy==Policy::NO_PSRAM ? "no PSRAM" :
            policy==Policy::UNAVAILABLE ? "allocator hook unavailable" :
            policy==Policy::FAILED ? "allocator hook failed" : "not initialized";
        return String("TLS memory policy: core default (")+reason+")\n";
    }
    String text="TLS memory policy: allocations >=4096 bytes prefer PSRAM; smaller requests internal\n";
    text+="TLS allocations since boot: PSRAM "+String(psramCalls.load())+" ("+
        String(psramBytes.load()/1024.0f,1)+" KiB requested cumulatively); internal "+
        String(internalCalls.load())+"; PSRAM fallbacks "+String(fallbacks.load())+"\n";
    return text;
}
}
