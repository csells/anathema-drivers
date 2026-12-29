/* TAS2781, Texas Instruments' speaker amplifier with a signal processor in it, two of them on an I2C bus. The processor's
 * program, the limits that protect the speakers and the settings for one model of laptop come in two files from the laptop's
 * maker by way of linux-firmware:
 *   TIAS2781RCA2.bin  "profiles": what to write to start and to stop playing
 *   TAS2XXX2234.bin   the program and the speakers' configuration, by the ACPI _SUB (here 17AA2234)
 * Both are lists of register writes. The layout of the files is known from Linux only (sound/soc/codecs/tas2781-fmwlib.c, by
 * TI); that is all that was taken, this code is ours.
 * Nothing is sent to an amplifier before both files have been gone through from end to end: tas_check().
 * No kernel dependencies: test.cpp. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

enum { kTasAmps = 2, kTasPage = 0x00, kTasBook = 0x7f, kTasReset = 0x01 };

struct TasBus {
    bool (*write)(void *, uint8_t address, const uint8_t *data, size_t n);      /* the register, then what goes there */
    bool (*read)(void *, uint8_t address, uint8_t reg, uint8_t *value);
    void (*sleep)(void *, uint32_t ms);
    void *ctx;
};
struct Tas {
    TasBus bus;
    uint8_t address[kTasAmps];
    int book[kTasAmps], page[kTasAmps];     /* selected; -1: not known */
    const uint8_t *rca, *dsp;
    size_t rcaSize, dspSize;
    bool dry;                               /* only check */
};
struct TasSpan { const uint8_t *p; size_t n; uint32_t count; };

static inline uint16_t tas16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t tas32(const uint8_t *p) { return (uint32_t)tas16(p) << 16 | tas16(p + 2); }

static inline bool tas_raw(Tas *t, int amp, uint8_t reg, uint8_t v) {
    const uint8_t w[2] = {reg, v};
    return t->bus.write(t->bus.ctx, t->address[amp], w, 2);
}
/* 256 books of 256 pages of 128 registers. Register 0 of every page selects the page, 7f of a book's page 0 the book */
static inline bool tas_select(Tas *t, int amp, uint8_t book, uint8_t page) {
    if (t->book[amp] != book) {
        t->book[amp] = t->page[amp] = -1;
        if (!tas_raw(t, amp, kTasPage, 0) || !tas_raw(t, amp, kTasBook, book)) return false;
        t->book[amp] = book;
        t->page[amp] = 0;
    }
    if (t->page[amp] != page) {
        t->page[amp] = -1;
        if (!tas_raw(t, amp, kTasPage, page)) return false;
        t->page[amp] = page;
    }
    return true;
}
/* where: book, page, register */
static inline bool tas_write(Tas *t, int amp, const uint8_t where[3], const uint8_t *data, size_t n) {
    uint8_t w[129];
    if (!n || where[2] + n > 128) return false;
    if (t->dry) return true;
    if (!tas_select(t, amp, where[0], where[1])) return false;
    w[0] = where[2];
    memcpy(w + 1, data, n);
    const bool ok = t->bus.write(t->bus.ctx, t->address[amp], w, n + 1);
    /* a reset, or a write to the selectors themselves: they have to be set anew */
    const bool page0 = !where[0] && !where[1];
    if (!ok || !where[2] || (!where[1] && where[2] + n > kTasBook) || (page0 && where[2] <= kTasReset && where[2] + n > kTasReset))
        t->book[amp] = t->page[amp] = -1;
    return ok;
}

