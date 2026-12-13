#ifndef YORADIO_SPECTRUM_PEAKS_H
#define YORADIO_SPECTRUM_PEAKS_H

#include <stdint.h>
#include "spectrum_levels.h"

namespace SpectrumPeaks {
constexpr uint32_t HOLD_MS = 250;
constexpr uint32_t STALE_MS = 250;
constexpr float DECAY_DB_PER_SECOND = 20.0f;

class Peak {
public:
    void reset() { _level = 0.0f; _at = 0; }
    float value(uint32_t now) const {
        const uint32_t age = now - _at; // unsigned subtraction handles millis rollover
        const uint32_t falling = age > HOLD_MS ? age - HOLD_MS : 0;
        const float rangeDb = SpectrumLevels::CEILING_DBFS - SpectrumLevels::FLOOR_DBFS;
        const float decay = falling * (DECAY_DB_PER_SECOND / (1000.0f * rangeDb));
        return _level > decay ? _level - decay : 0.0f;
    }
    void observe(float level, uint32_t now) {
        if (!(level > 0.0f) || !isfinite(level)) return;
        if (level > 1.0f) level = 1.0f;
        if (level >= value(now)) { _level = level; _at = now; }
    }
private:
    float _level = 0.0f;
    uint32_t _at = 0;
};

inline unsigned segmentCount(unsigned spacing, unsigned height) {
    if (!height) return 0;
    if (!spacing) spacing = 1;
    const unsigned preferred = spacing == 2 ? 12 : (spacing == 3 ? 8 : height);
    const unsigned fits = height / spacing + 1;
    return preferred < fits ? preferred : fits;
}

// A count of one occupies the bottom line; peaks use this same grid.
inline int segmentY(int bottom, unsigned count, unsigned spacing) {
    return bottom - static_cast<int>((count - 1) * (spacing ? spacing : 1));
}
}
#endif
