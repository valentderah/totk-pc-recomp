// --probe-clarity: the fog and bloom rules of a palette table (clarity.c) on tables made here. Needs no game files.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "host.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL clarity: %s\n", what); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-4)

static void entry_bits(uint8_t *p, size_t at, unsigned key, uint8_t type, uint32_t bits) {
    p[at] = (uint8_t)key;
    p[at + 1] = (uint8_t)(key >> 8);
    p[at + 2] = (uint8_t)(key >> 16);
    p[at + 3] = type;
    memcpy(p + at + 4, &bits, 4);
}

static uint32_t f32_bits(float f) {
    uint32_t bits;
    memcpy(&bits, &f, 4);
    return bits;
}

// A BYML v7 table with FogEnd, the FogStart when has_start, YFogColor/A (the open world), the volume mask and the
// bloom field of its map; returns its size.
static size_t build_table(uint8_t *p, int cave, int has_start, float fog_end, float fog_start, float volume,
                          float bloom) {
    static const char *const keys[] = {"FogEnd",   "FogStart", "YFogColor",           "A",  "VolumeMaskIntensity",
                                       "CalcVolumeMaskIntencity", "BloomIntensity", "BloomIntencity"};
    const unsigned k_end = 0, k_start = 1, k_yfog = 2, k_a = 3, k_vol = cave ? 5 : 4, k_bloom = cave ? 7 : 6;
    const unsigned nkeys = 8, nroot = (cave ? 3 : 4) + (has_start ? 1 : 0);
    p[0] = 'Y', p[1] = 'B', p[2] = 7, p[3] = 0;
    const size_t key_off = 16;
    memcpy(p + 4, &(uint32_t){(uint32_t)key_off}, 4);
    memset(p + 8, 0, 8);
    p[key_off] = 0xc2, p[key_off + 1] = (uint8_t)nkeys, p[key_off + 2] = 0, p[key_off + 3] = 0;
    size_t at = key_off + 4 + 4 * nkeys;
    for (unsigned i = 0; i < nkeys; i++) {
        uint32_t off = (uint32_t)(at - key_off);
        memcpy(p + key_off + 4 + 4 * i, &off, 4);
        size_t len = strlen(keys[i]) + 1;
        memcpy(p + at, keys[i], len);
        at += len;
    }
    while (at & 3) p[at++] = 0;
    const size_t root = at, nested = root + 4 + 8 * nroot;
    memcpy(p + 12, &(uint32_t){(uint32_t)root}, 4);
    p[root] = 0xc1, p[root + 1] = (uint8_t)nroot, p[root + 2] = 0, p[root + 3] = 0;
    entry_bits(p, root + 4, k_end, 0xd2, f32_bits(fog_end));
    unsigned row = 1;
    if (has_start) entry_bits(p, root + 4 + 8 * row++, k_start, 0xd2, f32_bits(fog_start));
    if (!cave) entry_bits(p, root + 4 + 8 * row++, k_yfog, 0xc1, (uint32_t)nested);
    entry_bits(p, root + 4 + 8 * row++, k_vol, 0xd2, f32_bits(volume));
    entry_bits(p, root + 4 + 8 * row++, k_bloom, 0xd2, f32_bits(bloom));
    if (cave) return root + 4 + 8 * row;
    p[nested] = 0xc1, p[nested + 1] = 1, p[nested + 2] = 0, p[nested + 3] = 0;
    entry_bits(p, nested + 4, k_a, 0xd2, f32_bits(1.0f));
    return nested + 4 + 8;
}

static float field(uint8_t *p, size_t n, const char *path) {
    float v = -1.0f;
    clarity_get_f32(p, n, path, &v);
    return v;
}

int probe_clarity(void) {
    uint8_t p[2048];
    size_t n;
    // The open world, balanced: 2.4x fog end, 1.5x fog start, 0.42x y fog, 0.52x volume, 0.5x bloom.
    n = build_table(p, 0, 1, 100.0f, 100.0f, 2.0f, 0.2f);
    CHECK(clarity_patch_table(p, n, 2, 0) == 5, "open world table: five values");
    CHECK(NEAR(field(p, n, "/FogEnd"), 240.0f), "open world: fog end 2.4x");
    CHECK(NEAR(field(p, n, "/FogStart"), 150.0f), "open world: fog start 1.5x");
    CHECK(NEAR(field(p, n, "/YFogColor/A"), 0.42f), "open world: y fog 0.42x");
    CHECK(NEAR(field(p, n, "/VolumeMaskIntensity"), 1.04f), "open world: volume mask 0.52x");
    CHECK(NEAR(field(p, n, "/BloomIntensity"), 0.1f), "open world: bloom 0.5x");

    // The fog keeps 10 units between start and end: 1.5x start is past 2.4x end here.
    n = build_table(p, 0, 1, 50.0f, 100.0f, 1.0f, 0.1f);
    clarity_patch_table(p, n, 2, 0);
    CHECK(NEAR(field(p, n, "/FogStart"), 150.0f) && NEAR(field(p, n, "/FogEnd"), 160.0f), "fog gap: 150 and 160");

    // A fog start of 0 stays 0; only the end moves.
    n = build_table(p, 0, 1, 100.0f, 0.0f, 1.0f, 0.1f);
    clarity_patch_table(p, n, 2, 0);
    CHECK(NEAR(field(p, n, "/FogStart"), 0.0f) && NEAR(field(p, n, "/FogEnd"), 240.0f), "fog start 0 stays 0");

    // The caves: 2x fog end (their start stays), 0.52x volume mask, 0.55x bloom.
    n = build_table(p, 1, 1, 100.0f, 20.0f, 2.0f, 0.2f);
    CHECK(clarity_patch_table(p, n, 2, 1) == 4, "cave table: four values");
    CHECK(NEAR(field(p, n, "/FogEnd"), 200.0f), "cave: fog end 2x");
    CHECK(NEAR(field(p, n, "/FogStart"), 20.0f), "cave: fog start stays");
    CHECK(NEAR(field(p, n, "/CalcVolumeMaskIntencity"), 1.04f), "cave: volume mask 0.52x");
    CHECK(NEAR(field(p, n, "/BloomIntencity"), 0.11f), "cave: bloom 0.55x");

    // Crystal, and off writes nothing.
    n = build_table(p, 0, 1, 100.0f, 100.0f, 2.0f, 0.2f);
    CHECK(clarity_patch_table(p, n, 3, 0) == 5 && NEAR(field(p, n, "/FogEnd"), 500.0f) &&
              NEAR(field(p, n, "/YFogColor/A"), 0.15f) && NEAR(field(p, n, "/BloomIntensity"), 0.07f),
          "crystal preset");
    n = build_table(p, 0, 1, 100.0f, 100.0f, 2.0f, 0.2f);
    CHECK(clarity_patch_table(p, n, 0, 0) == 0 && NEAR(field(p, n, "/FogEnd"), 100.0f), "off writes nothing");

    // A table without the fields, a table without a fog start, and something that is not BYML.
    n = build_table(p, 0, 0, 100.0f, 0.0f, 2.0f, 0.2f);
    CHECK(clarity_patch_table(p, n, 2, 0) == 4, "table without a fog start: four values");
    uint8_t other[16] = {'S', 'A', 'R', 'C'};
    CHECK(clarity_patch_table(other, sizeof other, 2, 0) == -1, "a non-BYML table is refused");
    if (fails) fprintf(stderr, "clarity probe: %d failure(s)\n", fails);
    else printf("clarity probe: OK\n");
    return fails ? 1 : 0;
}
