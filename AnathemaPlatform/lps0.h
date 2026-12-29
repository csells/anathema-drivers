#pragma once
#include <stddef.h>
#include <stdint.h>

namespace LowPower {
// The P1 power engine returns a single constraint for all modes (0xff).
// Keep the optional function field verbatim, separate from device power.
static inline const char *target(uint64_t group, uint64_t mode, uint64_t state,
                                 bool hasFunction, uint64_t function) {
    if (group || mode != 0xff) return nullptr;
    if (hasFunction) return !state && function == 0x81 ? "D0/0x81" : nullptr;
    return state == 0 ? "D0" : state == 2 ? "D2" : state == 3 ? "D3" : nullptr;
}

static inline bool devicePath(const char *path, size_t n) {
    if (!path || n < 6 || n > 64 || __builtin_memcmp(path, "\\_SB.", 5)) return false;
    size_t segment = 0;
    for (size_t i = 5; i < n; ++i) {
        char c = path[i];
        if (c == '.') {
            if (!segment) return false;
            segment = 0;
        } else {
            if (c != '_' && !(c >= 'A' && c <= 'Z') && !(segment && c >= '0' && c <= '9')) return false;
            if (++segment > 4) return false;
        }
    }
    return segment != 0;
}
}
