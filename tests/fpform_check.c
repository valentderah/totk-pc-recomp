// The RT_FPFORM forms of runtime/simd_fp.h and simd.h (tools/build_game.py --fpform) against the plain forms, bit for
// bit, under every FPCR.FZ/DN/RMode combination. Built and run by tests/fpform_check.py: this file is compiled three
// times, once per side with FPFORM_SIDE set to plain_ / form_ (the form_ side with -DRT_FPFORM), and once with
// FPFORM_MAIN for the driver; prints the first mismatches and exits 1 on any.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "simd.h"

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)

#define OPS(X) X(FOP_ADD) X(FOP_SUB) X(FOP_MUL) X(FOP_MULX) X(FOP_NMUL) X(FOP_DIV) X(FOP_ABD) X(FOP_SQRT) \
               X(FOP_MADD) X(FOP_RECPS) X(FOP_RSQRTS) X(FOP_MAX) X(FOP_MIN) X(FOP_MAXNM) X(FOP_MINNM)

#ifdef FPFORM_SIDE
#define P(name) CAT(FPFORM_SIDE, name)
#define OPCASE_S(o) case o: return fb_s(op_s(c, o, fv_s(a), fv_s(b), fv_s(d)));
#define OPCASE_D(o) case o: return fb_d(op_d(c, o, fv_d(a), fv_d(b), fv_d(d)));
#define VOPCASE_S(o) case o: r = vop_s(c, o, x, y, z); break;
#define VOPCASE_D(o) case o: r = vop_d(c, o, x, y, z); break;
uint32_t P(op_s)(Cpu *c, int op, uint32_t a, uint32_t b, uint32_t d) {
    switch (op) { OPS(OPCASE_S) }
    return 0;
}
uint64_t P(op_d)(Cpu *c, int op, uint64_t a, uint64_t b, uint64_t d) {
    switch (op) { OPS(OPCASE_D) }
    return 0;
}
void P(vop_s)(Cpu *c, int op, const uint32_t *a, const uint32_t *b, const uint32_t *d, uint32_t *out) {
    vf32 x, y, z, r = {0};
    memcpy(&x, a, 16), memcpy(&y, b, 16), memcpy(&z, d, 16);
    switch (op) { OPS(VOPCASE_S) }
    memcpy(out, &r, 16);
}
void P(vop_d)(Cpu *c, int op, const uint64_t *a, const uint64_t *b, const uint64_t *d, uint64_t *out) {
    vf64 x, y, z, r = {0};
    memcpy(&x, a, 16), memcpy(&y, b, 16), memcpy(&z, d, 16);
    switch (op) { OPS(VOPCASE_D) }
    memcpy(out, &r, 16);
}
// conversions: every (rm, fbits, ib, uns) the lifter emits is a constant at the site, so each is spelled out here
#define TI(T, rm, fb, ib, u) case (rm) * 1000 + (fb) * 10 + ((ib) == 64) * 2 + (u): return toint_##T(c, x, rm, fb, ib, u);
#define TI_RM(T, rm) TI(T, rm, 0, 32, 0) TI(T, rm, 0, 32, 1) TI(T, rm, 0, 64, 0) TI(T, rm, 0, 64, 1) \
                     TI(T, rm, 7, 32, 0) TI(T, rm, 14, 32, 0) TI(T, rm, 31, 32, 1) TI(T, rm, 40, 64, 0) TI(T, rm, 64, 64, 1)
