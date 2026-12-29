#include <initializer_list>
#include "lpit.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void checksum(uint8_t *p, size_t n) {
    p[9] = 0;
    uint8_t sum = 0;
    for (size_t i = 0; i < n; ++i) sum += p[i];
    p[9] = -sum;
}
int main(int argc, char **argv) {
    LowPower::Counter out;
    uint8_t data[36 + 2 * 56] = {'L','P','I','T',sizeof(data)};
    uint8_t *cpu = data + 36, *sys = cpu + 56;
    cpu[4] = sys[4] = 56;
    cpu[36] = 0x7f;
    cpu[37] = 64;
    sys[37] = 32;
    sys[39] = 3;
    sys[43] = 0xfe;
    sys[48] = 0x40; sys[49] = 0x42; sys[50] = 0xf;
    checksum(data, sizeof(data));
    assert(LowPower::counter(data, sizeof(data), out));
    assert(out.hz == 1000000 && out.address == 0xfe000000);
    assert(!LowPower::supported(data, sizeof(data), out));
    memcpy(data + 10, "LENOVOTP-N48  ", 14);
    assert(!LowPower::supported(data, sizeof(data), out));
    assert(LowPower::supported(data, sizeof(data), {0xfe00193c, 8197}));
    assert(!LowPower::supported(data, sizeof(data), {0xfe00193c, 8198}));
    assert(!LowPower::supported(data, sizeof(data), {0xfe001940, 8197}));
    checksum(data, sizeof(data));
    data[9]++;
    assert(!LowPower::counter(data, sizeof(data), out));
    checksum(data, sizeof(data));
    for (size_t n = 0; n < sizeof(data); ++n) assert(!LowPower::counter(data, n, out));
    for (unsigned i : {4u, 12u, 36u, 37u, 38u, 39u, 40u}) {
        sys[i] ^= 1;
        checksum(data, sizeof(data));
        assert(!LowPower::counter(data, sizeof(data), out) && !out.address);
        sys[i] ^= 1;
    }
    sys[4] = 0;
    checksum(data, sizeof(data));
    assert(!LowPower::counter(data, sizeof(data), out));
    sys[4] = 56;
    memset(sys+48,0,8);
    checksum(data, sizeof(data));
    assert(!LowPower::counter(data, sizeof(data), out));
    puts("LPIT bounds, type and counter validation passed");
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb"); assert(f);
        uint8_t b[4096];
        size_t n = fread(b,1,sizeof(b),f);
        fclose(f);
        assert(LowPower::counter(b,n,out));
        assert(LowPower::supported(b, n, out));
        printf("system counter %llu Hz\n",(unsigned long long)out.hz);
    }
}
