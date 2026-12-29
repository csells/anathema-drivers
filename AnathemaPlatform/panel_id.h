#pragma once
#include <stdint.h>
#include <stddef.h>

// The P1 Gen 7's 3840 x 2400 internal panel on eDP A. Use only the model
// bytes and physical size. Never store the serial number or the full EDID.
static inline bool p1InternalPanel(unsigned index, const uint8_t *edid, size_t bytes) {
    if (index != 0 || !edid || bytes != 128) return false;
    const uint8_t model[] = {0,255,255,255,255,255,255,0, 0x4c,0x83,0x65,0x41};
    if (__builtin_memcmp(edid, model, sizeof(model)) || edid[21] != 34 || edid[22] != 22) return false;
    uint8_t checksum = 0;
    for (size_t i = 0; i < bytes; ++i) checksum += edid[i];
    return !checksum;
}