#define TI_ALL(T) TI_RM(T, 0) TI_RM(T, 1) TI_RM(T, 2) TI_RM(T, 3) TI_RM(T, 4)
uint64_t P(toint_s)(Cpu *c, int key, uint32_t a) {
    float x = fv_s(a);
    switch (key) { TI_ALL(s) }
    return 0xdeadull;
}
uint64_t P(toint_d)(Cpu *c, int key, uint64_t a) {
    double x = fv_d(a);
    switch (key) { TI_ALL(d) }
    return 0xdeadull;
}
void P(vtoint_s)(Cpu *c, int fbits, int uns, const uint32_t *a, uint32_t *out) {
    vf32 x;
    vu32 r;
    memcpy(&x, a, 16);
    if (uns) r = vtoint_s(c, x, 3, 0, 1);
    else if (fbits == 14) r = vtoint_s(c, x, 3, 14, 0);
    else r = vtoint_s(c, x, 3, 0, 0);
    memcpy(out, &r, 16);
}
#define FR(rm) case rm: return fb_s(frint_s(c, fv_s(a), rm));
#define FRD(rm) case rm: return fb_d(frint_d(c, fv_d(a), rm));
#define FRV(rm) case rm: r = vfrint_s(c, x, rm); break;
uint32_t P(frint_s)(Cpu *c, int rm, uint32_t a) { switch (rm) { FR(0) FR(1) FR(2) FR(3) FR(4) FR(5) FR(6) } return 0; }
uint64_t P(frint_d)(Cpu *c, int rm, uint64_t a) { switch (rm) { FRD(0) FRD(1) FRD(2) FRD(3) FRD(4) FRD(5) FRD(6) } return 0; }
void P(vfrint_s)(Cpu *c, int rm, const uint32_t *a, uint32_t *out) {
    vf32 x, r = {0};
    memcpy(&x, a, 16);
    switch (rm) { FRV(0) FRV(1) FRV(2) FRV(3) FRV(4) FRV(5) FRV(6) }
    memcpy(out, &r, 16);
}
uint64_t P(fromint_d32)(Cpu *c, int uns, int fbits, uint32_t v) {
    if (uns) return fb_d(fbits ? fromint_d(c, v, 32, 1, 20) : fromint_d(c, v, 32, 1, 0));
    return fb_d(fbits ? fromint_d(c, v, 32, 0, 20) : fromint_d(c, v, 32, 0, 0));
}
uint64_t P(s2d)(Cpu *c, uint32_t a) { return fb_d(simd_s2d(c, fv_s(a))); }
#endif

#ifdef FPFORM_MAIN
#define DECL(side)                                                                                          \
    uint32_t side##op_s(Cpu *, int, uint32_t, uint32_t, uint32_t);                                          \
    uint64_t side##op_d(Cpu *, int, uint64_t, uint64_t, uint64_t);                                          \
    void side##vop_s(Cpu *, int, const uint32_t *, const uint32_t *, const uint32_t *, uint32_t *);        \
    void side##vop_d(Cpu *, int, const uint64_t *, const uint64_t *, const uint64_t *, uint64_t *);        \
    uint64_t side##toint_s(Cpu *, int, uint32_t);                                                           \
    uint64_t side##toint_d(Cpu *, int, uint64_t);                                                           \
    void side##vtoint_s(Cpu *, int, int, const uint32_t *, uint32_t *);                                     \
    uint32_t side##frint_s(Cpu *, int, uint32_t);                                                           \
    uint64_t side##frint_d(Cpu *, int, uint64_t);                                                           \
    void side##vfrint_s(Cpu *, int, const uint32_t *, uint32_t *);                                          \
    uint64_t side##fromint_d32(Cpu *, int, int, uint32_t);                                                  \
    uint64_t side##s2d(Cpu *, uint32_t);
DECL(plain_)
DECL(form_)

// Edge values: zeros, denormals (smallest, largest, middle), the smallest normal and its neighbours, values whose
// products, quotients and sums land next to it, ones, halves, the range ends of the integer conversions, infinities
// and quiet / signalling NaNs with payloads, each with both signs.
static const uint32_t ES[] = {0, 1, 2, 0x00400000, 0x007fffff, 0x00800000, 0x00800001, 0x00ffffff, 0x01000000,
                              0x3f000000, 0x3f800000, 0x3f800001, 0x3f7fffff, 0x3fffffff, 0x40000000, 0x40400000,
                              0x3effffff, 0x3f000001, 0x3fc00000, 0x40200000, 0x1f800000, 0x1f7fffff, 0x20000000,
                              0x1fffffff, 0x20000001, 0x4effffff, 0x4f000000, 0x4f000001, 0x4f7fffff, 0x4f800000,
                              0x5effffff, 0x5f000000, 0x5f800000, 0x7f7fffff, 0x7f000000, 0x7f800000, 0x7fc00000,
                              0x7fc12345, 0x7f800001, 0x7fa00abc, 0x7fffffff, 0x3eaaaaab, 0x5a000000, 0x24000000};
