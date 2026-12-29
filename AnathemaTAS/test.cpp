// host test for tas.h: clang++ -std=gnu++17 -o /tmp/t test.cpp && /tmp/t [TIAS2781RCA2.bin TAS2XXX2234.bin]
// TI's files are not in the repository: the test makes small ones of its own, and takes the real ones as arguments
#include "tas.h"
#include <assert.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;
static void be(Bytes &b, uint32_t v, int n = 4) { while (n--) b.push_back((uint8_t)(v >> (8 * n))); }
static void put(Bytes &b, const Bytes &a) { b.insert(b.end(), a.begin(), a.end()); }
static void text(Bytes &b, std::string s, size_t n) { s.resize(n); b.insert(b.end(), s.begin(), s.end()); }
static void set(Bytes &b, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) b[at + i] = (uint8_t)(v >> (24 - 8 * i)); }

/* an amplifier: registers behind books and pages, a run goes on inside its page */
struct Amp {
    std::map<uint32_t, uint8_t> reg;
    int book = 3, page = 7;                             // whatever another system left
    int writes = 0, resets = 0;
    void put(uint8_t r, uint8_t v) {
        writes++;
        if (r == 0) { page = v; return; }
        if (r == 0x7f && !page) { book = v; return; }
        if (!book && !page && r == 1 && (v & 1)) { reg.clear(); resets++; reg[2] = 2; book = page = 0; return; }
        reg[(uint32_t)(book << 16 | page << 8 | r)] = v;
    }
    int get(int b, int p, int r) { auto i = reg.find((uint32_t)(b << 16 | p << 8 | r)); return i == reg.end() ? -1 : i->second; }
};
struct World { std::map<uint8_t, Amp> amp; int budget = 1 << 30; uint32_t slept = 0; };
static bool wr(void *c, uint8_t a, const uint8_t *d, size_t n) {
    World *w = (World *)c;
    assert(w->amp.count(a) && n >= 2);
    if (w->budget-- <= 0) return false;
    for (size_t i = 1; i < n; i++) w->amp[a].put((uint8_t)(d[0] + i - 1), d[i]);
    return true;
}
static bool rd(void *c, uint8_t a, uint8_t r, uint8_t *v) {
    Amp &m = ((World *)c)->amp[a];
    int g = m.get(m.book, m.page, r);
    *v = g < 0 ? 0 : (uint8_t)g;
    return true;
}
static void zz(void *c, uint32_t ms) { ((World *)c)->slept += ms; }

static Bytes single(std::vector<std::vector<uint8_t>> w) { Bytes b = {0, 1}; be(b, (uint32_t)w.size(), 2); for (auto &x : w) put(b, x); return b; }
static Bytes run(uint8_t bk, uint8_t pg, uint8_t r, Bytes d) { Bytes b = {0, 2}; be(b, (uint32_t)d.size(), 2); put(b, {bk, pg, r, 0}); put(b, d); return b; }

static Bytes profiles() {
    Bytes p;
    text(p, "dsp-mode", 64);
    be(p, 4);
    for (uint8_t dev = 1; dev <= 2; dev++) {
        const Bytes on = single({{0, 0, 0x5c, 0xd9}, {0, 0, 2, 0}}), off = single({{0, 0, 2, 2}});
        put(p, {dev, 4, 1, 7}); be(p, (uint32_t)on.size()); be(p, 1); put(p, on);
        put(p, {dev, 3, 1, 0xe}); be(p, (uint32_t)off.size()); be(p, 1); put(p, off);
    }
    Bytes f(0x24 + 256);
    set(f, 8, 0x105); f[0x17] = 2; set(f, 0x20, 1); set(f, 0x24, (uint32_t)p.size());
    put(f, p);
    set(f, 0, (uint32_t)f.size());
    return f;
}
static void block(Bytes &f, uint32_t kind, std::vector<Bytes> cmds) {
    Bytes d;
    for (auto &c : cmds) put(d, c);
    be(f, kind); be(f, 0); be(f, (uint32_t)d.size()); be(f, (uint32_t)cmds.size());
    put(f, d);
}
static Bytes program() {
    Bytes f(0xa4);
    memcpy(f.data(), "5552", 4);
    set(f, 12, 0x16d00); set(f, 0x5c, 11); set(f, 0x60, 1); set(f, 0x78, 2);
    text(f, "Tuning Mode", 72); be(f, 3);
    block(f, 1, {run(0x8c, 1, 8, {1, 2, 3, 4})});
    block(f, 2, {single({{0, 0, 0x10, 0x84}}), {0, 3, 0, 5}});
    block(f, 3, {single({{0, 0, 0x10, 0x85}})});
    text(f, "calibration", 80); be(f, 1);
    block(f, 0x12, {single({{0, 0, 0x3e, 0}})});
    text(f, "music", 80); be(f, 2);
    block(f, 0x12, {single({{0, 0, 0x0a, 0x2a}}), {0, 4, 0, 0x30, 0, 0, 0x0a, 0x15}});
    block(f, 0x13, {single({{0, 0, 0x0a, 0x1a}})});
    set(f, 4, (uint32_t)f.size());
    return f;
}
static Tas over(World &w, const Bytes &rca, const Bytes &dsp) {
    w.amp[0x38]; w.amp[0x3f];
    Tas t = {{wr, rd, zz, &w}, {0x38, 0x3f}, {-1, -1}, {-1, -1}, rca.data(), dsp.data(), rca.size(), dsp.size(), false};
    return t;
}
static int total(World &w) { return w.amp[0x38].writes + w.amp[0x3f].writes; }

