#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <esp_heap_caps.h>

// Incremental Ogg packet reader supporting sequential FLAC, Vorbis and Opus logical streams.
// Audio owns this object
// in PSRAM only while an Ogg stream is open. Pages may exceed the input window;
// only one bounded packet is assembled, including across continued pages.
struct OggFlacPacketReader {
    // Include FLAC framing overhead for a 4096-frame verbatim stereo block.
    // The existing 16 KB input window is unchanged; feed() spans windows.
    static constexpr size_t CAPACITY = 16384 + 64;
    uint8_t packetStorage[CAPACITY];
    uint8_t* packet = packetStorage;
    size_t packetCapacity = CAPACITY;
    ~OggFlacPacketReader() { if(packet != packetStorage) heap_caps_free(packet); }
    uint8_t header[282]; // 27-byte header plus at most 255 lacing values.
    size_t packetSize = 0, packetOffset = 0;
    uint32_t packetSamples = 0, packetDecodeUs = 0, serial = 0;
    uint16_t headerUsed = 0, headerNeeded = 27;
    uint16_t segment = 0, segments = 0, segmentLeft = 0, headersLeft = 0;
    bool inPage = false, haveSerial = false, ready = false;
    bool mappingSeen = false, headersCounted = false, packetStarted = false;
    bool streamEnded = false, readingHeaders = true;
    bool songTitleSeen = false; // Metadata state only; packet/audio capacities unchanged.
    uint64_t opusOutputFrames = 0;
    uint32_t chains = 0;
    uint8_t consecutiveSyncErrors = 0;
    uint32_t httpSize = 0;
    uint8_t httpState = 0, httpDigits = 0; // 0=size line, 1=body, 2/3=body CR/LF.
    bool httpExtension = false, httpCR = false, playbackNotified = false;
    const char* error = nullptr;

    void release() {
        ready = false;
        packetSize = packetOffset = packetSamples = 0;
        packetDecodeUs = 0;
        packetStarted = false;
        if(packet != packetStorage) {
            heap_caps_free(packet); packet = packetStorage; packetCapacity = CAPACITY;
        }
    }

    size_t feed(const uint8_t* input, size_t length) {
        size_t used = 0;
        while (!ready && !error) {
            if (!inPage) {
                if (used == length) break;
                size_t count = headerNeeded - headerUsed;
                if (count > length - used) count = length - used;
                memcpy(header + headerUsed, input + used, count);
                headerUsed += count;
                used += count;
                if (headerUsed < headerNeeded) break;
                if (headerNeeded == 27) {
                    if (memcmp(header, "OggS", 4) || header[4] != 0 || (header[5] & ~7)) {
                        error = "Invalid Ogg page header";
                        break;
                    }
                    headerNeeded = 27 + header[26];
                    if (headerUsed < headerNeeded) continue;
                }
                const uint32_t pageSerial = uint32_t(header[14]) |
                    (uint32_t(header[15]) << 8) | (uint32_t(header[16]) << 16) |
                    (uint32_t(header[17]) << 24);
                if (!haveSerial) {
                    if (!(header[5] & 2)) { error = "Ogg identification page missing"; break; }
                    serial = pageSerial;
                    haveSerial = true;
                } else if (serial != pageSerial || (header[5] & 2)) {
                    // Chaining is EOS followed by a fresh BOS, not interleaved
                    // pages. Keep HTTP framing and unread network data intact.
                    if (!streamEnded || pageSerial == serial ||
                        !(header[5] & 2) || (header[5] & 1) || packetSize ||
                        header[18] || header[19] || header[20] || header[21]) {
                        error = streamEnded ? "Invalid Ogg chained-stream start" :
                            "Ogg stream changed before end-of-stream (multiplex/restart)";
                        break;
                    }
                    serial = pageSerial;
                    streamEnded = false;
                    mappingSeen = headersCounted = false;
                    headersLeft = 0;
                    readingHeaders = true;
                    ++chains;
                } else if (streamEnded) {
                    error = "Ogg page follows end-of-stream without a new stream";
                    break;
                }
                // Header pages cached by radio servers can precede live audio
                // with a sequence-number jump. Do not require consecutive IDs.
                if (bool(header[5] & 1) != (packetSize != 0)) {
                    error = "Ogg packet continuation mismatch";
                    break;
                }
                segments = header[26];
                segment = 0;
                segmentLeft = segments ? header[27] : 0;
                inPage = true;
            }
            if (segment == segments) {
                if (header[5] & 4) {
                    if (packetSize) { error = "Incomplete packet at Ogg end-of-stream"; break; }
                    streamEnded = true;
                }
                inPage = false;
                headerUsed = 0;
                headerNeeded = 27;
                continue;
            }
            size_t count = segmentLeft;
            if (count > length - used) count = length - used;
            if (packetSize + count > packetCapacity) {
                // Grow only for a large Vorbis setup/comment packet, in PSRAM.
                // The normal FLAC/Vorbis packet keeps the existing 16 KB storage.
                const size_t required = packetSize + count;
                if(required > 65535) { error = "Ogg packet exceeds 65535-byte limit"; break; }
                const size_t capacity = required > 61440 ? 65535 : (required + 4095) & ~size_t(4095);
                auto* expanded = static_cast<uint8_t*>(heap_caps_malloc(capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
                if(!expanded) { error = "Ogg packet PSRAM allocation failed"; break; }
                memcpy(expanded, packet, packetSize);
                if(packet != packetStorage) heap_caps_free(packet);
                packet = expanded; packetCapacity = capacity;
            }
            if (count) {
                memcpy(packet + packetSize, input + used, count);
                packetSize += count;
                used += count;
                segmentLeft -= count;
            }
            if (!segmentLeft) {
                const bool complete = header[27 + segment] < 255;
                ++segment;
                segmentLeft = segment < segments ? header[27 + segment] : 0;
                if (complete) ready = true;
            } else if (used == length) break;
        }
        return used;
    }
};
