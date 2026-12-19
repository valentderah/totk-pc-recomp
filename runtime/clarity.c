// Clarity: TOTK_CLARITY (off, subtle, balanced or crystal, read at start) moves the open world's and the caves' fog
// further out and lowers their volumetric fog and bloom, with the presets of the Clarity Patcher for the game's own
// files. The values live in the BYML v7 tables of Pack/EnvPalette.pack.zs and Pack/CavePalette.pack.zs (the open
// world and the caves). A float sits in its entry, so a table keeps its size; the archive is recompressed with the
// game's own pack.zsdic dictionary (Pack/ZsDic.pack.zs), and romfs.c serves it in place of the original
// (clarity_overlay).
//
// The presets multiply the values the game ships, the same factors the Clarity Patcher writes into the files:
// fog_end and fog_start scale the distances (the cave fog start stays where the game put it), yfog_alpha,
// volume_mask and bloom scale their value. FogEnd keeps at least 10 units beyond FogStart, and a FogStart of 0 stays 0
// so only the fog's far end moves. A table without a field keeps its own shape.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "cfg.h"
#include "host.h"

#define MAX_RAW (64u << 20)
#define FOG_GAP 10.0f
#define ZSDIC "Pack/ZsDic.pack.zs"

typedef struct { float fog_end, fog_start, yfog_alpha, volume_mask, bloom; } EnvMul;
typedef struct { float fog_end, volume_mask, bloom; } CaveMul;

// The Clarity Patcher's presets (clarity_patcher.py, PRESETS). Index 0 is off.
static const EnvMul env_mul[] = {
    {1.0f, 1.0f, 1.0f, 1.0f, 1.0f},
    {1.75f, 1.25f, 0.58f, 0.65f, 0.72f},
    {2.4f, 1.5f, 0.42f, 0.52f, 0.50f},
    {5.0f, 2.5f, 0.15f, 0.25f, 0.35f},
};
static const CaveMul cave_mul[] = {
    {1.0f, 1.0f, 1.0f},
    {1.5f, 0.70f, 0.75f},
    {2.0f, 0.52f, 0.55},
    {3.0f, 0.30f, 0.40},
};
static const char *const preset_names[] = {"off", "subtle", "balanced", "crystal"};

// The preset the settings name now; 0 (off) for "off" and for a value the menu cannot write.
int clarity_preset(void) {
    const char *v = cfg_value("TOTK_CLARITY");
    if (!v) return 0;
    for (int i = 1; i < (int)(sizeof preset_names / sizeof *preset_names); i++)
        if (!strcmp(v, preset_names[i])) return i;
    return 0;
}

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

// SARC member `name` of the archive p[0..n): its start and size; 0 when it is not there. The layout is the one
// camera_speed.c reads (SFAT entries of 16 bytes, 4-byte aligned names in SFNT, data at the header's offset).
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

// ---- BYML v7 (the format of the palette tables; byml_v7.py in the Clarity Patcher)

// (type, offset of the entry's value) of the field at the slash separated path, or 0. The key table and every entry
// stay inside the file.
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

static int get_f32(const uint8_t *p, size_t n, const char *path, float *v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd2) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

int clarity_get_f32(const void *data, size_t n, const char *path, float *v) {
    return get_f32(data, n, path, v);
}

static int set_f32(uint8_t *p, size_t n, const char *path, float v) {
    uint8_t type;
    size_t off;
    if (!byml_leaf(p, n, path, &type, &off) || type != 0xd2) return 0;
    memcpy(p + off, &v, 4);
    return 1;
}

static int first_path(const uint8_t *p, size_t n, const char *const *paths, int count, float *v, const char **which) {
    for (int i = 0; i < count; i++)
        if (get_f32(p, n, paths[i], v)) {
            *which = paths[i];
            return 1;
        }
    return 0;
}

