#pragma once
#include <stddef.h>
namespace NeoPixels {
void begin();
void startupTick();
void endStartup();
void loop(bool dimmed = false);
bool setColorHex(const char* color);
void resetColor();
void rotateRing(bool left, bool forward);
void restoreRings();
void keepRing(bool left);
void snapshot(char* output,size_t capacity);
}
