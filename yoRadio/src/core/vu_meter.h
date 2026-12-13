#ifndef YORADIO_VU_METER_H
#define YORADIO_VU_METER_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "audio_signal.h"

namespace VuMeter {
constexpr uint16_t WIDTH = 200;
constexpr double FLOOR_DBFS = -60.0;
constexpr uint32_t STALE_MS = 250;
constexpr uint32_t PEAK_HOLD_MS = 250;
constexpr double PEAK_DECAY_DB_PER_SECOND = 20.0;

// Display-owned peak state, independent for L/R. Keep fractional pixels during
// decay so rounding and redraw frequency do not change the rate.
class Peak {
public:
    void reset() { _width = 0.0f; _at = 0; }
    void observe(uint16_t width, uint32_t now) {
        if (width > WIDTH) width = WIDTH;
        if (width && width >= value(now)) { _width = width; _at = now; }
    }
    float value(uint32_t now) const {
        const uint32_t age = now - _at;
        const uint32_t falling = age > PEAK_HOLD_MS ? age - PEAK_HOLD_MS : 0;
        const float decay = falling * (float(PEAK_DECAY_DB_PER_SECOND) * WIDTH /
                                       (1000.0f * -FLOOR_DBFS));
        return _width > decay ? _width - decay : 0.0f;
    }
    uint16_t pixels(uint32_t now) const {
        return static_cast<uint16_t>(floorf(value(now) + 0.5f));
    }
private:
    float _width = 0.0f;
    uint32_t _at = 0;
};

// Input-equivalent RMS reference: compensate fixed EQ headroom for display only.
// Flat EQ / center balance / full-scale decoded sine reads approximately -3.01 dB.
inline uint8_t pixelsFromAmplitude(double amplitude,
                                   double referenceGain = AudioSignal::METER_REFERENCE_GAIN) {
    if (!(amplitude > 0.0) || !isfinite(amplitude)) return 0;
    const double db = 20.0 * log10(amplitude * referenceGain / 32768.0);
    if (db <= FLOOR_DBFS) return 0;
    if (db >= 0.0) return WIDTH;
    return static_cast<uint8_t>(floor((db - FLOOR_DBFS) * WIDTH / -FLOOR_DBFS + 0.5));
}

struct Levels {
    uint8_t rmsLeft, rmsRight;
};

// Audio-thread-owned, constant-memory accumulator. No audio buffers allocated.
class StereoRms {
public:
    void reset() {
        clearWindow();
        _rate = 0;
        _channels = 0;
        _levels = {};
    }

    bool feed(const int16_t* samples, size_t count, uint32_t rate, uint8_t channels) {
        if (!samples || !rate || (channels != 1 && channels != 2)) return false;
        if (rate != _rate || channels != _channels) {
            reset();
            _rate = rate;
            _channels = channels;
        }
        const uint32_t window = rate / 50 ? rate / 50 : 1; // 20 ms
        bool completed = false;
        for (size_t i = 0; i + channels <= count; i += channels) {
            const int32_t left = samples[i];
            const int32_t right = channels == 2 ? samples[i + 1] : left;
            _sumL += left;
            _sumR += right;
            _squaresL += static_cast<int64_t>(left) * left;
            _squaresR += static_cast<int64_t>(right) * right;
            if (++_count == window) {
                _levels.rmsLeft = rmsLevel(_sumL, _squaresL);
                _levels.rmsRight = rmsLevel(_sumR, _squaresR);
                clearWindow();
                completed = true;
            }
        }
        return completed;
    }

    Levels levels() const { return _levels; }

private:
    uint8_t rmsLevel(int64_t sum, int64_t squares) const {
        const double mean = static_cast<double>(sum) / _count;
        const double power = static_cast<double>(squares) / _count - mean * mean;
        return pixelsFromAmplitude(power > 0.0 ? sqrt(power) : 0.0);
    }
    void clearWindow() {
        _sumL = _sumR = _squaresL = _squaresR = 0;
        _count = 0;
    }
    int64_t _sumL = 0, _sumR = 0, _squaresL = 0, _squaresR = 0;
    uint32_t _count = 0, _rate = 0;
    uint8_t _channels = 0;
    Levels _levels{};
};

void process(const int16_t* samples, size_t count, uint32_t rate, uint8_t channels, bool enabled);
Levels levels();
}
#endif