// One palette table with the preset applied; the number of values written, or -1 when it is not a BYML v7 table.
int clarity_patch_table(void *data, size_t n, int preset, int cave) {
    uint8_t *p = data;
    if (preset < 1 || preset >= (int)(sizeof env_mul / sizeof *env_mul)) return 0;
    if (n < 16 || memcmp(p, "YB", 2) || ((unsigned)p[2] | (unsigned)p[3] << 8) != 7) return -1;
    const float k_end = cave ? cave_mul[preset].fog_end : env_mul[preset].fog_end;
    const float k_start = cave ? 1.0f : env_mul[preset].fog_start;
    int changed = 0, has_end, has_start;
    float fog_end = 0, fog_start = 0, v;
    has_end = get_f32(p, n, "/FogEnd", &fog_end);
    has_start = get_f32(p, n, "/FogStart", &fog_start);
    if (has_end) {
        float end = fog_end * k_end, start = has_start ? fog_start * k_start : 0.0f;
        if (has_start && fog_start != 0.0f && end < start + FOG_GAP) end = start + FOG_GAP;
        if (end < FOG_GAP) end = FOG_GAP;
        changed += set_f32(p, n, "/FogEnd", end);
        if (has_start) changed += set_f32(p, n, "/FogStart", start);
    }
    if (!cave && get_f32(p, n, "/YFogColor/A", &v)) {
        v = v * env_mul[preset].yfog_alpha;
        changed += set_f32(p, n, "/YFogColor/A", v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v);
    }
    static const char *const env_vol[] = {"/VolumeMaskIntensity", "/CalcVolumeMaskIntencity"};
    static const char *const cave_vol[] = {"/CalcVolumeMaskIntencity", "/VolumeMaskIntensity"};
    static const char *const env_bloom[] = {"/BloomIntensity", "/BloomIntencity"};
    static const char *const cave_bloom[] = {"/BloomIntencity", "/BloomIntensity"};
    const char *which;
    if (first_path(p, n, cave ? cave_vol : env_vol, 2, &v, &which)) {
        v *= cave ? cave_mul[preset].volume_mask : env_mul[preset].volume_mask;
        changed += set_f32(p, n, which, v < 0.0f ? 0.0f : v);
    }
    if (first_path(p, n, cave ? cave_bloom : env_bloom, 2, &v, &which)) {
        v *= cave ? cave_mul[preset].bloom : env_mul[preset].bloom;
        changed += set_f32(p, n, which, v < 0.0f ? 0.0f : v);
    }
    return changed;
}

// The .bgyml members of the SARC pack p[0..n) patched in place: the fields written, or -1 when the archive is not
// a SARC this code can walk (the caller then serves the original). The first pass checks every member's extent so a
// broken archive is never served half patched.
static int clarity_patch_pack(void *data, size_t n, int preset, int cave, int *tables) {
    uint8_t *p = data;
    uint16_t head, bom, count;
    uint32_t data_off;
    *tables = 0;
    if (n < 0x14 || memcmp(p, "SARC", 4)) return -1;
    if (!u16_at(p, n, 4, &head) || !u16_at(p, n, 6, &bom) || bom != 0xfeff || !u32_at(p, n, 12, &data_off) ||
        data_off > n || head + 12u > n || memcmp(p + head, "SFAT", 4) || !u16_at(p, n, head + 6, &count))
        return -1;
    size_t sfnt = head + 12 + (size_t)count * 16;
    if (sfnt + 8 > n || memcmp(p + sfnt, "SFNT", 4)) return -1;
    size_t strings = sfnt + 8;
    for (unsigned pass = 0; pass < 2; pass++) {
        int changed = 0;
        for (unsigned i = 0; i < count; i++) {
            size_t e = head + 12 + (size_t)i * 16;
            uint32_t attr, lo, hi;
            if (!u32_at(p, n, e + 4, &attr) || !u32_at(p, n, e + 8, &lo) || !u32_at(p, n, e + 12, &hi)) return -1;
            if (!(attr >> 24)) continue;
            size_t s = strings + (size_t)(attr & 0xffffff) * 4;
            if (s >= n) return -1;
            size_t sl = strnlen((const char *)p + s, n - s);
            if (sl < 6 || memcmp(p + s + sl - 6, ".bgyml", 6)) continue;
            if (lo > hi || (size_t)hi > n - data_off) return -1;
            if (pass) {
                int got = clarity_patch_table(p + data_off + lo, (size_t)(hi - lo), preset, cave);
                if (got < 0) continue;   // a member this build's tables do not use
                if (got > 0) (*tables)++;
                changed += got;
            }
        }
        if (pass) return changed;
    }
    return 0;
}