/* a block of `count` commands for one amplifier */
static inline bool tas_block(Tas *t, int amp, TasSpan b) {
    size_t at = 0;
    for (uint32_t k = 0; k < b.count; k++) {
        if (b.n - at < 4) return false;
        const uint8_t *c = b.p + at;
        const size_t left = b.n - at - 4, len = tas16(c + 2);
        switch (c[1]) {
        case 1:                                             /* single registers: book, page, register, value */
            if (len * 4 > left) return false;
            for (size_t i = 0; i < len; i++) if (!tas_write(t, amp, c + 4 + 4 * i, c + 7 + 4 * i, 1)) return false;
            at += 4 + 4 * len;
            break;
        case 2:                                             /* a run: book, page, register, 0, and len bytes */
            if (len + 4 > left || !tas_write(t, amp, c + 4, c + 8, len)) return false;
            at += 8 + len;
            break;
        case 3:                                             /* a pause, in ms */
            if (len > 1000) return false;
            if (!t->dry) t->bus.sleep(t->bus.ctx, (uint32_t)len);
            at += 4;
            break;
        case 4: {                                           /* some bits: mask, then book, page, register, value */
            if (left < 4) return false;
            uint8_t v = 0;
            if (!t->dry && (!tas_select(t, amp, c[4], c[5]) || !t->bus.read(t->bus.ctx, t->address[amp], c[6], &v))) return false;
            v = (uint8_t)((v & ~c[3]) | (c[7] & c[3]));
            if (!tas_write(t, amp, c + 4, &v, 1)) return false;
            at += 8;
            break;
        }
        default: return false;
        }
    }
    return at == b.n;
}
/* for amplifier `which`, counted from 1; 0: for all */
static inline bool tas_blocks(Tas *t, unsigned which, TasSpan b) {
    if (which > kTasAmps) return false;
    for (int amp = 0; amp < kTasAmps; amp++) if ((!which || which == amp + 1u) && !tas_block(t, amp, b)) return false;
    return true;
}

// ---------------------------------------------------------------- profiles

enum { kTasStop = 3, kTasStart = 4 };           /* the kinds of blocks: before the power goes down, before it comes up */

/* runs one kind of block of the first profile. False too if the file is not in order or has none for one of them */
static inline bool tas_profile(Tas *t, uint8_t kind) {
    enum { kHead = 0x24, kSizes = 64, kName = 64 };
    const uint8_t *f = t->rca;
    const size_t start = kHead + 4 * kSizes;
    if (t->rcaSize < start || tas32(f) != t->rcaSize || tas32(f + 8) < 0x105 || f[0x17] != kTasAmps) return false;
    const size_t n = tas32(f + kHead);
    if (!tas32(f + 0x20) || n < kName + 4 || n > t->rcaSize - start) return false;
    const uint8_t *p = f + start + kName, *end = f + start + n;
    unsigned done = 0;
    uint32_t blocks = tas32(p);
    p += 4;
    for (; blocks; blocks--) {
        if (end - p < 12) return false;
        const uint32_t size = tas32(p + 4);
        const TasSpan b = {p + 12, size, tas32(p + 8)};
        if (size > (size_t)(end - p) - 12) return false;
        if (p[1] == kind) {
            if (!tas_blocks(t, p[0], b)) return false;
            done |= p[0] ? 1u << (p[0] - 1) : (1u << kTasAmps) - 1;
        }
        p += 12 + size;
    }
    return p == end && done == (1u << kTasAmps) - 1;
}

// ---------------------------------------------------------------- the program and the configuration

/* which amplifier a block of the file is for; -1: no such kind */
static inline int tas_target(uint32_t kind) {
    if (kind == 1) return 0;
    if (kind >= 0x02 && kind <= 0x05) return (int)kind - 0x01;      /* program */
    if (kind >= 0x12 && kind <= 0x15) return (int)kind - 0x11;      /* coefficients */
    if (kind >= 0x22 && kind <= 0x25) return (int)kind - 0x21;      /* before them */
    if (kind >= 0x41 && kind <= 0x44) return (int)kind - 0x40;      /* before and after the processor's reset */
    if (kind >= 0x45 && kind <= 0x48) return (int)kind - 0x44;
    return -1;
}
/* the blocks at *at, run if wanted; *at goes behind them */
static inline bool tas_data(Tas *t, size_t *at, bool wanted) {
    if (*at > t->dspSize || t->dspSize - *at < 4) return false;
    uint32_t blocks = tas32(t->dsp + *at);
    for (*at += 4; blocks; blocks--) {
        if (t->dspSize - *at < 16) return false;
        const uint8_t *b = t->dsp + *at;
        const int target = tas_target(tas32(b));
        const uint32_t size = tas32(b + 8);
        *at += 16;
        if (target < 0 || target > kTasAmps || size > t->dspSize - *at) return false;
        if (wanted && !tas_blocks(t, (unsigned)target, {t->dsp + *at, size, tas32(b + 12)})) return false;
        *at += size;
    }
    return true;
}
static inline bool tas_calibration(const uint8_t name[64]) {
    for (int i = 0; i + 5 <= 64; i++) if (!memcmp(name + i, "calib", 5)) return true;
    return false;
}
/* the first program and the first configuration that is not for measuring the speakers */
static inline bool tas_load(Tas *t) {
    enum { kDevice = 0x5c, kPrograms = 0x60, kConfigs = 0x78, kStart = 0xa4, kTwoTas2781 = 11 };
    const uint8_t *f = t->dsp;
    if (t->dspSize < kStart || memcmp(f, "5552", 4) || tas32(f + 4) != t->dspSize || tas32(f + 12) < 0x16d00) return false;
    const uint32_t programs = tas32(f + kPrograms), configs = tas32(f + kConfigs);
    if (tas32(f + kDevice) != kTwoTas2781 || !programs || programs > 5 || !configs || configs > 10) return false;
    size_t at = kStart;
    bool loaded = false;
    for (uint32_t i = 0; i < programs; i++) {
        if (t->dspSize - at < 72) return false;
        at += 72;
        if (!tas_data(t, &at, !i)) return false;
    }
    for (uint32_t i = 0; i < configs; i++) {
        if (t->dspSize - at < 80) return false;
        const bool wanted = !loaded && !tas_calibration(f + at);
        at += 80;
        if (!tas_data(t, &at, wanted)) return false;
        loaded |= wanted;
    }
    return loaded;
}

