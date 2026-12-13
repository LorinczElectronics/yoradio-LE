#ifndef YORADIO_SPECTRUM_LEVELS_H
#define YORADIO_SPECTRUM_LEVELS_H

#include <math.h>
#include <stddef.h>
#include "../../core/audio_signal.h"

namespace SpectrumLevels {
constexpr float FLOOR_DBFS = -48.0f;
constexpr float CEILING_DBFS = 0.0f;

// Match the bundled arduinoFFT Hann coefficients (0.54, rather than 0.5).
// Normalizing by their sum compensates both FFT length and window gain.
inline float windowSum(size_t count, size_t fftSize) {
    if (!count || fftSize < 2) return 0.0f;
    if (count >= fftSize) return 0.54f * (fftSize - 1);
    float sum = 0.0f;
    for (size_t i = 0; i < count; ++i)
        sum += 0.54f * (1.0f - cosf(6.283185307179586f * i / (fftSize - 1)));
    return sum;
}

// Positive-frequency peak amplitude: a bin-centred full-scale sine is 0 dBFS.
// Compensate fixed EQ headroom for the display; retain EQ/balance influence.
// This is a fixed reference, with no automatic gain or per-frame rescaling.
inline float magnitudeToLevel(float magnitude, float windowGain) {
    if (!(windowGain > 0.0f) || !(magnitude > 0.0f) || !isfinite(magnitude)) return 0.0f;
    const float amplitude = 2.0f * magnitude * AudioSignal::METER_REFERENCE_GAIN / windowGain;
    if (amplitude >= 1.0f) return 1.0f;
    const float db = 20.0f * log10f(amplitude);
    if (db <= FLOOR_DBFS) return 0.0f;
    return (db - FLOOR_DBFS) / (CEILING_DBFS - FLOOR_DBFS);
}

// Half-open frequency intervals [lowHz, highHz) use unique AC bin centres.
// A band with no measurable bin stays empty; never borrow a neighbour's bin.
inline bool bandBins(float lowHz, float highHz, float sampleRate, size_t fftSize,
                     int& first, int& end) {
    if (!(sampleRate > 0) || fftSize < 2 || !(highHz > lowHz)) return false;
    const float hzPerBin = sampleRate / fftSize;
    first = static_cast<int>(ceilf(lowHz / hzPerBin));
    end = static_cast<int>(ceilf(highHz / hzPerBin));
    if (first < 1) first = 1;
    const int nyquist = static_cast<int>(fftSize / 2);
    if (end > nyquist) end = nyquist;
    return first < end;
}

inline unsigned steps(float level, unsigned maximum) {
    if (!(level > 0.0f)) return 0;
    if (level >= 1.0f) return maximum;
    return static_cast<unsigned>(floorf(level * maximum + 0.5f));
}
} // namespace SpectrumLevels
#endif
