#pragma once
#include <esp_heap_caps.h>
#include <atomic>
#include <memory>
#include <algorithm>
#include <cstring>
#include <new>
#include <cstdint>
#include <cstdarg>
#include <cmath>
#include <cassert>
#include <climits>
namespace LEOpus {
inline std::atomic<size_t> psramBytes{0}, psramPeak{0};
inline void* allocate(size_t size) {
    if(!size) size=1;
    void* p=heap_caps_malloc(size,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!p) throw std::bad_alloc();
    size_t now=psramBytes.fetch_add(heap_caps_get_allocated_size(p))+heap_caps_get_allocated_size(p);
    size_t peak=psramPeak.load();
    while(now>peak && !psramPeak.compare_exchange_weak(peak,now)){}
    return p;
}
struct PsramDeleter {
    void operator()(void* p) const {
        if(p){psramBytes.fetch_sub(heap_caps_get_allocated_size(p));heap_caps_free(p);}
    }
};
}