// ---------------------------------------------------------------- what the driver does

static inline void tas_forget(Tas *t) { for (int a = 0; a < kTasAmps; a++) t->book[a] = t->page[a] = -1; }

/* are both files in order, all of what would be sent included? Sends nothing */
static inline bool tas_check(Tas *t) {
    t->dry = true;
    const bool ok = tas_load(t) && tas_profile(t, kTasStart) && tas_profile(t, kTasStop);
    t->dry = false;
    return ok;
}
/* after a reset an amplifier is off, and stays so until tas_start */
static inline bool tas_reset(Tas *t) {
    static const uint8_t where[3] = {0, 0, kTasReset}, one = 1;
    bool ok = true;
    tas_forget(t);
    for (int amp = 0; amp < kTasAmps; amp++) ok &= tas_write(t, amp, where, &one, 1);
    t->bus.sleep(t->bus.ctx, 2);
    return ok;
}
static inline bool tas_set_up(Tas *t) {
    if (tas_reset(t) && tas_load(t)) return true;
    tas_reset(t);
    return false;
}
/* on or off. One that did not follow is reset, which is off */
static inline bool tas_play(Tas *t, bool on) {
    if (tas_profile(t, on ? kTasStart : kTasStop)) return true;
    tas_reset(t);
    return false;
}

/* 17AA2234 -> TAS2XXX2234.bin */
static inline bool tas_file(const char *sub, char out[16]) {
    if (strlen(sub) != 8) return false;
    memcpy(out, "TAS2XXX", 7);
    for (int i = 0; i < 4; i++) {
        char c = sub[4 + i];
        if (c >= 'a' && c <= 'f') c = (char)(c - 32);
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
        out[7 + i] = c;
    }
    memcpy(out + 11, ".bin", 5);
    return true;
}
/* the addresses of the I2cSerialBus descriptors in a _CRS, but for the one all amplifiers listen to. Returns how many */
static inline int tas_addresses(const uint8_t *crs, size_t len, uint8_t *out, int most) {
    enum { kAll = 0x40 };
    int n = 0;
    for (size_t i = 0; i < len;) {
        const uint8_t tag = crs[i];
        if ((tag & 0x80) && i + 3 > len) break;
        const size_t size = tag & 0x80 ? 3 + (size_t)(crs[i + 1] | crs[i + 2] << 8) : 1 + (size_t)(tag & 7);
        if (i + size > len || (tag >> 3) == 0x0f) break;
        if (tag == 0x8e && size >= 18 && crs[i + 5] == 1 && !(crs[i + 7] & 1)) {
            const unsigned address = crs[i + 16] | (unsigned)crs[i + 17] << 8;
            if (address && address < 0x80 && address != kAll) { if (n < most) out[n] = (uint8_t)address; n++; }
        }
        i += size;
    }
    return n;
}