// The decompressed pack with its tables patched and compressed again with the game's dictionary: malloc'd bytes in
// *out. 0 keeps the game's pack, with the reason in the log.
int clarity_pack_build(const char *rel, int cave, const void *in, size_t n, const void *zsdic, size_t zsdic_n,
                       void **out, size_t *out_n) {
    int preset = clarity_preset();
    *out = NULL;
    if (!preset) return 0;
    int ok = 0;
    uint8_t *dics = NULL, *raw = NULL;
    ZSTD_DDict *dd = NULL;
    ZSTD_CDict *cd = NULL;
    void *z = NULL;
    unsigned long long dn = ZSTD_getFrameContentSize(zsdic, zsdic_n);
    size_t dic_at, dic_n;
    if (dn == ZSTD_CONTENTSIZE_UNKNOWN || dn == ZSTD_CONTENTSIZE_ERROR || dn > MAX_RAW || !(dics = malloc((size_t)dn)) ||
        ZSTD_decompress(dics, (size_t)dn, zsdic, zsdic_n) != dn ||
        !sarc_member(dics, (size_t)dn, "pack.zsdic", &dic_at, &dic_n)) {
        rt_log("clarity: no pack.zsdic in %s; the fog and bloom stay the game's", ZSDIC);
        goto done;
    }
    unsigned long long rn = ZSTD_getFrameContentSize(in, n);
    unsigned id = ZSTD_getDictID_fromFrame(in, n);
    dd = ZSTD_createDDict(dics + dic_at, dic_n);
    if (!dd || id != ZSTD_getDictID_fromDDict(dd) || rn == ZSTD_CONTENTSIZE_UNKNOWN || rn == ZSTD_CONTENTSIZE_ERROR ||
        rn > MAX_RAW || !(raw = malloc((size_t)rn))) {
        rt_log("clarity: %s is not a pack.zsdic frame with a size; the fog and bloom stay the game's", rel);
        goto done;
    }
    ZSTD_DCtx *dctx = ZSTD_createDCtx();
    size_t got = dctx ? ZSTD_decompress_usingDDict(dctx, raw, (size_t)rn, in, n, dd) : 0;
    ZSTD_freeDCtx(dctx);
    int tables = 0;
    int fields = got == rn ? clarity_patch_pack(raw, (size_t)rn, preset, cave, &tables) : -1;
    if (fields <= 0) {
        rt_log("clarity: %s: no fog or bloom table this build knows; the game's values stay", rel);
        goto done;
    }
    cd = ZSTD_createCDict(dics + dic_at, dic_n, 15);
    size_t cap = ZSTD_compressBound((size_t)rn), zn = 0;
    ZSTD_CCtx *cctx = cd ? ZSTD_createCCtx() : NULL;
    if (cctx && (z = malloc(cap))) zn = ZSTD_compress_usingCDict(cctx, z, cap, raw, (size_t)rn, cd);
    ZSTD_freeCCtx(cctx);
    if (!z || !zn || ZSTD_isError(zn)) {
        rt_log("clarity: %s cannot be compressed again; the fog and bloom stay the game's", rel);
        goto done;
    }
    *out = z;
    *out_n = zn;
    z = NULL;
    ok = 1;
    rt_log("clarity: %s: %d values in %d tables, preset %s (TOTK_CLARITY)", rel, fields, tables, preset_names[preset]);
done:
    free(z);
    free(raw);
    free(dics);
    ZSTD_freeDDict(dd);
    ZSTD_freeCDict(cd);
    return ok;
}
