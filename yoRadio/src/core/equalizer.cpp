#include "options.h"
#include "equalizer.h"
#include "config.h"
#include "player.h"
#include "netserver.h"
#include "../audioI2S/graphic_eq.h"
#include <Preferences.h>

namespace Equalizer {
namespace {
static_assert(BANDS == GraphicEq::BANDS, "EQ band counts must agree");
portMUX_TYPE settingsMux = portMUX_INITIALIZER_UNLOCKED;
constexpr const char* profileKeys[] = {"settings9web", "settings9sd"};
struct Profile {
    uint64_t settings = GraphicEq::FLAT;
    uint32_t changedAt = 0;
};
Profile requested[2]; // Protected by settingsMux.
uint64_t saved[2] = {GraphicEq::FLAT, GraphicEq::FLAT}; // Protected by prefsBusy.
std::atomic<bool> notify{false};
std::atomic_flag prefsBusy = ATOMIC_FLAG_INIT;
uint64_t applied = GraphicEq::FLAT;
uint32_t notifiedAt = 0, saveAttemptAt = 0;
unsigned appliedProfile = 0;
#if I2S_DOUT!=255 || I2S_INTERNAL
int reportedReduction = 0;
#endif

unsigned activeProfile() { return config.getMode() == PM_SDCARD ? 1 : 0; }

Profile readProfile(unsigned index) {
    portENTER_CRITICAL(&settingsMux);
    const Profile profile = requested[index];
    portEXIT_CRITICAL(&settingsMux);
    return profile;
}

void updateSetting(uint64_t mask, uint64_t bits) {
    const unsigned index = activeProfile();
    const uint32_t now = millis();
    portENTER_CRITICAL(&settingsMux);
    Profile& profile = requested[index];
    const uint64_t previous = profile.settings;
    const bool changed = (previous & mask) != bits;
    if (changed) profile = {(previous & ~mask) | bits, now};
    portEXIT_CRITICAL(&settingsMux);
    if (changed) notify.store(true);
}
void unpack(uint64_t value, int8_t* gains) {
    for (unsigned i = 0; i < BANDS; ++i) gains[i] = GraphicEq::gain(value, i);
}
}

void begin() {
    applied = GraphicEq::FLAT;
    Preferences prefs;
    if (prefs.begin("le-eq7", true)) {
        const uint32_t old = prefs.getUInt("settings", 0x06666666u);
        const int code = old >> 28;
        const int inputGain = code <= 6 ? -6 - code : code - 12;
        int8_t gains[BANDS] = {};
        const unsigned nearestOldBand[BANDS] = {0, 1, 1, 2, 3, 4, 5, 5, 6};
        int8_t legacy[7] = {};
        const bool hasLegacy = prefs.getBytesLength("gains") == sizeof(legacy) &&
                               prefs.getBytes("gains", legacy, sizeof(legacy)) == sizeof(legacy);
        for (unsigned i = 0; i < BANDS; ++i) {
            const unsigned band = nearestOldBand[i];
            gains[i] = hasLegacy && !prefs.isKey("settings")
                ? AudioSignal::clampTone(legacy[band])
                : AudioSignal::clampTone(int((old >> (4 * band)) & 15u) - 6);
        }
        const int db = inputGain >= -12 && inputGain <= 0 ? inputGain : -6;
        // Seed both profiles from the old shared settings on upgrade.
        const uint64_t legacySettings = prefs.getULong64("settings9", GraphicEq::withInputGain(GraphicEq::pack(gains), db));
        for (unsigned i = 0; i < 2; ++i)
            requested[i].settings = saved[i] = prefs.getULong64(profileKeys[i], legacySettings);
        prefs.end();
    }
    appliedProfile = activeProfile();
    applied = requested[appliedProfile].settings;
#if I2S_DOUT!=255 || I2S_INTERNAL
    player.setGraphicEq(applied);
#endif
}

int getGains(int8_t gains[BANDS], bool effective) {
    const uint64_t settings = readProfile(activeProfile()).settings;
    unpack(settings, gains);
    const int gain = GraphicEq::inputGainDb(settings);
#if I2S_DOUT!=255 || I2S_INTERNAL
    if (effective) return max(GraphicEq::MIN_INPUT_GAIN_DB, gain - player.eqAutoReductionDb());
#endif
    return gain;
}

void setBand(unsigned band, int value) {
    if (band >= BANDS) return;
    const unsigned shift = band * 5;
    const uint64_t mask = 31ULL << shift;
    const uint64_t bits = uint64_t(GraphicEq::clampBand(value) + 12) << shift;
    updateSetting(mask, bits);
}

void setInputGain(int db) {
    if (db < GraphicEq::MIN_INPUT_GAIN_DB || db > GraphicEq::MAX_INPUT_GAIN_DB) return;
    updateSetting(~GraphicEq::BAND_MASK, GraphicEq::withInputGain(0, db));
}

void flat() { updateSetting(GraphicEq::BAND_MASK, GraphicEq::FLAT); }

void setLegacyTone(int bass, int middle, int treble) {
    const int8_t gains[BANDS] = {
        AudioSignal::clampTone(bass), AudioSignal::clampTone(bass), AudioSignal::clampTone(bass),
        AudioSignal::clampTone(middle), AudioSignal::clampTone(middle), AudioSignal::clampTone(middle),
        AudioSignal::clampTone(treble), AudioSignal::clampTone(treble), AudioSignal::clampTone(treble)
    };
    updateSetting(GraphicEq::BAND_MASK, GraphicEq::pack(gains));
}

void loop() {
    const unsigned index = activeProfile();
    const uint64_t value = readProfile(index).settings;
    const uint32_t now = millis();
    if (index != appliedProfile) {
        appliedProfile = index;
        notify.store(true);
    }
    if (value != applied) {
#if I2S_DOUT!=255 || I2S_INTERNAL
        player.setGraphicEq(value);
#endif
        applied = value;
    }
#if I2S_DOUT!=255 || I2S_INTERNAL
    const int reduction = player.eqAutoReductionDb();
    if (reduction != reportedReduction) {
        reportedReduction = reduction;
        notify.store(true);
    }
#endif
    if (uint32_t(now - notifiedAt) >= 100 && notify.exchange(false)) {
        netserver.requestOnChange(EQUALIZER, 0);
        notifiedAt = now;
    }
    // One small NVS write after editing settles, never one write per slider event.
    if (uint32_t(now - saveAttemptAt) >= 1000 && !prefsBusy.test_and_set()) {
        saveAttemptAt = now;
        for (unsigned i = 0; i < 2; ++i) {
            const Profile profile = readProfile(i);
            if (profile.settings == saved[i] || uint32_t(millis() - profile.changedAt) < 3000) continue;
            Preferences prefs;
            if (prefs.begin("le-eq7", false)) {
                if (prefs.putULong64(profileKeys[i], profile.settings) == sizeof(profile.settings))
                    saved[i] = profile.settings;
                prefs.end();
            }
        }
        prefsBusy.clear();
    }
}

void clearSaved() {
    // Only the explicit full-reset path waits; ordinary audio-loop saves never wait.
    while (prefsBusy.test_and_set()) vTaskDelay(1);
    portENTER_CRITICAL(&settingsMux);
    for (auto& profile : requested) profile = Profile{};
    portEXIT_CRITICAL(&settingsMux);
    notify.store(true);
    Preferences prefs;
    if (prefs.begin("le-eq7", false)) {
        if (prefs.clear()) saved[0] = saved[1] = GraphicEq::FLAT;
        prefs.end();
    }
    prefsBusy.clear();
}
}
