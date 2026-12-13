#ifndef LE_VISUALIZER_H
#define LE_VISUALIZER_H
#include <stddef.h>
#include <stdint.h>
namespace Visualizer {
void begin();
void service(); // Main/audio loop only; handles worker lifetime even when playback is stopped.
void process(int16_t* samples, size_t count, uint32_t rate, uint8_t channels);
void reset();
bool setOption(const char* key, bool value);
bool spectrum();
bool segmented();
bool peaks();
}
#endif
