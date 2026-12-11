// runtime/simd.h sv_tbl (TBL/TBX) against the byte loop it replaces: for 1-4 table registers, TBL and TBX, the 8- and
// 16-byte forms, every index byte value in every lane position, with random tables, destinations and other index
// bytes, and with register numbers that wrap past V31 or alias the destination. Built and run by tests/tbl_check.py,
// also with RT_VLOCALS (registers split between the local array and the Cpu). Prints the first mismatches and exits
// 1 on any.
#include <stdio.h>
#include <string.h>

#include "simd.h"

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint64_t next(void) {
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return rng;
}

// The byte loop sv_tbl had before the PSHUFB form, on a plain register file.
static void ref_tbl(u128 *v, int Q, int len, int tbx, int d, int n, int m) {
    uint8_t tab[64], idx[16], o[16], r[16] = {0};
    for (int i = 0; i <= len; i++) memcpy(tab + 16 * i, &v[(n + i) & 31], 16);
    memcpy(idx, &v[m], 16);
    memcpy(o, &v[d], 16);
    for (int i = 0; i < 8 << Q; i++) {
        unsigned k = idx[i];
        r[i] = k < 16u * (len + 1) ? tab[k] : tbx ? o[i] : 0;
    }
    memcpy(&v[d], r, 16);
}

#ifdef RT_VLOCALS
// A function's view under gen.py --v-locals: the registers in VMASK live in vr, the rest in c->v.
static void run_tbl(Cpu *c, unsigned VMASK, int Q, int len, int tbx, int d, int n, int m) {
    u128 vr[32];
    unsigned vd_ = 0, *vdp = &vd_;
    for (int i = 0; i < 32; i++) {
        vr[i] = VMASK >> i & 1 ? c->v[i] : 0;
        if (VMASK >> i & 1) c->v[i] = ~(u128)0;   // stale copy: a read through the wrong side shows
    }
    sv_tbl(c, Q, len, tbx, d, n, m);
    for (int i = 0; i < 32; i++)
        if (VMASK >> i & 1) c->v[i] = vr[i];
}
#else
static void run_tbl(Cpu *c, unsigned mask, int Q, int len, int tbx, int d, int n, int m) {
    (void)mask;
    sv_tbl(c, Q, len, tbx, d, n, m);
}
#endif

static int fails;
static long cases;

static void one(int Q, int len, int tbx, int d, int n, int m, int lane, int val) {
    static Cpu c;
    u128 want[32];
    for (int i = 0; i < 32; i++) c.v[i] = (u128)next() << 64 | next();
    uint8_t *ix = (uint8_t *)&c.v[m];
    for (int i = 0; i < 16; i++) {   // other lanes: a mix of in-range and out-of-range indices
        uint64_t x = next();
        ix[i] = (uint8_t)(x & 1 ? x >> 8 & (16 * (len + 1) - 1) : x >> 8);
    }
    ix[lane] = (uint8_t)val;
    memcpy(want, c.v, sizeof want);
    ref_tbl(want, Q, len, tbx, d, n, m);
    unsigned mask = (unsigned)next();
    run_tbl(&c, mask, Q, len, tbx, d, n, m);
    cases++;
    if (memcmp(want, c.v, sizeof want) && fails++ < 20) {
        uint64_t *g = (uint64_t *)&c.v[d], *w = (uint64_t *)&want[d];
        printf("Q %d len %d tbx %d d %d n %d m %d lane %d idx %02x mask %08x: got %016llx%016llx want %016llx%016llx\n",
               Q, len, tbx, d, n, m, lane, val, mask, (unsigned long long)g[1], (unsigned long long)g[0],
               (unsigned long long)w[1], (unsigned long long)w[0]);
    }
}

int main(void) {
    // register triples (d, n, m): distinct; n wrapping past V31; d aliasing the index; d aliasing a table register
    static const int REGS[][3] = {{0, 1, 5}, {2, 30, 7}, {31, 29, 31}, {4, 3, 9}, {6, 6, 6}};
    for (int Q = 0; Q < 2; Q++)
        for (int len = 0; len < 4; len++)
            for (int tbx = 0; tbx < 2; tbx++)
                for (unsigned r = 0; r < sizeof REGS / sizeof REGS[0]; r++)
                    for (int lane = 0; lane < 16; lane++)
                        for (int val = 0; val < 256; val++)
                            one(Q, len, tbx, REGS[r][0], REGS[r][1], REGS[r][2], lane, val);
    printf("%ld cases, %d mismatches\n", cases, fails);
    return fails != 0;
}
