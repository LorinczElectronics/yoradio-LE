#include "vu_meter.h"
#include "Arduino.h"

namespace VuMeter {
namespace {
StereoRms meter;
portMUX_TYPE levelMux = portMUX_INITIALIZER_UNLOCKED;
Levels published{};
uint32_t publishedAt = 0;
uint32_t lastInput = 0, lastRate = 0;
uint8_t lastChannels = 0;

void publish(Levels value, uint32_t now) {
    portENTER_CRITICAL(&levelMux);
    published = value;
    publishedAt = now;
    portEXIT_CRITICAL(&levelMux);
}
}

void process(const int16_t* samples, size_t count, uint32_t rate, uint8_t channels, bool enabled) {
    const uint32_t now = millis();
    if (!enabled || !samples || !rate || (channels != 1 && channels != 2)) {
        meter.reset();
        lastRate = 0;
        publish({}, now);
        return;
    }
    if (rate != lastRate || channels != lastChannels || uint32_t(now - lastInput) > STALE_MS) {
        meter.reset();
        publish({}, now);
    }
    lastInput = now;
    lastRate = rate;
    lastChannels = channels;
    if (meter.feed(samples, count, rate, channels)) publish(meter.levels(), now);
}

Levels levels() {
    const uint32_t now = millis();
    portENTER_CRITICAL(&levelMux);
    const Levels value = published;
    const uint32_t age = now - publishedAt;
    portEXIT_CRITICAL(&levelMux);
    return age <= STALE_MS ? value : Levels{};
}
}
