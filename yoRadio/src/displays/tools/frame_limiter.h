#ifndef YORADIO_FRAME_LIMITER_H
#define YORADIO_FRAME_LIMITER_H
#include <stdint.h>

namespace DisplayTiming {
class FrameLimiter {
public:
    constexpr explicit FrameLimiter(uint32_t intervalMs = 40) : _intervalMs(intervalMs) {}
    bool due(uint32_t now, bool force = false) {
        if (!force && _started && uint32_t(now - _last) < _intervalMs) return false;
        _last = now;
        _started = true;
        return true;
    }
    void reset() { _started = false; }
private:
    const uint32_t _intervalMs;
    uint32_t _last = 0;
    bool _started = false;
};
}
#endif
