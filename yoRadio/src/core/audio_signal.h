#ifndef YORADIO_AUDIO_SIGNAL_H
#define YORADIO_AUDIO_SIGNAL_H
#include <math.h>
#include <stddef.h>
#include <stdint.h>

namespace AudioSignal {
inline int8_t clampTone(int gain) { return gain < -6 ? -6 : (gain > 6 ? 6 : gain); }
// Default EQ input gain: half scale, with 6.02 dB of headroom.
constexpr float EQ_INPUT_GAIN = 0.5f;
// Display reference: compensate the default headroom and show any added attenuation.
constexpr float METER_REFERENCE_GAIN = 1.0f / EQ_INPUT_GAIN;
inline int16_t pcm16(float value) {
    if (!isfinite(value)) return 0;
    if (value >= 32767.0f) return 32767;
    if (value <= -32768.0f) return -32768;
    return static_cast<int16_t>(value);
}
inline int32_t pcm24(float value) {
    if(!isfinite(value)) return 0;
    if(value>=8388607.0f) return 8388607;
    if(value<=-8388608.0f) return -8388608;
    return static_cast<int32_t>(value);
}
inline int32_t balance24(int32_t sample,int amount,bool left) {
    amount=amount<-16?-16:amount>16?16:amount;
    const int attenuation=left?(amount<0?-amount:0):(amount>0?amount:0);
    return sample*(16-attenuation)/16;
}
// Convert only when the volume changes; PCM scaling uses fixed-point gain.
inline uint32_t masterGain(uint8_t level) {
    if (!level) return 0;
    if (level >= 254) return 65536;
    // Square the slider position for a gentler curve than a fixed dB step.
    constexpr uint32_t fullScale = 254u * 254u;
    return (65536u * level * level + fullScale / 2) / fullScale;
}
constexpr uint32_t slot24(int32_t sample, uint32_t gain) {
    return uint32_t((int64_t(sample) * gain) >> 16) * 256u;
}
inline int16_t balance(int16_t sample, int amount, bool left) {
    if (amount < -16) amount = -16;
    if (amount > 16) amount = 16;
    const int attenuation = left ? (amount < 0 ? -amount : 0) : (amount > 0 ? amount : 0);
    return static_cast<int16_t>(static_cast<int32_t>(sample) * (16 - attenuation) / 16);
}
inline uint32_t volume(int16_t left, int16_t right, uint32_t gain) {
    const int32_t l = (static_cast<int32_t>(left) * static_cast<int32_t>(gain)) >> 16;
    const int32_t r = (static_cast<int32_t>(right) * static_cast<int32_t>(gain)) >> 16;
    return (static_cast<uint32_t>(static_cast<uint16_t>(l)) << 16) |
           static_cast<uint16_t>(r);
}

// Small metering transport; the stream, decoder and DMA buffers are unchanged.
class StereoTap {
public:
    using Callback = void (*)(int16_t*, size_t, uint32_t, uint8_t);
    void reset() { _count = 0; _rate = 0; }
    void push(int16_t left, int16_t right, uint32_t rate, Callback callback) {
        if (!callback || !rate) { reset(); return; }
        if (rate != _rate) { reset(); _rate = rate; }
        _samples[_count++] = left;
        _samples[_count++] = right;
        if (_count == CAPACITY) flush(callback);
    }
    void flush(Callback callback) {
        if (_count && callback) callback(_samples, _count, _rate, 2);
        _count = 0;
    }
private:
    static constexpr size_t CAPACITY = 256; // 128 stereo frames, 512 bytes
    int16_t _samples[CAPACITY];
    size_t _count = 0;
    uint32_t _rate = 0;
};
}
#endif
