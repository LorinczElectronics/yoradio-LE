#ifndef LE_EQUALIZER_H
#define LE_EQUALIZER_H
#include <stdint.h>
namespace Equalizer {
constexpr unsigned BANDS = 9;
void begin();
void loop();
void setBand(unsigned band, int value);
void setInputGain(int db);
void flat();
int getGains(int8_t gains[BANDS], bool effective = true);
void setLegacyTone(int bass, int middle, int treble);
void clearSaved();
}
#endif
