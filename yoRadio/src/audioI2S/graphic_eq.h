#ifndef LE_GRAPHIC_EQ_H
#define LE_GRAPHIC_EQ_H

#include "freertos/FreeRTOS.h"
#include <Arduino.h>
#include <atomic>
#include <math.h>
#include "../core/audio_signal.h"

// Audio-thread-owned stereo biquads. Control threads publish only a packed target.
class GraphicEq {
public:
    static constexpr unsigned BANDS = 9;
    static constexpr uint64_t FLAT = 0xC6318C6318Cull;
    static constexpr uint64_t BAND_MASK = (1ULL << 45) - 1;
    static constexpr int MIN_INPUT_GAIN_DB = -18;
    static constexpr int MAX_INPUT_GAIN_DB = 0;
    static constexpr int DEFAULT_INPUT_GAIN_DB = -6;
    static constexpr uint64_t withInputGain(uint64_t packedBands, int db) {
        // Preserve the saved codes for -12 through 0 dB. Codes 13-18 store the new range.
        const uint32_t code = db < -12 ? uint32_t(-db) : db <= DEFAULT_INPUT_GAIN_DB
            ? uint32_t(DEFAULT_INPUT_GAIN_DB - db) : uint32_t(db + 12);
        return (packedBands & BAND_MASK) | (uint64_t(code) << 45);
    }
    static constexpr int inputGainDb(uint64_t settings) {
        const int code = int(settings >> 45);
        return code > 12 ? -code : code <= 6 ? DEFAULT_INPUT_GAIN_DB - code : code - 12;
    }
    inline static constexpr float FREQUENCIES[BANDS] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

    static uint64_t pack(const int8_t* gains) {
        uint64_t value = 0;
        for (unsigned i = 0; i < BANDS; ++i)
            value |= uint64_t(clampBand(gains[i]) + 12) << (i * 5);
        return value;
    }
    static int8_t gain(uint64_t value, unsigned band) {
        return clampBand(int((value >> (band * 5)) & 31u) - 12);
    }
    static constexpr int clampBand(int db) { return db < -12 ? -12 : (db > 12 ? 12 : db); }
    void request(uint64_t settings) {
        portENTER_CRITICAL(&_settingsMux);
        _requested = settings;
        portEXIT_CRITICAL(&_settingsMux);
    }
    void requestBands(const int8_t* gains) {
        const uint64_t bands = pack(gains);
        portENTER_CRITICAL(&_settingsMux);
        _requested = (_requested & ~BAND_MASK) | bands;
        portEXIT_CRITICAL(&_settingsMux);
    }
    void reset() {
        _rate = 0;
        _remaining = 0;
        _clipEvents = 0;
        _haveClipEvent = false;
        _autoReductionDb.store(0, std::memory_order_relaxed);
    }

    // Called at audio-loop/sample-rate boundaries, never from the web task.
    void update(uint32_t rate) {
        if (rate < 1000) return;
        portENTER_CRITICAL(&_settingsMux);
        const uint64_t target = _requested;
        portEXIT_CRITICAL(&_settingsMux);
        if (rate != _rate) {
            _rate = rate;
            _active = 0;
            _banks[0] = Bank{};
            configure(_banks[0], target);
            _banks[1] = _banks[0];
            _applied = target;
            _remaining = 0;
        } else if (!_remaining && target != _applied) {
            if (inputGainDb(target) != inputGainDb(_applied)) {
                _clipEvents = 0;
                _haveClipEvent = false;
                _autoReductionDb.store(0, std::memory_order_relaxed);
            }
            Bank& next = _banks[1 - _active];
            next = _banks[_active];
            configure(next, target);
            _applied = target;
            _remaining = FADE_FRAMES;
        }
    }

    void process(int16_t sample[2]) {
        float l,r;processFloat(sample[0],sample[1],l,r);
        checkClip(l, r, 32767.0f, -32768.0f);
        sample[0]=AudioSignal::pcm16(l);sample[1]=AudioSignal::pcm16(r);
    }
    void process24(int32_t sample[2]) {
        // Same state units for both paths; retain the fractional low 8 bits.
        float l,r;processFloat(sample[0]/256.0f,sample[1]/256.0f,l,r);
        checkClip(l * 256.0f, r * 256.0f, 8388607.0f, -8388608.0f);
        sample[0]=AudioSignal::pcm24(l*256.0f);sample[1]=AudioSignal::pcm24(r*256.0f);
    }

    int autoReductionDb() const { return _autoReductionDb.load(std::memory_order_relaxed); }

