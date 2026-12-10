// Draw Distance: TOTK_DRAW_DISTANCE (off, subtle, balanced or extended, read at start) scales the static actor
// DisplayRadius/LoadRadius in RSDB/ActorInfo.Product.*.rstbl.byml.zs and widens the LOD middle band via
// AreaMiddle0DistanceScale in Pack/ResidentCommon.pack.zs. The values are written in place, no node is added or
// moved. The archives are recompressed with the game's own zstd dictionaries (Pack/ZsDic.pack.zs) and served via
// the RomFS overlay (draw_distance_overlay).
//
// The presets multiply the static actor radii (terrain props, trees, rocks, ruins, caves) and the LOD scale:
//   subtle   1.20x  -> LOD 6 (60 m)
//   balanced 1.35x  -> LOD 7 (70 m)
//   extended 1.50x  -> LOD 8 (80 m)
// DisplayRadius is capped at 1000.0 m; LoadRadius stays at least 20.0 m beyond DisplayRadius and is capped at
// 1050.0 m. A LoadRadius that is already beyond the target is never shortened. Only actors whose Category is in
// STATIC_CATEGORIES are changed.
//
// Actor heap safety: when TOTK_DRAW_DISTANCE != off the port grows ActorInstanceHeap and its parent Actor by
// draw_distance_actor_heap_extra_kib() (32 MiB for subtle/balanced, 64 MiB for extended) to avoid Panic Blood
// Moons that can happen when the extended static radius pulls enough actors to overflow the actor heap.
// The pool is grown by draw_distance_actor_heap_extra_bytes() in memory.c.

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <zstd.h>

#include "cfg.h"
#include "host.h"

#define MAX_RAW (64u << 20)
#define ZSDIC "Pack/ZsDic.pack.zs"

// Static scenery categories (draw_distance.py STATIC_CATEGORIES)
static const char *const static_categories[] = {
    "MapStatic", "MapMerged", "MapActive", "MapActiveNearOnly",
    "ObjectGeneral", "ObjectGeneralActive", "ObjectStatic", "ObjectImmortal",
    "Cave",
    NULL
};

#define MAX_DISPLAY_RADIUS 1000.0f
#define MAX_LOAD_RADIUS 1050.0f
#define LOAD_MARGIN 20.0f

// Presets: index 0 is off. { factor, lod_scale }
typedef struct { float factor; int lod_scale; } Preset;
static const Preset presets[] = {
    {1.0f, 5},  // off
    {1.20f, 6}, // subtle   -> 60 m
    {1.35f, 7}, // balanced -> 70 m
    {1.50f, 8}, // extended -> 80 m
};
static const char *const preset_names[] = {"off", "subtle", "balanced", "extended"};

// The preset the settings name now; 0 (off) for "off" and for a value the menu cannot write.
int draw_distance_preset(void) {
    const char *v = cfg_value("TOTK_DRAW_DISTANCE");
    if (!v) return 0;
    for (int i = 1; i < (int)(sizeof preset_names / sizeof *preset_names); i++)
        if (!strcmp(v, preset_names[i])) return i;
    return 0;
}

// Actor heap extra: 32 MiB for subtle/balanced, 64 MiB for extended, 0 for off.
uint64_t draw_distance_actor_heap_extra_kib(void) {
    int p = draw_distance_preset();
    if (p == 0) return 0;
    if (p == 3) return 64 * 1024; // extended: 64 MiB
    return 32 * 1024;             // subtle/balanced: 32 MiB
}

uint64_t draw_distance_actor_heap_extra_bytes(void) {
    return ((draw_distance_actor_heap_extra_kib() << 10) + 0x1fffff) & ~0x1fffffull;
}

// ---- BYML v7 helpers ----

static int u16_at(const uint8_t *p, size_t n, size_t off, uint16_t *v) {
    if (off > n || n - off < 2) return 0;
    memcpy(v, p + off, 2);
    return 1;
}

