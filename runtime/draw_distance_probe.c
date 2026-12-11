// --probe-draw-distance: the draw distance rules (draw_distance.c) on tables made here. Needs no game files.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "host.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL draw_distance: %s\n", what); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-4)

static void put32(uint8_t *p, size_t at, uint32_t v) {
    memcpy(p + at, &v, 4);
}

static float read_float(const uint8_t *p, size_t at) {
    float v;
    memcpy(&v, p + at, 4);
    return v;
}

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

// A BYML root with three dictionary types and one byte of padding before the offsets.
static size_t build_actor_table(uint8_t *p, const char *cat, float display, float load) {
    memset(p, 0, 0x148);
    memcpy(p, "YB", 2);
    p[2] = 7;
    put32(p, 4, 0x40);
    put32(p, 8, 0x90);
    put32(p, 12, 0xd8);
    put32(p, 0x40, 0x3c2);
    put32(p, 0x44, 0x18);
    put32(p, 0x48, 0x28);
    put32(p, 0x4c, 0x38);
    strcpy((char *)p + 0x58, "Category");
    strcpy((char *)p + 0x68, "DisplayRadius");
    strcpy((char *)p + 0x78, "LoadRadius");
    put32(p, 0x90, 0x1c2);
    put32(p, 0x94, 8);
    strcpy((char *)p + 0x98, cat);
    put32(p, 0xd8, 0x3c0);
    put32(p, 0xdc, 0x00c1c1c1);
    for (size_t i = 0; i < 3; i++) {
        size_t record = 0xeC + 28 * i;
        put32(p, 0xe0 + 4 * i, (uint32_t)record);
        put32(p, record, 0x3c1);
        entry_bits(p, record + 4, 0, 0xa0, 0);
        entry_bits(p, record + 12, 1, 0xd2, f32_bits(display));
        entry_bits(p, record + 20, 2, 0xd2, f32_bits(load));
    }
    return 0x140;
}

static size_t build_lod_pack(uint8_t *p, uint32_t scale) {
    memset(p, 0, 0xc0);
    memcpy(p, "SARC", 4);
    put32(p, 4, 0xfeff0014);
    put32(p, 12, 0x80);
    memcpy(p + 0x14, "SFAT", 4);
    put32(p, 0x18, 0x1000c);
    put32(p, 0x24, 0x01000000);
    put32(p, 0x2c, 0x40);
    memcpy(p + 0x30, "SFNT", 4);
    strcpy((char *)p + 0x38, "Component/LODParam/Test.bgyml");
    memcpy(p + 0x80, "YB", 2);
    p[0x82] = 7;
    put32(p, 0x84, 0x10);
    put32(p, 0x8c, 0x34);
    put32(p, 0x90, 0x1c2);
    put32(p, 0x94, 8);
    strcpy((char *)p + 0x98, "AreaMiddle0DistanceScale");
    put32(p, 0xb4, 0x1c1);
    entry_bits(p, 0xb8, 0, 0xd1, scale);
    return 0xc0;
}

int probe_draw_distance(void) {
    uint8_t buf[1024];
    const char *cats[] = {"MapStatic", "MapMerged", "MapActive", "MapActiveNearOnly",
                          "ObjectGeneral", "ObjectGeneralActive", "ObjectStatic", "ObjectImmortal", "Cave"};
    for (size_t i = 0; i < sizeof cats / sizeof *cats; i++) {
        size_t n = build_actor_table(buf, cats[i], 100.0f, 150.0f);
        CHECK(draw_distance_patch_actor_table(buf, n, 1) == 3, "subtle changes all three display radii");
        for (size_t j = 0; j < 3; j++) {
            CHECK(NEAR(read_float(buf, 0xfc + 28 * j), 120.0f), "each display radius grows");
            CHECK(NEAR(read_float(buf, 0x104 + 28 * j), 150.0f), "already-wide load radii stay");
        }
    }

    size_t n = build_actor_table(buf, "MapStatic", 100.0f, 150.0f);
    CHECK(draw_distance_patch_actor_table(buf, n, 2) == 6, "balanced changes display and load radii");
    CHECK(NEAR(read_float(buf, 0xfc), 135.0f), "balanced display radius");
    CHECK(NEAR(read_float(buf, 0x104), 155.0f), "balanced load radius");
    n = build_actor_table(buf, "MapStatic", 900.0f, 1100.0f);
    CHECK(draw_distance_patch_actor_table(buf, n, 3) == 3, "extended respects the display cap");
    CHECK(NEAR(read_float(buf, 0xfc), 1000.0f), "display capped at 1000");
    CHECK(NEAR(read_float(buf, 0x104), 1100.0f), "existing wider load radius stays");
    CHECK(!draw_distance_patch_actor_table(buf, n, 0), "off changes nothing");

    n = build_actor_table(buf, "Dynamic", 100.0f, 150.0f);
    CHECK(!draw_distance_patch_actor_table(buf, n, 1), "dynamic actors are skipped");
    n = build_actor_table(buf, "MapStatic", NAN, 150.0f);
    CHECK(!draw_distance_patch_actor_table(buf, n, 1), "nonfinite radii are skipped");
    put32(buf, 0x94, UINT32_MAX);
    CHECK(draw_distance_patch_actor_table(buf, n, 1) < 0, "out-of-range category is rejected");
    n = build_actor_table(buf, "MapStatic", 100.0f, 150.0f);
    buf[n - 1] = 'x';
    put32(buf, 0x44, (uint32_t)(n - 1 - 0x40));
    CHECK(draw_distance_patch_actor_table(buf, n, 1) < 0, "unterminated key is rejected");

    n = build_lod_pack(buf, 5);
    CHECK(draw_distance_patch_lod_pack(buf, n, 3) == 1, "extended grows the middle LOD band");
    CHECK(buf[0xbc] == 8, "extended LOD scale");
    CHECK(!draw_distance_patch_lod_pack(buf, n, 1) && buf[0xbc] == 8, "existing higher LOD scale stays");
    put32(buf, 0x2c, UINT32_MAX);
    CHECK(draw_distance_patch_lod_pack(buf, n, 3) < 0, "out-of-range SARC member is rejected");

    if (fails) {
        fprintf(stderr, "draw_distance probe: %d failures\n", fails);
        return 1;
    }
    fprintf(stderr, "draw_distance probe: all ok\n");
    return 0;
}
