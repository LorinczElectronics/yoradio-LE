#ifndef LE_FLAC_METADATA_H
#define LE_FLAC_METADATA_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace FlacMetadata {
struct Span {
    const uint8_t* data = nullptr;
    size_t size = 0;
};
inline uint32_t little32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint8_t upper(uint8_t c) { return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c; }
inline bool equal(const uint8_t* a, const uint8_t* b, size_t size) {
    for (size_t i = 0; i < size; ++i) if (upper(a[i]) != upper(b[i])) return false;
    return true;
}
inline Span trim(Span value) {
    while (value.size && value.data[0] <= ' ') { ++value.data; --value.size; }
    if (value.size >= 3 && !memcmp(value.data, "\xef\xbb\xbf", 3)) {
        value.data += 3; value.size -= 3;
        while (value.size && value.data[0] <= ' ') { ++value.data; --value.size; }
    }
    while (value.size && value.data[value.size - 1] <= ' ') --value.size;
    return value;
}
inline void append(char* output, size_t capacity, size_t& used, Span value, size_t limit) {
    size_t count = value.size < limit ? value.size : limit;
    if (count > capacity - used - 1) count = capacity - used - 1;
    // At a truncated boundary, exclude any incomplete UTF-8 character.
    if (count < value.size)
        while (count && (value.data[count] & 0xc0) == 0x80) --count;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t c = value.data[i];
        output[used++] = c < ' ' || c == 0x7f ? ' ' : static_cast<char>(c);
    }
    output[used] = '\0';
}

// FLAC metadata type 4 contains Vorbis comments WITHOUT a Vorbis framing byte.
// Parse only complete, bounded blocks; no allocation and no audio-frame work.
inline bool songTitle(const uint8_t* block, size_t size, char* output, size_t capacity) {
    if (!output || !capacity) return false;
    output[0] = '\0';
    if (!block || size < 8) return false;
    const uint32_t vendor = little32(block);
    if (vendor > size - 8) return false;
    size_t offset = 4 + vendor;
    const uint32_t count = little32(block + offset);
    offset += 4;
    if (count > (size - offset) / 4) return false;
    Span title, artist;
    for (uint32_t i = 0; i < count; ++i) {
        if (size - offset < 4) return false;
        const uint32_t length = little32(block + offset);
        offset += 4;
        if (length > size - offset) return false;
        const uint8_t* entry = block + offset;
        const uint8_t* separator = static_cast<const uint8_t*>(memchr(entry, '=', length));
        if (separator) {
            const size_t keySize = separator - entry;
            const Span value = trim({separator + 1, length - keySize - 1});
            if (value.size) {
                if (!title.size && keySize == 5 && equal(entry, reinterpret_cast<const uint8_t*>("TITLE"), 5)) title = value;
                else if (!artist.size && keySize == 6 && equal(entry, reinterpret_cast<const uint8_t*>("ARTIST"), 6)) artist = value;
            }
        }
        offset += length;
    }
    if (offset != size || (!title.size && !artist.size)) return false;
    // Some stations already put "Artist - Song" in TITLE; preserve it verbatim.
    if (title.size >= artist.size && artist.size && equal(title.data, artist.data, artist.size) &&
        (title.size == artist.size ||
         (title.size - artist.size >= 3 && !memcmp(title.data + artist.size, " - ", 3)))) artist = {};
    size_t used = 0;
    if (title.size && artist.size && capacity >= 8) {
        size_t budget = artist.size;
        const size_t available = capacity - 1;
        if (artist.size + title.size + 3 > available && budget > available / 2) budget = available / 2;
        append(output, capacity, used, artist, budget);
        if (used) append(output, capacity, used, {reinterpret_cast<const uint8_t*>(" - "), 3}, 3);
    }
    const Span last = title.size ? title : artist;
    append(output, capacity, used, last, last.size);
    while (used && output[used - 1] == ' ') output[--used] = '\0';
    return used != 0;
}
}
#endif
