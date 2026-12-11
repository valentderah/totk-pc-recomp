// The FP ops of runtime/simd_fp.h (FN(op), FN(vop)) against the same ops of an earlier commit, bit for bit, under every
// FPCR.FZ/DN/RMode combination. Written for the change that moved the result check's slow-path arguments out of the
// call sites (FN(rd), FN(vrd)): it must not change a result. Built and run by tests/fpslim_check.py: this file is
// compiled three times, once per side with FPSLIM_SIDE set to base_ (headers of the earlier commit) / cur_ (runtime/),
// and once with FPSLIM_MAIN for the driver; prints the first mismatches and exits 1 on any.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "simd.h"

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)

#define OPS(X) X(FOP_ADD) X(FOP_SUB) X(FOP_MUL) X(FOP_MULX) X(FOP_NMUL) X(FOP_DIV) X(FOP_ABD) X(FOP_SQRT) \
               X(FOP_MADD) X(FOP_RECPS) X(FOP_RSQRTS) X(FOP_MAX) X(FOP_MIN) X(FOP_MAXNM) X(FOP_MINNM)

#ifdef FPSLIM_SIDE
// Each op is a constant at its call, as in the lifted code, so the call compiles to the fast path the lifted code has.
#define P(name) CAT(FPSLIM_SIDE, name)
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
#endif

#ifdef FPSLIM_MAIN
#define DECL(side)                                                                                          \
    uint32_t side##op_s(Cpu *, int, uint32_t, uint32_t, uint32_t);                                          \
    uint64_t side##op_d(Cpu *, int, uint64_t, uint64_t, uint64_t);                                          \
    void side##vop_s(Cpu *, int, const uint32_t *, const uint32_t *, const uint32_t *, uint32_t *);        \
    void side##vop_d(Cpu *, int, const uint64_t *, const uint64_t *, const uint64_t *, uint64_t *);
DECL(base_)
DECL(cur_)

// Edge values: zeros, denormals (smallest, largest, middle), the smallest normal and its neighbours, values whose
// products, quotients and sums land next to it, ones, halves, threes (RECPS/RSQRTS), the format's largest values,
// infinities and quiet / signalling NaNs with payloads. Each is used with both signs.
static const uint32_t ES[] = {0, 1, 2, 0x00400000, 0x007fffff, 0x00800000, 0x00800001, 0x00ffffff, 0x01000000,
                              0x3f000000, 0x3f800000, 0x3f800001, 0x3f7fffff, 0x3fffffff, 0x40000000, 0x40400000,
                              0x3effffff, 0x3f000001, 0x3fc00000, 0x40200000, 0x1f800000, 0x1f7fffff, 0x20000000,
                              0x1fffffff, 0x20000001, 0x7f7fffff, 0x7f000000, 0x7f800000, 0x7fc00000, 0x7fc12345,
                              0x7f800001, 0x7fa00abc, 0x7fffffff, 0x3eaaaaab, 0x5a000000, 0x24000000, 0x00800002,
                              0x3f800002};
static const uint64_t ED[] = {0, 1, 0x0008000000000000ull, 0x000fffffffffffffull, 0x0010000000000000ull,
                              0x0010000000000001ull, 0x001fffffffffffffull, 0x3fe0000000000000ull, 0x3ff0000000000000ull,
                              0x3ff0000000000001ull, 0x3fefffffffffffffull, 0x4000000000000000ull, 0x4008000000000000ull,
                              0x3ff8000000000000ull, 0x1ff0000000000000ull, 0x1fefffffffffffffull, 0x2000000000000000ull,
                              0x7fefffffffffffffull, 0x7fe0000000000000ull, 0x7ff0000000000000ull, 0x7ff8000000000000ull,
                              0x7ff8000000012345ull, 0x7ff0000000000001ull, 0x7ff4000000000abcull, 0x7fffffffffffffffull,
                              0x36a0000000000000ull, 0x3fd5555555555555ull};
#define NES (sizeof ES / sizeof ES[0])
#define NED (sizeof ED / sizeof ED[0])

