// --probe-draw-distance: the draw distance rules (draw_distance.c) on tables made here. Needs no game files.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "host.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL draw_distance: %s\n", what); } } while (0)
#define NEAR(a, b) (fabs((double)(a) - (double)(b)) < 1e-4)

static int u32_at(const uint8_t *p, size_t n, size_t off, uint32_t *v) {
    if (off > n || n - off < 4) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

static size_t u24_at(const uint8_t *p, size_t off) {
    return (size_t)p[off] | (size_t)p[off + 1] << 8 | (size_t)p[off + 2] << 16;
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

// Build an ActorInfo table: array of 1 actor record with Category, DisplayRadius, LoadRadius.
// Root array -> entry -> hash record with 3 fields.
// Key table at 0x40: key 0="Category", key 1="DisplayRadius", key 2="LoadRadius".
static size_t build_actor_table(uint8_t *p, const char *cat, float display, float load) {
    memcpy(p, "YB", 2);
    p[2] = 7; p[3] = 0;
    *(uint32_t *)(p + 4) = 0x40;   // key table
    *(uint32_t *)(p + 8) = 0x90;   // string table (after key strings)
    *(uint32_t *)(p + 12) = 0xD8;  // root array (after string table)
    p[0x40] = 0xc2; p[0x41] = 0x03; p[0x42] = 0x00; p[0x43] = 0x00;
    *(uint32_t *)(p + 0x44) = 0x18; // key0 -> 0x40+0x18=0x58
    *(uint32_t *)(p + 0x48) = 0x28; // key1 -> 0x40+0x28=0x68
    *(uint32_t *)(p + 0x4c) = 0x38; // key2 -> 0x40+0x38=0x78
    strcpy((char *)p + 0x58, "Category");        // 9 bytes
    strcpy((char *)p + 0x68, "DisplayRadius");   // 13 bytes
    strcpy((char *)p + 0x78, "LoadRadius");      // 11 bytes, ends at 0x83
    // String table at 0x90
    p[0x90] = 0xc2; p[0x91] = 0x01; p[0x92] = 0x00; p[0x93] = 0x00;
    *(uint32_t *)(p + 0x94) = 0x08; // -> 0x90+0x08=0x98
    strcpy((char *)p + 0x98, cat);
    // Root array at 0xD8
    p[0xD8] = 0xc0; p[0xD9] = 0x01; p[0xDA] = 0x00; p[0xDB] = 0x00;
    *(uint32_t *)(p + 0xDC) = 0xE8; // entry
    // Entry hash at 0xE8
    p[0xE8] = 0xc1; p[0xE9] = 0x03; p[0xEA] = 0x00; p[0xEB] = 0x00;
    entry_bits(p, 0xEC, 0, 0xa0, 0);   // Category (string index)
    entry_bits(p, 0xF4, 1, 0xd2, f32_bits(display)); // DisplayRadius
    entry_bits(p, 0xFC, 2, 0xd2, f32_bits(load));    // LoadRadius
    return 0xFC + 8;
}

// Read a float field from an actor record table by category name.
static float read_actor_field(const uint8_t *p, size_t n, const char *cat, const char *field) {
    uint32_t root_off;
    if (!u32_at(p, n, 12, &root_off)) return 0;
    if (root_off > n - 4 || p[root_off] != 0xc0) return 0;
    size_t count = u24_at(p, root_off + 1);
    size_t entries = root_off + 4;
    if (count > (n - entries) / 4) return 0;
    uint32_t key_off;
    if (!u32_at(p, n, 4, &key_off)) return 0;
    if (key_off > n - 4 || p[key_off] != 0xc2) return 0;
    size_t nkeys = u24_at(p, key_off + 1);
    for (size_t i = 0; i < count; i++) {
        size_t e = entries + i * 4;
        uint32_t child_off;
        if (!u32_at(p, n, e, &child_off)) continue;
        if (child_off > n - 4 || (p[child_off] != 0xc1 && p[child_off] != 0xc4)) continue;
        size_t rc = u24_at(p, child_off + 1);
        size_t re = child_off + 4;
        if (rc > (n - re) / 8) continue;
        const char *rcat = NULL;
        float rval = 0;
        int has_cat = 0, has_field = 0;
        for (size_t j = 0; j < rc; j++) {
            size_t fe = re + j * 8;
            size_t fkidx = u24_at(p, fe);
            uint8_t fvt = p[fe + 3];
            uint32_t fval;
            if (!u32_at(p, n, fe + 4, &fval)) continue;
            if (fkidx >= nkeys) continue;
            uint32_t koff;
            if (!u32_at(p, n, key_off + 4 + fkidx * 4, &koff)) continue;
            size_t ks = key_off + koff;
            if (ks >= n) continue;
            const char *kname = (const char *)p + ks;
            if (!strcmp(kname, "Category") && fvt == 0xa0) {
                uint32_t str_off;
                if (!u32_at(p, n, 8, &str_off)) continue;
                if (str_off && str_off < n && p[str_off] == 0xc2) {
                    size_t nstr = u24_at(p, str_off + 1);
                    if (fval < nstr) {
                        uint32_t stroff;
                        if (u32_at(p, n, str_off + 4 + fval * 4, &stroff))
                            rcat = (const char *)p + str_off + stroff;
                    }
                }
                has_cat = 1;
            } else if (!strcmp(kname, field) && (fvt == 0xd2)) {
                rval = *((float *)&fval);
                has_field = 1;
            }
        }
        if (has_cat && rcat && !strcmp(rcat, cat) && has_field)
            return rval;
    }
    return 0;
}

int probe_draw_distance(void) {
    uint8_t buf[1024];
    extern int draw_distance_patch_actor_table(void *, size_t, int);

    // Test subtle (1.20x): DisplayRadius 100->120, LoadRadius 150->max(150,140)=150 unchanged
    size_t n = build_actor_table(buf, "MapStatic", 100.0f, 150.0f);
    int changed = draw_distance_patch_actor_table(buf, n, 1);
    CHECK(changed == 1, "subtle: only DisplayRadius changed");
    float nd = read_actor_field(buf, n, "MapStatic", "DisplayRadius");
    float nl = read_actor_field(buf, n, "MapStatic", "LoadRadius");
    CHECK(NEAR(nd, 120.0f), "subtle DisplayRadius 100->120");
    CHECK(NEAR(nl, 150.0f), "subtle LoadRadius unchanged at 150");

    // Test balanced (1.35x): DisplayRadius 100->135, LoadRadius max(150,155)=155
    n = build_actor_table(buf, "MapMerged", 100.0f, 150.0f);
    changed = draw_distance_patch_actor_table(buf, n, 2);
    CHECK(changed == 2, "balanced: two fields changed");
    nd = read_actor_field(buf, n, "MapMerged", "DisplayRadius");
    nl = read_actor_field(buf, n, "MapMerged", "LoadRadius");
    CHECK(NEAR(nd, 135.0f), "balanced DisplayRadius 100->135");
    CHECK(NEAR(nl, 155.0f), "balanced LoadRadius 150->155");

    // Test extended (1.50x): DisplayRadius 100->150, LoadRadius max(150,170)=170
    n = build_actor_table(buf, "MapActive", 100.0f, 150.0f);
    changed = draw_distance_patch_actor_table(buf, n, 3);
    CHECK(changed == 2, "extended: two fields changed");
    nd = read_actor_field(buf, n, "MapActive", "DisplayRadius");
    nl = read_actor_field(buf, n, "MapActive", "LoadRadius");
    CHECK(NEAR(nd, 150.0f), "extended DisplayRadius 100->150");
    CHECK(NEAR(nl, 170.0f), "extended LoadRadius 150->170");

    // Test off preset
    n = build_actor_table(buf, "MapStatic", 100.0f, 150.0f);
    changed = draw_distance_patch_actor_table(buf, n, 0);
    CHECK(changed == 0, "off preset: no changes");

    // Test non-static category ignored
    n = build_actor_table(buf, "Dynamic", 100.0f, 150.0f);
    changed = draw_distance_patch_actor_table(buf, n, 1);
    CHECK(changed == 0, "Dynamic category ignored");

    // Test all 9 static categories (subtle: display 100->120, load 150->max(150,140)=150, so only 1 field changes)
    const char *cats[] = {"MapStatic", "MapMerged", "MapActive", "MapActiveNearOnly",
                          "ObjectGeneral", "ObjectGeneralActive", "ObjectStatic", "ObjectImmortal",
                          "Cave"};
    for (int ci = 0; ci < 9; ci++) {
        n = build_actor_table(buf, cats[ci], 100.0f, 150.0f);
        changed = draw_distance_patch_actor_table(buf, n, 1);
        CHECK(changed == 1, "all 9 static categories accepted");
        float dv = read_actor_field(buf, n, cats[ci], "DisplayRadius");
        CHECK(NEAR(dv, 120.0f), "all 9 categories: DisplayRadius patched");
    }

    if (fails) {
        fprintf(stderr, "draw_distance probe: %d failures\n", fails);
        return 1;
    }
    fprintf(stderr, "draw_distance probe: all ok\n");
    return 0;
}