static int u32_at(const uint8_t *p, size_t n, size_t off, uint32_t *v) {
    if (off > n || n - off < 4) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

static size_t u24_at(const uint8_t *p, size_t off) {
    return (size_t)p[off] | (size_t)p[off + 1] << 8 | (size_t)p[off + 2] << 16;
}

// SARC member `name` of the archive p[0..n): its start and size; 0 when it is not there.
static int sarc_member(const uint8_t *p, size_t n, const char *name, size_t *at, size_t *size) {
    uint32_t data;
    uint16_t head, count, bom;
    if (n < 0x14 || memcmp(p, "SARC", 4)) return 0;
    if (!u16_at(p, n, 4, &head) || !u16_at(p, n, 6, &bom) || bom != 0xfeff || !u32_at(p, n, 12, &data) ||
        head + 12u > n || memcmp(p + head, "SFAT", 4))
        return 0;
    if (!u16_at(p, n, head + 6, &count)) return 0;
    size_t names = head + 12 + (size_t)count * 16;
    if (names + 8 > n || memcmp(p + names, "SFNT", 4)) return 0;
    names += 8;
    for (unsigned i = 0; i < count; i++) {
        uint32_t attr, lo, hi;
        size_t e = head + 12 + (size_t)i * 16;
        if (!u32_at(p, n, e + 4, &attr) || !u32_at(p, n, e + 8, &lo) || !u32_at(p, n, e + 12, &hi)) return 0;
        size_t s = names + (size_t)(attr & 0xffffff) * 4, len = strlen(name);
        if (!(attr >> 24) || s + len + 1 > n || memcmp(p + s, name, len + 1)) continue;
        if (lo > hi || data > n || (size_t)hi > n - data) return 0;
        *at = data + lo;
        *size = hi - lo;
        return 1;
    }
    return 0;
}

// BYML v7 leaf lookup by slash-separated path (e.g. "/DisplayRadius").
static int byml_leaf(const uint8_t *p, size_t n, const char *path, uint8_t *type, size_t *voff) {
    uint32_t key_off, off;
    if (n < 16 || memcmp(p, "YB", 2) || ((unsigned)p[2] | (unsigned)p[3] << 8) != 7) return 0;
    if (!u32_at(p, n, 4, &key_off) || !u32_at(p, n, 12, &off)) return 0;
    if (key_off > n || n - key_off < 4 || p[key_off] != 0xc2) return 0;
    size_t nkeys = u24_at(p, key_off + 1);
    if (key_off + 4 + nkeys * 4 > n) return 0;
    const char *part = path;
    for (;;) {
        while (*part == '/') part++;
        const char *slash = strchr(part, '/');
        size_t len = slash ? (size_t)(slash - part) : strlen(part);
        if (!len || off > n - 4 || (p[off] != 0xc1 && p[off] != 0xc4)) return 0;
        size_t count = u24_at(p, off + 1), entries = off + 4;
        if (count > (n - entries) / 8) return 0;
        int hit = 0;
        uint8_t vt = 0;
        size_t value_off = 0;
        uint32_t value = 0;
        for (size_t i = 0; i < count; i++) {
            size_t e = entries + i * 8;
            size_t kidx = u24_at(p, e);
            uint32_t koff;
            if (kidx >= nkeys || !u32_at(p, n, key_off + 4 + kidx * 4, &koff)) return 0;
            size_t s = key_off + koff;
            if (s >= n) return 0;
            size_t sl = strnlen((const char *)p + s, n - s);
            if (sl != len || memcmp(p + s, part, len)) continue;
            vt = p[e + 3];
            if (!u32_at(p, n, e + 4, &value)) return 0;
            value_off = e + 4;
            hit = 1;
            break;
        }
        if (!hit) return 0;
        if (!slash) {
            *type = vt;
            *voff = value_off;
            return 1;
        }
        if (vt != 0xc1 && vt != 0xc4) return 0;
        off = value;
        part = slash + 1;
    }
}

int get_f32(const uint8_t *p, size_t n, const char *path, float *v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd2) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

int get_s32(const uint8_t *p, size_t n, const char *path, int32_t *v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd1) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

static int set_f32(uint8_t *p, size_t n, const char *path, float v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd2) return 0;
    memcpy(p + off, &v, 4);
    return 1;
}

static int set_s32(uint8_t *p, size_t n, const char *path, int32_t v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd1) return 0;
    memcpy(p + off, &v, 4);
    return 1;
}

static int category_allowed(const char *cat) {
    if (!cat) return 0;
    for (int i = 0; static_categories[i]; i++)
        if (!strcmp(cat, static_categories[i])) return 1;
    return 0;
}