    static bool clippingRecently() {
        uint32_t last = _lastClip.load(std::memory_order_relaxed);
        if (!last) return false;
        if (uint32_t(millis() - last) < 1000) return true;
        _lastClip.compare_exchange_strong(last, 0, std::memory_order_relaxed);
        return false;
    }

private:
    inline static std::atomic<uint32_t> _lastClip{0};
    uint32_t _clipWindowStart = 0, _lastClipEvent = 0;
    uint8_t _clipEvents = 0;
    std::atomic<uint32_t> _autoReductionDb{0};
    bool _haveClipEvent = false;
    void checkClip(float left, float right, float high, float low) {
        if (left > high || left < low || right > high || right < low) {
            const uint32_t now = millis();
            _lastClip.store(now ? now : UINT32_MAX, std::memory_order_relaxed);
            if (_haveClipEvent && uint32_t(now - _lastClipEvent) < 100) return;
            if (!_clipEvents || uint32_t(now - _clipWindowStart) >= 10000) {
                _clipWindowStart = now;
                _clipEvents = 0;
            }
            _lastClipEvent = now;
            _haveClipEvent = true;
            if (++_clipEvents == 10) {
                _clipEvents = 0;
                const int reduction = autoReductionDb();
                if (inputGainDb(_applied) - reduction > MIN_INPUT_GAIN_DB) {
                    constexpr float oneDbDown = 0.89125094f;
                    for (auto& bank : _banks) bank.inputGain *= oneDbDown;
                    _autoReductionDb.store(reduction + 1, std::memory_order_relaxed);
                }
            }
        }
    }
    void processFloat(float left,float right,float& l,float& r) {
        l = run(_banks[_active], left, 0);
        r = run(_banks[_active], right, 1);
        if (_remaining) {
            Bank& next = _banks[1 - _active];
            const float blend = float(FADE_FRAMES - _remaining + 1) / FADE_FRAMES;
            l += (run(next, left, 0) - l) * blend;
            r += (run(next, right, 1) - r) * blend;
            if (!--_remaining) _active = 1 - _active;
        }
    }

    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = {}, z2[2] = {};
        bool enabled = false;
    };
    struct Bank {
        Biquad band[BANDS];
        float inputGain = AudioSignal::EQ_INPUT_GAIN;
        bool any = false;
    };
    static constexpr unsigned FADE_FRAMES = 512;
    portMUX_TYPE _settingsMux = portMUX_INITIALIZER_UNLOCKED;
    uint64_t _requested = FLAT, _applied = FLAT;
    uint32_t _rate = 0;
    Bank _banks[2];
    unsigned _active = 0, _remaining = 0;

    static float run(Bank& bank, float value, unsigned channel) {
        value *= bank.inputGain;
        if (!bank.any) return value;
        for (auto& f : bank.band) {
            if (!f.enabled) continue; // Flat/above-Nyquist bands cost no filtering.
            const float out = f.b0 * value + f.z1[channel];
            f.z1[channel] = f.b1 * value - f.a1 * out + f.z2[channel];
            f.z2[channel] = f.b2 * value - f.a2 * out;
            value = out;
        }
        return value;
    }

    void configure(Bank& bank, uint64_t target) {
        constexpr double piValue = 3.14159265358979323846;
        const int db = inputGainDb(target);
        bank.inputGain = db == DEFAULT_INPUT_GAIN_DB ? AudioSignal::EQ_INPUT_GAIN : powf(10.0f, db / 20.0f);
        const int reduction = autoReductionDb();
        if (reduction) bank.inputGain *= powf(10.0f, -reduction / 20.0f);
        bank.any = false;
        for (unsigned i = 0; i < BANDS; ++i) {
            auto& f = bank.band[i];
            const int db = gain(target, i);
            const bool enabled = db && FREQUENCIES[i] < _rate * 0.49;
            if (!enabled || !f.enabled) {
                f.z1[0] = f.z1[1] = f.z2[0] = f.z2[1] = 0;
            }
            f.enabled = enabled;
            if (!enabled) continue;
            bank.any = true;
            // RBJ peaking EQ, Q=1; frequencies are spaced roughly one octave.
            const double a = pow(10.0, db / 40.0);
            const double omega = 2 * piValue * FREQUENCIES[i] / _rate;
            const double alpha = sin(omega) / 2;
            const double divisor = 1 + alpha / a;
            f.b0 = (1 + alpha * a) / divisor;
            f.b1 = -2 * cos(omega) / divisor;
            f.b2 = (1 - alpha * a) / divisor;
            f.a1 = f.b1;
            f.a2 = (1 - alpha / a) / divisor;
        }

    }
};
#endif
