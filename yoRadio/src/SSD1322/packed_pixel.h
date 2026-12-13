#pragma once
#include <stdint.h>

// Two grayscale pixels share one byte: even x in high nibble, odd x in low.
constexpr uint8_t ssd1322PackedPixel(uint8_t current,unsigned x,uint16_t color) {
    return uint8_t((current & ((x&1)?0xf0:0x0f)) |
                   ((color&0x0f) << ((x&1)?0:4)));
}