static const uint64_t ED[] = {0, 1, 0x0008000000000000ull, 0x000fffffffffffffull, 0x0010000000000000ull,
                              0x0010000000000001ull, 0x001fffffffffffffull, 0x3fe0000000000000ull, 0x3ff0000000000000ull,
                              0x3ff0000000000001ull, 0x3fefffffffffffffull, 0x4000000000000000ull, 0x1ff0000000000000ull,
                              0x1fefffffffffffffull, 0x2000000000000000ull, 0x41dfffffffc00000ull, 0x41e0000000000000ull,
                              0x41efffffffe00000ull, 0x41f0000000000000ull, 0x43dfffffffffffffull, 0x43e0000000000000ull,
                              0x43f0000000000000ull, 0x7fefffffffffffffull, 0x7ff0000000000000ull, 0x7ff8000000000000ull,
                              0x7ff8000000012345ull, 0x7ff0000000000001ull, 0x7ff4000000000abcull, 0x36a0000000000000ull,
                              0x3fd5555555555555ull, 0xc1e0000000000000ull};
#define NES (sizeof ES / sizeof ES[0])
#define NED (sizeof ED / sizeof ED[0])

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint64_t next(void) {
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return rng;
}
// Random values: an edge value, a random bit pattern, or a value in the binades next to the smallest normal (where
// FZ tininess and rounding to the smallest normal happen), each with a random sign.
static uint32_t rs(void) {
    uint64_t r = next();
    uint32_t s = (uint32_t)(r >> 63) << 31;
    switch ((r >> 32) & 3) {
    case 0: return ES[(r >> 8) % NES] ^ s;
    case 1: return (uint32_t)r;
    case 2: return (uint32_t)((r >> 3) & 0x00ffffff) ^ s;                              // denormal..2x smallest normal
    default: return (((uint32_t)((r >> 12) % 70) + 0x1f + (uint32_t)((r >> 40) & 1) * 0x2e) << 23 |
                    (uint32_t)(r & 0x7fffff)) ^ s;                                    // square-root and inverse ranges
    }
}
static uint64_t rd(void) {
    uint64_t r = next();
    uint64_t s = r & 0x8000000000000000ull;
    switch ((r >> 20) & 3) {
    case 0: return ED[(r >> 8) % NED] ^ s;
    case 1: return next();
    case 2: return (next() & 0x001fffffffffffffull) ^ s;
    default: return (((next() % 1100) + 0x1d0ull * ((r >> 30) & 1)) << 52 | (next() & 0x000fffffffffffffull)) ^ s;
    }
}

static int fails;
static void bad(const char *what, uint64_t fpcr, int k, uint64_t a, uint64_t b, uint64_t d, uint64_t got,
                uint64_t want) {
    if (fails++ < 30)
        printf("%s fpcr %#llx key %d a %#llx b %#llx d %#llx: form %#llx plain %#llx\n", what,
               (unsigned long long)fpcr, k, (unsigned long long)a, (unsigned long long)b, (unsigned long long)d,
               (unsigned long long)got, (unsigned long long)want);
}

static const int TOKEYS[] = {0, 1, 2, 3, 70, 140, 311, 402, 643};