static uint64_t rng = 0x9E3779B97F4A7C15ull;
static uint64_t next(void) {
    rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17;
    return rng;
}
// Random values: an edge value, a random bit pattern (NaN payloads among them), a value between the denormals and
// twice the smallest normal (where FZ tininess and rounding to the smallest normal happen), or a value in the binades
// whose products and quotients land there; each with a random sign.
static uint32_t rs(void) {
    uint64_t r = next();
    uint32_t s = (uint32_t)(r >> 63) << 31;
    switch ((r >> 32) & 3) {
    case 0: return ES[(r >> 8) % NES] ^ s;
    case 1: return (uint32_t)r;
    case 2: return (uint32_t)((r >> 3) & 0x00ffffff) ^ s;
    default: return (((uint32_t)((r >> 12) % 70) + 0x1f + (uint32_t)((r >> 40) & 1) * 0x2e) << 23 |
                    (uint32_t)(r & 0x7fffff)) ^ s;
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
static long long checks;
static void bad(const char *what, uint64_t fpcr, int op, uint64_t a, uint64_t b, uint64_t d, uint64_t got,
                uint64_t want) {
    if (fails++ < 30)
        printf("%s fpcr %#llx op %d a %#llx b %#llx d %#llx: cur %#llx base %#llx\n", what, (unsigned long long)fpcr,
               op, (unsigned long long)a, (unsigned long long)b, (unsigned long long)d, (unsigned long long)got,
               (unsigned long long)want);
}

// 4S, 2S (the upper half zero, as the callers pass it) and 2D
static void vec(Cpu *c, int op, const uint32_t *va, const uint32_t *vb, const uint32_t *vd, const uint64_t *wa,
                const uint64_t *wb, const uint64_t *wd) {
    uint64_t fpcr = c->fpcr;
    uint32_t p[4], f[4];
    base_vop_s(c, op, va, vb, vd, p), cur_vop_s(c, op, va, vb, vd, f);
    if (memcmp(p, f, 16)) bad("vop_4s", fpcr, op, va[0], vb[0], vd[0], f[0], p[0]);
    uint32_t ha[4] = {va[0], va[1]}, hb[4] = {vb[0], vb[1]}, hd[4] = {vd[0], vd[1]};
    base_vop_s(c, op, ha, hb, hd, p), cur_vop_s(c, op, ha, hb, hd, f);
    if (memcmp(p, f, 16)) bad("vop_2s", fpcr, op, ha[0], hb[0], hd[0], f[0], p[0]);
    uint64_t wp[2], wf[2];
    base_vop_d(c, op, wa, wb, wd, wp), cur_vop_d(c, op, wa, wb, wd, wf);
    if (memcmp(wp, wf, 16)) bad("vop_2d", fpcr, op, wa[0], wb[0], wd[0], wf[0], wp[0]);
    checks += 3;
}

static void run(Cpu *c, int n) {
    uint64_t fpcr = c->fpcr;
    for (int op = FOP_ADD; op <= FOP_MINNM; op++) {
        // every pair of edge values (both signs), as scalars and in every lane of a vector; the third operand random
        for (size_t i = 0; i < NES * 2; i++)
            for (size_t j = 0; j < NES * 2; j++) {
                uint32_t a = ES[i / 2] ^ (uint32_t)(i & 1) << 31, b = ES[j / 2] ^ (uint32_t)(j & 1) << 31;
                uint32_t d = rs();
                uint32_t p = base_op_s(c, op, a, b, d), f = cur_op_s(c, op, a, b, d);
                if (p != f) bad("op_s", fpcr, op, a, b, d, f, p);
                uint32_t va[4] = {a, b, a, rs()}, vb[4] = {b, a, rs(), b}, vd[4] = {d, rs(), d, rs()};
                uint64_t wa[2] = {rd(), rd()}, wb[2] = {rd(), rd()}, wd[2] = {rd(), rd()};
                vec(c, op, va, vb, vd, wa, wb, wd);
                checks++;
            }
        for (size_t i = 0; i < NED * 2; i++)
            for (size_t j = 0; j < NED * 2; j++) {
                uint64_t a = ED[i / 2] ^ (uint64_t)(i & 1) << 63, b = ED[j / 2] ^ (uint64_t)(j & 1) << 63;
                uint64_t d = rd();
                uint64_t p = base_op_d(c, op, a, b, d), f = cur_op_d(c, op, a, b, d);
                if (p != f) bad("op_d", fpcr, op, a, b, d, f, p);
                uint64_t wa[2] = {a, b}, wb[2] = {b, a}, wd[2] = {d, rd()};
                uint32_t va[4] = {rs(), rs(), rs(), rs()}, vb[4] = {rs(), rs(), rs(), rs()}, vd[4] = {rs(), rs(), rs(), rs()};
                vec(c, op, va, vb, vd, wa, wb, wd);
                checks++;
            }
        // MADD (a + b * d): the pairs above put edge values in the addend and the first factor; here also in both
        // factors and in the addend with the second factor
        if (op == FOP_MADD)
            for (size_t i = 0; i < NES * 2; i++)
                for (size_t j = 0; j < NES * 2; j++) {
                    uint32_t e = ES[i / 2] ^ (uint32_t)(i & 1) << 31, g = ES[j / 2] ^ (uint32_t)(j & 1) << 31;
                    uint32_t r = rs();
                    uint32_t p = base_op_s(c, op, r, e, g), f = cur_op_s(c, op, r, e, g);
                    if (p != f) bad("op_s", fpcr, op, r, e, g, f, p);
                    p = base_op_s(c, op, e, r, g), f = cur_op_s(c, op, e, r, g);
                    if (p != f) bad("op_s", fpcr, op, e, r, g, f, p);
                    uint64_t x = ED[(i / 2) % NED] ^ (uint64_t)(i & 1) << 63, z = ED[(j / 2) % NED] ^ (uint64_t)(j & 1) << 63;
                    uint64_t y = rd();
                    uint64_t pd = base_op_d(c, op, y, x, z), fd = cur_op_d(c, op, y, x, z);
                    if (pd != fd) bad("op_d", fpcr, op, y, x, z, fd, pd);
                    pd = base_op_d(c, op, x, y, z), fd = cur_op_d(c, op, x, y, z);
                    if (pd != fd) bad("op_d", fpcr, op, x, y, z, fd, pd);
                    uint32_t va[4] = {r, e, g, rs()}, vb[4] = {e, r, e, g}, vd[4] = {g, g, r, e};
                    uint64_t wa[2] = {y, x}, wb[2] = {x, y}, wd[2] = {z, z};
                    vec(c, op, va, vb, vd, wa, wb, wd);
                    checks += 4;
                }
        for (int k = 0; k < n; k++) {
            uint32_t a = rs(), b = rs(), d = rs();
            uint32_t p = base_op_s(c, op, a, b, d), f = cur_op_s(c, op, a, b, d);
            if (p != f) bad("op_s", fpcr, op, a, b, d, f, p);
            uint64_t x = rd(), y = rd(), z = rd();
            uint64_t pd = base_op_d(c, op, x, y, z), fd = cur_op_d(c, op, x, y, z);
            if (pd != fd) bad("op_d", fpcr, op, x, y, z, fd, pd);
            uint32_t va[4], vb[4], vd[4];
            for (int l = 0; l < 4; l++) va[l] = rs(), vb[l] = rs(), vd[l] = rs();
            uint64_t wa[2], wb[2], wd[2];
            for (int l = 0; l < 2; l++) wa[l] = rd(), wb[l] = rd(), wd[l] = rd();
            vec(c, op, va, vb, vd, wa, wb, wd);
            checks += 2;
        }
    }
}

int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 100000;
    static Cpu c;
    unsigned saved = _mm_getcsr();
    // FZ, DN and each RMode, alone and together
    for (unsigned dn = 0; dn < 2; dn++)
        for (unsigned fz = 0; fz < 2; fz++)
            for (unsigned rm = 0; rm < 4; rm++) {
                memset(&c, 0, sizeof c);
                c.fpcr = (uint64_t)dn << 25 | (uint64_t)fz << 24 | (uint64_t)rm << 22;
                rt_fpcr_sync(&c);
                run(&c, n);
            }
    _mm_setcsr(saved);
    printf("fpslim: %lld checks, %d mismatches\n", checks, fails);
    return fails != 0;
}
#endif
