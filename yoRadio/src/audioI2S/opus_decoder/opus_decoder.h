#pragma once
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>
#include "opus_memory.h"
namespace LEOpus {
enum { OPUS_ERR=-1 };
// Packet memory remains owned by the shared Ogg reader until pcmPending is false.
int packetHeader(const uint8_t* data,size_t size);
int beginPacket(uint8_t* data,size_t size);
int readPcm(int16_t* output,size_t capacityFrames);
bool pcmPending();
void resetPacketDecoder();
uint8_t channels();
uint16_t preSkip();
uint32_t packetFrames();
// Fixed stack logging; no heap allocation in an error path.
#define OPUS_ERROR(fmt, ...) log_e(fmt, ##__VA_ARGS__)
#define OPUS_WARN(fmt, ...) log_w(fmt, ##__VA_ARGS__)
}