// One ActorInfo table with the preset applied; returns the number of fields written, or -1 when it is not a BYML v7
// table this code can read.
int draw_distance_patch_actor_table(void *data, size_t n, int preset) {
    uint8_t *p = data;
    if (preset < 1 || preset >= (int)(sizeof presets / sizeof *presets)) return 0;
    if (n < 16 || memcmp(p, "YB", 2) || ((unsigned)p[2] | (unsigned)p[3] << 8) != 7) return -1;

    float factor = presets[preset].factor;
    int changed = 0;

    // Root must be an array of actor records (NODE_ARRAY = 0xC0)
    uint32_t root_off;
    if (!u32_at(p, n, 12, &root_off)) return -1;
    if (root_off > n - 4 || p[root_off] != 0xc0) return -1;
    size_t count = u24_at(p, root_off + 1);
    size_t entries = root_off + 4;
    if (count > (n - entries) / 4) return -1;

    for (size_t i = 0; i < count; i++) {
        uint32_t entry_off;
        if (!u32_at(p, n, entries + i * 4, &entry_off)) continue;
        if (entry_off > n - 4 || (p[entry_off] != 0xc1 && p[entry_off] != 0xc4)) continue;

        // This actor record: look for Category, DisplayRadius, LoadRadius
        size_t rec_count = u24_at(p, entry_off + 1);
        size_t rec_entries = entry_off + 4;
        if (rec_count > (n - rec_entries) / 8) continue;

        const char *category = NULL;
        float display = 0, load = 0;
        size_t display_off = 0, load_off = 0;
        int has_display = 0, has_load = 0;

        for (size_t j = 0; j < rec_count; j++) {
            size_t e = rec_entries + j * 8;
            size_t kidx = u24_at(p, e);
            uint8_t vt = p[e + 3];
            uint32_t val;
            if (!u32_at(p, n, e + 4, &val)) continue;

            // Resolve key name
            uint32_t key_off;
            if (!u32_at(p, n, 4, &key_off)) continue;
            if (key_off > n - 4 || p[key_off] != 0xc2) continue;
            size_t nkeys = u24_at(p, key_off + 1);
            if (kidx >= nkeys) continue;
            uint32_t koff;
            if (!u32_at(p, n, key_off + 4 + kidx * 4, &koff)) continue;
            size_t s = key_off + koff;
            if (s >= n) continue;
            const char *key = (const char *)p + s;
            size_t sl = strnlen(key, n - s);

            if (!strcmp(key, "Category") && vt == 0xa0) {
                // String value is index into string table
                uint32_t str_off;
                if (!u32_at(p, n, 8, &str_off)) continue;
                if (str_off && str_off < n && p[str_off] == 0xc2) {
                    size_t nstr = u24_at(p, str_off + 1);
                    if (val < nstr) {
                        uint32_t stroff;
                        if (u32_at(p, n, str_off + 4 + val * 4, &stroff))
                            category = (const char *)p + str_off + stroff;
                    }
                }
            } else if (!strcmp(key, "DisplayRadius") && vt == 0xd2) {
                display = *((float *)&val);
                display_off = e + 4;
                has_display = 1;
            } else if (!strcmp(key, "LoadRadius") && vt == 0xd2) {
                load = *((float *)&val);
                load_off = e + 4;
                has_load = 1;
            }
        }

        if (!category_allowed(category)) continue;
        if (!has_display || !has_load || display <= 0.0f || load <= 0.0f) continue;

        float new_display = display * factor;
        if (new_display > MAX_DISPLAY_RADIUS) new_display = MAX_DISPLAY_RADIUS;
        if (new_display <= display) continue; // already at or beyond cap

        memcpy(p + display_off, &new_display, 4);
        changed++;

        float wanted_load = new_display + LOAD_MARGIN;
        float new_load = load;
        if (new_load < wanted_load) new_load = wanted_load;
        if (new_load > MAX_LOAD_RADIUS) new_load = MAX_LOAD_RADIUS;
        if (new_load > load) {
            memcpy(p + load_off, &new_load, 4);
            changed++;
        }
    }
    return changed;
}

// Pack/ResidentCommon.pack.zs: patch AreaMiddle0DistanceScale in each LOD profile table.
int draw_distance_patch_lod_pack(void *data, size_t n, int preset) {
    uint8_t *p = data;
    if (preset < 1 || preset >= (int)(sizeof presets / sizeof *presets)) return 0;
    if (n < 0x14 || memcmp(p, "SARC", 4)) return -1;

    uint16_t head, bom, count;
    uint32_t data_off;
    if (!u16_at(p, n, 4, &head) || !u16_at(p, n, 6, &bom) || bom != 0xfeff || !u32_at(p, n, 12, &data_off) ||
        data_off > n || head + 12u > n || memcmp(p + head, "SFAT", 4) || !u16_at(p, n, head + 6, &count))
        return -1;
    size_t sfnt = head + 12 + (size_t)count * 16;
    if (sfnt + 8 > n || memcmp(p + sfnt, "SFNT", 4)) return -1;
    size_t strings = sfnt + 8;
    int changed = 0;

    for (unsigned i = 0; i < count; i++) {
        size_t e = head + 12 + (size_t)i * 16;
        uint32_t attr, lo, hi;
        if (!u32_at(p, n, e + 4, &attr) || !u32_at(p, n, e + 8, &lo) || !u32_at(p, n, e + 12, &hi)) return -1;
        if (!(attr >> 24)) continue;
        size_t s = strings + (size_t)(attr & 0xffffff) * 4;
        if (s >= n) return -1;
        size_t sl = strnlen((const char *)p + s, n - s);
        // Only Component/LODParam/*.bgyml
        if (sl < 20 || memcmp(p + s, "Component/LODParam/", 19) != 0 ||
            sl < 6 || memcmp(p + s + sl - 6, ".bgyml", 6) != 0)
            continue;
        if (lo > hi || (size_t)hi > n - data_off) return -1;

        uint8_t *member = p + data_off + lo;
        size_t member_n = (size_t)(hi - lo);
        if (member_n < 16 || memcmp(member, "YB", 2) || ((unsigned)member[2] | (unsigned)member[3] << 8) != 7)
            continue;

        int32_t target = presets[preset].lod_scale;
        if (set_s32(member, member_n, "/AreaMiddle0DistanceScale", target))
            changed++;
    }
    return changed;
}