int main(int argc, char **argv) {
    const Bytes rca = profiles(), dsp = program();
    World w;
    Tas t = over(w, rca, dsp);
    assert(tas_check(&t) && !total(w) && !w.slept);                          // checking sends nothing
    assert(tas_set_up(&t));
    Amp &a = w.amp[0x38], &b = w.amp[0x3f];
    assert(a.resets == 1 && b.resets == 1 && a.get(0, 0, 2) == 2);             // set up, and still off
    assert(a.get(0x8c, 1, 8) == 1 && b.get(0x8c, 1, 11) == 4);                // the program in both
    assert(a.get(0, 0, 0x10) == 0x84 && b.get(0, 0, 0x10) == 0x85);           // each its own
    assert(a.get(0, 0, 0x0a) == 0x1a && b.get(0, 0, 0x0a) == 0x1a);           // the bits under the mask only
    assert(a.get(0, 0, 0x3e) == -1 && w.slept >= 5);                          // not the measuring configuration
    assert(tas_play(&t, true) && !a.get(0, 0, 2) && !b.get(0, 0, 2));
    assert(tas_play(&t, false) && a.get(0, 0, 2) == 2 && b.get(0, 0, 2) == 2);

    // wherever the bus fails, both amplifiers are off afterwards as soon as it works again
    for (int n = 0; n < 40; n++) {
        World f;
        Tas u = over(f, rca, dsp);
        f.budget = n;
        if (tas_set_up(&u)) { assert(n >= 20); break; }
        f.budget = 1 << 30;
        assert(tas_set_up(&u) && f.amp[0x38].get(0, 0, 2) == 2 && f.amp[0x3f].get(0, 0, 2) == 2);
        f.budget = n % 6;
        tas_play(&u, true);
        f.budget = 1 << 30;
        tas_reset(&u);
        assert(f.amp[0x38].get(0, 0, 2) == 2 && f.amp[0x3f].get(0, 0, 2) == 2);
    }

    // a file cut short is refused, and no changed one makes us read past its end
    for (size_t n = 0; n < rca.size(); n++) { Bytes c(rca.begin(), rca.begin() + n); Tas u = over(w, c, dsp); assert(!tas_check(&u)); }
    for (size_t n = 0; n < dsp.size(); n++) { Bytes c(dsp.begin(), dsp.begin() + n); Tas u = over(w, rca, c); assert(!tas_check(&u)); }
    uint32_t seed = 1;
    const int before = total(w);
    for (int i = 0; i < 300000; i++) {
        Bytes r = rca, d = dsp;
        Bytes &x = i & 1 ? r : d;
        seed = seed * 1664525 + 1013904223;
        x[(seed >> 8) % x.size()] = (uint8_t)(seed >> 24);
        Tas u = over(w, r, d);
        tas_check(&u);
    }
    assert(total(w) == before);

    char name[16];
    assert(tas_file("17AA2234", name) && !strcmp(name, "TAS2XXX2234.bin"));
    assert(tas_file("17aa38cd", name) && !strcmp(name, "TAS2XXX38CD.bin"));
    assert(!tas_file("17AA223", name) && !tas_file("17AA22/4", name));

    // _CRS of a ThinkPad P1 Gen 7: two I2cSerialBus descriptors
    Bytes crs;
    for (uint8_t at : {0x38, 0x3f, 0x40}) put(crs, {0x8e, 0x1e, 0, 2, 0, 1, 2, 0, 0, 1, 6, 0, 0x80, 0x1a, 6, 0, at, 0, '\\', '_', 'S', 'B', '.', 'P', 'C', '0', '0', '.', 'I', '2', 'C', '4', 0});
    put(crs, {0x79, 0});
    uint8_t found[2] = {};
    assert(tas_addresses(crs.data(), crs.size(), found, 2) == 2 && found[0] == 0x38 && found[1] == 0x3f);
    assert(tas_addresses(crs.data(), 20, found, 2) == 0);

    if (argc > 2) {
        Bytes f[2];
        for (int i = 0; i < 2; i++) {
            FILE *h = fopen(argv[1 + i], "rb");
            assert(h);
            for (int c; (c = fgetc(h)) != EOF;) f[i].push_back((uint8_t)c);
            fclose(h);
        }
        World r;
        Tas u = over(r, f[0], f[1]);
        assert(tas_check(&u) && !total(r) && tas_set_up(&u));
        printf("TI's files: %d and %d bytes sent, %u ms of pauses\n", r.amp[0x38].writes, r.amp[0x3f].writes, (unsigned)r.slept);
        assert(r.amp[0x38].get(0, 0, 2) != 0);
        assert(tas_play(&u, true) && r.amp[0x38].get(0, 0, 2) == 0 && r.amp[0x3f].get(0, 0, 2) == 0);
        printf("slots: %02x and %02x\n", (unsigned)r.amp[0x38].get(0, 0, 0x0a), (unsigned)r.amp[0x3f].get(0, 0, 0x0a));
        assert(tas_play(&u, false) && r.amp[0x38].get(0, 0, 2) == 2 && r.amp[0x3f].get(0, 0, 2) == 2);
    }
    puts("tas: ok");
}