static void run(Cpu *c, int n) {
    uint64_t fpcr = c->fpcr;
    for (int op = FOP_ADD; op <= FOP_MINNM; op++) {
        for (size_t i = 0; i < NES * 2; i++)
            for (size_t j = 0; j < NES * 2; j++) {
                uint32_t a = ES[i / 2] ^ (uint32_t)(i & 1) << 31, b = ES[j / 2] ^ (uint32_t)(j & 1) << 31;
                uint32_t d = rs();
                uint32_t p = plain_op_s(c, op, a, b, d), f = form_op_s(c, op, a, b, d);
                if (p != f) bad("op_s", fpcr, op, a, b, d, f, p);
            }
        for (size_t i = 0; i < NED * 2; i++)
            for (size_t j = 0; j < NED * 2; j++) {
                uint64_t a = ED[i / 2] ^ (uint64_t)(i & 1) << 63, b = ED[j / 2] ^ (uint64_t)(j & 1) << 63;
                uint64_t d = rd();
                uint64_t p = plain_op_d(c, op, a, b, d), f = form_op_d(c, op, a, b, d);
                if (p != f) bad("op_d", fpcr, op, a, b, d, f, p);
            }
        for (int k = 0; k < n; k++) {
            uint32_t a = rs(), b = rs(), d = rs();
            uint32_t p = plain_op_s(c, op, a, b, d), f = form_op_s(c, op, a, b, d);
            if (p != f) bad("op_s", fpcr, op, a, b, d, f, p);
            uint64_t x = rd(), y = rd(), z = rd();
            uint64_t pd = plain_op_d(c, op, x, y, z), fd = form_op_d(c, op, x, y, z);
            if (pd != fd) bad("op_d", fpcr, op, x, y, z, fd, pd);
            uint32_t va[4], vb[4], vd[4], vp[4], vf[4];
            for (int l = 0; l < 4; l++) va[l] = rs(), vb[l] = rs(), vd[l] = rs();
            plain_vop_s(c, op, va, vb, vd, vp), form_vop_s(c, op, va, vb, vd, vf);
            if (memcmp(vp, vf, 16)) bad("vop_s", fpcr, op, va[0], vb[0], vd[0], vf[0], vp[0]);
            uint64_t wa[2], wb[2], wd[2], wp[2], wf[2];
            for (int l = 0; l < 2; l++) wa[l] = rd(), wb[l] = rd(), wd[l] = rd();
            plain_vop_d(c, op, wa, wb, wd, wp), form_vop_d(c, op, wa, wb, wd, wf);
            if (memcmp(wp, wf, 16)) bad("vop_d", fpcr, op, wa[0], wb[0], wd[0], wf[0], wp[0]);
        }
    }
    for (int rm = 0; rm < 5; rm++)
        for (size_t t = 0; t < sizeof TOKEYS / sizeof TOKEYS[0]; t++) {
            int key = rm * 1000 + TOKEYS[t];
            for (int k = 0; k < n + (int)NES * 2; k++) {
                uint32_t a = k < (int)NES * 2 ? ES[k / 2] ^ (uint32_t)(k & 1) << 31 : rs();
                uint64_t p = plain_toint_s(c, key, a), f = form_toint_s(c, key, a);
                if (p != f) bad("toint_s", fpcr, key, a, 0, 0, f, p);
                uint64_t x = k < (int)NED * 2 ? ED[(k / 2) % NED] ^ (uint64_t)(k & 1) << 63 : rd();
                uint64_t pd = plain_toint_d(c, key, x), fd = form_toint_d(c, key, x);
                if (pd != fd) bad("toint_d", fpcr, key, x, 0, 0, fd, pd);
            }
        }
    for (int k = 0; k < n; k++) {
        uint32_t a[4], p[4], f[4];
        for (int l = 0; l < 4; l++) a[l] = rs();
        for (int v = 0; v < 3; v++) {
            int fbits = v == 1 ? 14 : 0, uns = v == 2;
            plain_vtoint_s(c, fbits, uns, a, p), form_vtoint_s(c, fbits, uns, a, f);
            if (memcmp(p, f, 16)) bad("vtoint_s", fpcr, v, a[0], a[1], a[2], f[0], p[0]);
        }
        for (int rm = 0; rm < 7; rm++) {
            uint32_t ps = plain_frint_s(c, rm, a[0]), fs = form_frint_s(c, rm, a[0]);
            if (ps != fs) bad("frint_s", fpcr, rm, a[0], 0, 0, fs, ps);
            uint64_t x = rd(), pd = plain_frint_d(c, rm, x), fd = form_frint_d(c, rm, x);
            if (pd != fd) bad("frint_d", fpcr, rm, x, 0, 0, fd, pd);
            plain_vfrint_s(c, rm, a, p), form_vfrint_s(c, rm, a, f);
            if (memcmp(p, f, 16)) bad("vfrint_s", fpcr, rm, a[0], a[1], a[2], f[0], p[0]);
        }
        uint32_t v = (uint32_t)next();
        for (int m = 0; m < 4; m++) {
            uint64_t pd = plain_fromint_d32(c, m & 1, m >> 1, v), fd = form_fromint_d32(c, m & 1, m >> 1, v);
            if (pd != fd) bad("fromint_d32", fpcr, m, v, 0, 0, fd, pd);
        }
        uint64_t ps = plain_s2d(c, a[1]), fs = form_s2d(c, a[1]);
        if (ps != fs) bad("s2d", fpcr, 0, a[1], 0, 0, fs, ps);
    }
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 200000;
    static Cpu c;
    unsigned saved = _mm_getcsr();
    // FZ, DN and each RMode, alone and together (AHP does not reach these helpers)
    for (unsigned dn = 0; dn < 2; dn++)
        for (unsigned fz = 0; fz < 2; fz++)
            for (unsigned rm = 0; rm < 4; rm++) {
                memset(&c, 0, sizeof c);
                c.fpcr = (uint64_t)dn << 25 | (uint64_t)fz << 24 | (uint64_t)rm << 22;
                rt_fpcr_sync(&c);
                run(&c, rm ? n / 8 : n);
            }
    _mm_setcsr(saved);
    printf("fpform: %d mismatches\n", fails);
    return fails != 0;
}
#endif