// The decompressed pack with its tables patched and compressed again with the game's dictionary: malloc'd bytes in
// *out. 0 keeps the game's pack, with the reason in the log.
int draw_distance_pack_build(const char *rel, int is_actor, const void *in, size_t n, const void *zsdic, size_t zsdic_n,
                             void **out, size_t *out_n) {
    int preset = draw_distance_preset();
    *out = NULL;
    if (!preset) return 0;
    int ok = 0;
    uint8_t *dics = NULL, *raw = NULL;
    ZSTD_DDict *dd = NULL;
    ZSTD_CDict *cd = NULL;
    void *z = NULL;

    // Decompress the zsdic frame to get the dictionary
    const char *dic_name = is_actor ? "zs.zsdic" : "pack.zsdic";
    unsigned long long dn = ZSTD_getFrameContentSize(zsdic, zsdic_n);
    size_t dic_at, dic_n;
    if (dn == ZSTD_CONTENTSIZE_UNKNOWN || dn == ZSTD_CONTENTSIZE_ERROR || dn > MAX_RAW || !(dics = malloc((size_t)dn)) ||
        ZSTD_decompress(dics, (size_t)dn, zsdic, zsdic_n) != dn ||
        !sarc_member(dics, (size_t)dn, dic_name, &dic_at, &dic_n)) {
        rt_log("draw_distance: no %s in %s; distances stay the game's", dic_name, ZSDIC);
        goto done;
    }

    unsigned long long rn = ZSTD_getFrameContentSize(in, n);
    unsigned id = ZSTD_getDictID_fromFrame(in, n);

    dd = ZSTD_createDDict(dics + dic_at, dic_n);
    if (!dd || id != ZSTD_getDictID_fromDDict(dd) || rn == ZSTD_CONTENTSIZE_UNKNOWN || rn == ZSTD_CONTENTSIZE_ERROR ||
        rn > MAX_RAW || !(raw = malloc((size_t)rn))) {
        rt_log("draw_distance: %s is not a %s frame with a size; distances stay the game's", rel, dic_name);
        goto done;
    }

    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    size_t got = dctx ? ZSTD_decompress_usingDDict(dctx, raw, (size_t)rn, in, n, dd) : 0;
    ZSTD_freeDCtx(dctx);

    int fields = 0;
    if (got == rn) {
        if (is_actor) {
            fields = draw_distance_patch_actor_table(raw, (size_t)rn, preset);
        } else {
            fields = draw_distance_patch_lod_pack(raw, (size_t)rn, preset);
        }
    }

    if (fields <= 0) {
        rt_log("draw_distance: %s: no distance or LOD table this build knows; the game's values stay", rel);
        goto done;
    }

    cd = ZSTD_createCDict(dics + dic_at, dic_n, 15);
    size_t cap = ZSTD_compressBound((size_t)rn), zn = 0;
    ZSTD_CCtx *cctx = cd ? ZSTD_createCCtx() : NULL;
    if (cctx && (z = malloc(cap))) zn = ZSTD_compress_usingCDict(cctx, z, cap, raw, (size_t)rn, cd);
    ZSTD_freeCCtx(cctx);
    if (!z || !zn || ZSTD_isError(zn)) {
        rt_log("draw_distance: %s cannot be compressed again; distances stay the game's", rel);
        goto done;
    }

    *out = z;
    *out_n = zn;
    z = NULL;
    ok = 1;
    rt_log("draw_distance: %s: %d values, preset %s (TOTK_DRAW_DISTANCE)", rel, fields, preset_names[preset]);

done:
    free(z);
    free(raw);
    free(dics);
    ZSTD_freeDDict(dd);
    ZSTD_freeCDict(cd);
    return ok;
}