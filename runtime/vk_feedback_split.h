// Pure splitting and DAG-layering helpers for overlapping G-buffer decal pieces within one indexed draw.
// Needs neither a Vulkan device nor any game data so tests/feedback_split_check.py can compile and verify it directly.
#ifndef TOTK_VK_FEEDBACK_SPLIT_H
#define TOTK_VK_FEEDBACK_SPLIT_H

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
    FBS_MAX_LAYERS = 1024,
    FBS_MAX_TRIS = 1 << 16,
    FBS_UNWATCHED_TRIS = 1 << 12,
    FBS_EPS_DIV = 2048,
    FBS_GRID_DIM = 32,
    FBS_GRID_CELLS = FBS_GRID_DIM * FBS_GRID_DIM,
    FBS_GRID_THRESHOLD = 256,
    FBS_OVERFLOW_CELLS = 16
};

// Reusable scratch storage owned by the shared feedback_split mutex (never used concurrently).
typedef struct {
    uint32_t *ix;            // local copy of raw vertex indices (size >= ix_cap)
    uint32_t ix_cap;
    uint32_t *par, *tri;     // union-find parent and index->node arrays (size >= uf_cap)
    uint32_t uf_cap;
    uint32_t *key, *node;    // open-addressing hash table (size >= hash_cap, power of 2)
    uint32_t hash_cap;
    uint32_t *run_end, *run_comp, *run_layer, *run_stamp;   // per-run arrays (size >= run_cap)
    float (*box)[6];
    uint32_t run_cap;
    uint32_t *g_run, *g_next;   // spatial grid linked-list nodes (size >= gnode_cap)
    uint32_t gnode_cap;
    uint32_t *layer_cnt, *layer_cur;   // counting sort arrays (size >= FBS_MAX_LAYERS)
    void *reord;             // temporary host buffer for reordered indices (bytes >= reord_cap)
    size_t reord_cap;
} FbsScratch;

static inline int fbs_grow_u32(uint32_t **p, uint32_t *cap, uint32_t need) {
    if (need <= *cap) return 1;
    uint32_t nc = *cap ? *cap : 256;
    while (nc < need) nc = nc < (1u << 30) ? nc * 2 : need;
    uint32_t *np = realloc(*p, sizeof *np * nc);
    if (!np) return 0;
    *p = np, *cap = nc;
    return 1;
}

static inline int fbs_ensure_runs(FbsScratch *sc, uint32_t ntri) {
    if (ntri <= sc->run_cap) return 1;
    uint32_t nc = sc->run_cap ? sc->run_cap : 256;
    while (nc < ntri) nc = nc < (1u << 30) ? nc * 2 : ntri;
    uint32_t *re = realloc(sc->run_end, sizeof *re * nc);
    if (re) sc->run_end = re;
    uint32_t *rc = realloc(sc->run_comp, sizeof *rc * nc);
    if (rc) sc->run_comp = rc;
    uint32_t *rl = realloc(sc->run_layer, sizeof *rl * nc);
    if (rl) sc->run_layer = rl;
    uint32_t *rs = realloc(sc->run_stamp, sizeof *rs * nc);
    if (rs) sc->run_stamp = rs;
    float (*bx)[6] = realloc(sc->box, sizeof *bx * nc);
    if (bx) sc->box = bx;
    if (!re || !rc || !rl || !rs || !bx) return 0;
    sc->run_cap = nc;
    return 1;
}

static inline int fbs_ensure_reord(FbsScratch *sc, size_t bytes) {
    if (bytes <= sc->reord_cap) return 1;
    size_t nc = sc->reord_cap ? sc->reord_cap : 4096;
    while (nc < bytes) nc *= 2;
    void *np = realloc(sc->reord, nc);
    if (!np) return 0;
    sc->reord = np, sc->reord_cap = nc;
    return 1;
}

static inline int fbs_ensure_gnode(FbsScratch *sc, uint32_t need) {
    if (need <= sc->gnode_cap) return 1;
    uint32_t nc = sc->gnode_cap ? sc->gnode_cap : 4096;
    while (nc < need) nc = nc < (1u << 30) ? nc * 2 : need;
    uint32_t *gr = realloc(sc->g_run, sizeof *gr * nc);
    if (gr) sc->g_run = gr;
    uint32_t *gn = realloc(sc->g_next, sizeof *gn * nc);
    if (gn) sc->g_next = gn;
    if (!gr || !gn) return 0;
    sc->gnode_cap = nc;
    return 1;
}

static inline void fbs_scratch_free(FbsScratch *sc) {
    free(sc->ix);
    free(sc->par);
    free(sc->tri);
    free(sc->key);
    free(sc->node);
    free(sc->run_end);
    free(sc->run_comp);
    free(sc->run_layer);
    free(sc->run_stamp);
    free(sc->box);
    free(sc->g_run);
    free(sc->g_next);
    free(sc->layer_cnt);
    free(sc->layer_cur);
    free(sc->reord);
    memset(sc, 0, sizeof *sc);
}

static inline uint32_t fbs_hash_slot(uint32_t v, int shift) {
    return (uint32_t)((uint64_t)v * 0x9E3779B97F4A7C15ull >> shift);
}

static inline uint32_t fbs_find_root(uint32_t *par, uint32_t a) {
    while (par[a] != a) a = par[a] = par[par[a]];
    return a;
}

// Single-pass copy of raw guest indices (itype: 0=u8, 1=u16, 2=u32) into sc->ix[], computing min/max with base_vertex.
// Returns 0 on OOM or negative vertex index. Live guest memory is never read again after this returns.
static inline int fbs_copy_indices(FbsScratch *sc, const void *ib, int itype, uint32_t n, int32_t base_vertex,
                                   int64_t *out_min, int64_t *out_max) {
    if (!fbs_grow_u32(&sc->ix, &sc->ix_cap, n)) return 0;
    int64_t min_v = INT64_MAX, max_v = INT64_MIN;
    uint32_t *dst = sc->ix;
    if (itype == 0) {
        const uint8_t *p = (const uint8_t *)ib;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = p[i];
            dst[i] = v;
            int64_t vi = (int64_t)v + base_vertex;
            if (vi < min_v) min_v = vi;
            if (vi > max_v) max_v = vi;
        }
    } else if (itype == 1) {
        const uint16_t *p = (const uint16_t *)ib;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = p[i];
            dst[i] = v;
            int64_t vi = (int64_t)v + base_vertex;
            if (vi < min_v) min_v = vi;
            if (vi > max_v) max_v = vi;
        }
    } else {
        const uint32_t *p = (const uint32_t *)ib;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t v = p[i];
            dst[i] = v;
            int64_t vi = (int64_t)v + base_vertex;
            if (vi < min_v) min_v = vi;
            if (vi > max_v) max_v = vi;
        }
    }
    if (min_v < 0) return 0;
    *out_min = min_v, *out_max = max_v;
    return 1;
}

static inline int fbs_ensure_uf(FbsScratch *sc, uint32_t need) {
    if (need <= sc->uf_cap) return 1;
    uint32_t nc = sc->uf_cap ? sc->uf_cap : 256;
    while (nc < need) nc = nc < (1u << 30) ? nc * 2 : need;
    uint32_t *p = realloc(sc->par, sizeof *p * nc);
    if (p) sc->par = p;
    uint32_t *t = realloc(sc->tri, sizeof *t * nc);
    if (t) sc->tri = t;
    if (!p || !t) return 0;
    sc->uf_cap = nc;
    return 1;
}

static inline int fbs_ensure_hash(FbsScratch *sc, uint32_t need) {
    if (need <= sc->hash_cap) return 1;
    uint32_t nc = sc->hash_cap ? sc->hash_cap : 512;
    while (nc < need) nc = nc < (1u << 30) ? nc * 2 : need;
    uint32_t *k = realloc(sc->key, sizeof *k * nc);
    if (k) sc->key = k;
    uint32_t *nd = realloc(sc->node, sizeof *nd * nc);
    if (nd) sc->node = nd;
    if (!k || !nd) return 0;
    sc->hash_cap = nc;
    return 1;
}

// Groups the ntri triangles in sc->ix[0..3*ntri) into runs of connected pieces (shared vertex indices) in draw order.
// Writes exclusive end triangle indices into sc->run_end[] and component roots into sc->run_comp[].
// Returns the number of runs, or 0 on OOM.
static inline uint32_t fbs_piece_runs(FbsScratch *sc, uint32_t ntri) {
    uint32_t n = 3 * ntri, hn = 1;
    while (hn < 2 * n) hn <<= 1;
    if (!fbs_ensure_uf(sc, n) || !fbs_ensure_hash(sc, hn) || !fbs_ensure_runs(sc, ntri))
        return 0;
    int shift = 64 - __builtin_ctz(hn);
    uint32_t *key = sc->key, *node = sc->node, *par = sc->par, *tri = sc->tri;
    const uint32_t *ix = sc->ix;
    memset(node, 0xff, sizeof *node * hn);
    uint32_t nodes = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = ix[i], h = fbs_hash_slot(v, shift);
        while (node[h] != UINT32_MAX && key[h] != v) h = (h + 1) & (hn - 1);
        if (node[h] == UINT32_MAX) key[h] = v, node[h] = nodes, par[nodes] = nodes, nodes++;
        tri[i] = node[h];
    }
    for (uint32_t t = 0; t < ntri; t++) {
        uint32_t a = fbs_find_root(par, tri[3 * t]);
        for (int k = 1; k < 3; k++) {
            uint32_t b = fbs_find_root(par, tri[3 * t + k]);
            if (a != b) par[b] = a;
        }
    }
    uint32_t runs = 0;
    for (uint32_t t = 1; t <= ntri; t++) {
        uint32_t c = fbs_find_root(par, tri[3 * t - 3]);
        if (t < ntri && fbs_find_root(par, tri[3 * t]) == c) continue;
        sc->run_comp[runs] = c, sc->run_end[runs++] = t;
    }
    return runs;
}

static inline float fbs_half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    if (e == 0) return m ? (s ? -1.0f : 1.0f) * (float)m * (1.0f / 16777216.0f) : 0.0f;
    uint32_t u = e == 31 ? (s | (255u << 23) | (m << 13)) : (s | ((e + 112) << 23) | (m << 13));
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

// Byte size of 3 position components for the NVN vertex formats supported by fbs_decode_pos3.
static inline uint32_t fbs_pos_attr_bytes(uint32_t fmt) {
    switch (fmt) {
    case 0x22: case 0x2e: return 12;
    case 0x1d: case 0x29: case 0x1e: case 0x2a: case 0x20: case 0x2c: case 0x1f: case 0x2b: case 0x21: case 0x2d:
        return 6;
    default: return 0;
    }
}

static inline int fbs_decode_pos3(const uint8_t *p, uint32_t fmt, float out[3]) {
    switch (fmt) {
    case 0x22: case 0x2e:
        memcpy(out, p, 12);
        break;
    case 0x1d: case 0x29: {
        uint16_t h[3];
        memcpy(h, p, 6);
        out[0] = fbs_half_to_float(h[0]), out[1] = fbs_half_to_float(h[1]), out[2] = fbs_half_to_float(h[2]);
        break;
    }
    case 0x1e: case 0x2a: case 0x20: case 0x2c: {
        uint16_t u[3];
        memcpy(u, p, 6);
        out[0] = (float)u[0], out[1] = (float)u[1], out[2] = (float)u[2];
        break;
    }
    case 0x1f: case 0x2b: case 0x21: case 0x2d: {
        int16_t s[3];
        memcpy(s, p, 6);
        out[0] = (float)s[0], out[1] = (float)s[1], out[2] = (float)s[2];
        break;
    }
    default:
        return 0;
    }
    for (int c = 0; c < 3; c++)
        if (!(out[c] == out[c]) || out[c] > 1e30f || out[c] < -1e30f) return 0;
    return 1;
}

// Whether axis-aligned boxes a and b (min x, y, z then max x, y, z) may hold a point of both pieces: along a flat axis
// (extent <= eps) allow separation up to eps; along a thick axis require strict overlap (touching on a plane shares
// only an edge that the rasterizer assigns to one triangle).
static inline int fbs_boxes_meet(const float *a, const float *b, float eps) {
    for (int c = 0; c < 3; c++) {
        if (a[3 + c] - a[c] <= eps || b[3 + c] - b[c] <= eps) {
            if (a[c] > b[3 + c] + eps || b[c] > a[3 + c] + eps) return 0;
        } else if (a[c] >= b[3 + c] || b[c] >= a[3 + c]) {
            return 0;
        }
    }
    return 1;
}

// Computes the overlap DAG longest-path layer for each run in draw order: for every q < r with comp[q] != comp[r] and
// boxes_meet(box[r], box[q], eps), layer[r] >= layer[q] + 1.
// Uses a 32x32 uniform spatial grid over the two widest axes when nruns > FBS_GRID_THRESHOLD.
// Returns the number of layers (1 + max layer), sets *out_monotonic to 1 if layer[] is non-decreasing, or returns 0 on OOM.
static inline uint32_t fbs_layer_runs(FbsScratch *sc, uint32_t nruns, const float all[6], float eps, int *out_monotonic) {
    const uint32_t *comp = sc->run_comp;
    const float (*box)[6] = sc->box;
    uint32_t *layer = sc->run_layer;
    uint32_t max_layer = 0;
    int mono = 1;

    if (nruns <= FBS_GRID_THRESHOLD) {
        for (uint32_t r = 0; r < nruns; r++) {
            uint32_t lay = 0;
            for (uint32_t q = 0; q < r; q++) {
                if (comp[q] != comp[r] && fbs_boxes_meet(box[r], box[q], eps)) {
                    uint32_t cand = layer[q] + 1;
                    if (cand > lay) lay = cand;
                }
            }
            layer[r] = lay;
            if (r && lay < layer[r - 1]) mono = 0;
            if (lay > max_layer) max_layer = lay;
        }
        *out_monotonic = mono;
        return max_layer + 1;
    }

    // Choose the two axes with the largest extents for the 2D uniform grid.
    float ext[3] = {all[3] - all[0], all[4] - all[1], all[5] - all[2]};
    int ax0 = 0, ax1 = 1;
    if (ext[2] > ext[ax0]) ax1 = ax0, ax0 = 2;
    else if (ext[2] > ext[ax1]) ax1 = 2;
    if (ext[ax1] > ext[ax0]) { int t = ax0; ax0 = ax1; ax1 = t; }
    float min0 = all[ax0], span0 = ext[ax0] > 1e-6f ? ext[ax0] : 1.0f;
    float min1 = all[ax1], span1 = ext[ax1] > 1e-6f ? ext[ax1] : 1.0f;
    float inv0 = (float)FBS_GRID_DIM / span0;
    float inv1 = (float)FBS_GRID_DIM / span1;

    uint32_t heads[FBS_GRID_CELLS];
    memset(heads, 0xff, sizeof heads);
    uint32_t overflow = UINT32_MAX;
    uint32_t gused = 0;
    memset(sc->run_stamp, 0, sizeof *sc->run_stamp * nruns);
    uint32_t *stamp = sc->run_stamp;
    uint32_t cur_stamp = 0;

    for (uint32_t r = 0; r < nruns; r++) {
        const float *br = box[r];
        int c0 = (int)floorf((br[ax0] - eps - min0) * inv0);
        int c1 = (int)floorf((br[3 + ax0] + eps - min0) * inv0);
        int d0 = (int)floorf((br[ax1] - eps - min1) * inv1);
        int d1 = (int)floorf((br[3 + ax1] + eps - min1) * inv1);
        if (c0 < 0) c0 = 0;
        if (c1 >= FBS_GRID_DIM) c1 = FBS_GRID_DIM - 1;
        if (d0 < 0) d0 = 0;
        if (d1 >= FBS_GRID_DIM) d1 = FBS_GRID_DIM - 1;
        if (c1 < c0) c0 = c1 = 0;
        if (d1 < d0) d0 = d1 = 0;

        if (++cur_stamp == 0) {
            memset(stamp, 0, sizeof *stamp * nruns);
            cur_stamp = 1;
        }
        uint32_t lay = 0;
        for (uint32_t ni = overflow; ni != UINT32_MAX; ni = sc->g_next[ni]) {
            uint32_t q = sc->g_run[ni];
            stamp[q] = cur_stamp;
            if (comp[q] != comp[r] && fbs_boxes_meet(br, box[q], eps)) {
                uint32_t cand = layer[q] + 1;
                if (cand > lay) lay = cand;
            }
        }
        for (int cy = d0; cy <= d1; cy++) {
            int row = cy * FBS_GRID_DIM;
            for (int cx = c0; cx <= c1; cx++) {
                for (uint32_t ni = heads[row + cx]; ni != UINT32_MAX; ni = sc->g_next[ni]) {
                    uint32_t q = sc->g_run[ni];
                    if (stamp[q] == cur_stamp) continue;
                    stamp[q] = cur_stamp;
                    if (comp[q] != comp[r] && fbs_boxes_meet(br, box[q], eps)) {
                        uint32_t cand = layer[q] + 1;
                        if (cand > lay) lay = cand;
                    }
                }
            }
        }
        layer[r] = lay;
        if (r && lay < layer[r - 1]) mono = 0;
        if (lay > max_layer) max_layer = lay;

        int cells = (c1 - c0 + 1) * (d1 - d0 + 1);
        if (cells > FBS_OVERFLOW_CELLS) {
            if (!fbs_ensure_gnode(sc, gused + 1)) return 0;
            sc->g_run[gused] = r, sc->g_next[gused] = overflow, overflow = gused++;
        } else {
            if (!fbs_ensure_gnode(sc, gused + (uint32_t)cells)) return 0;
            for (int cy = d0; cy <= d1; cy++) {
                int row = cy * FBS_GRID_DIM;
                for (int cx = c0; cx <= c1; cx++) {
                    sc->g_run[gused] = r, sc->g_next[gused] = heads[row + cx], heads[row + cx] = gused++;
                }
            }
        }
    }
    *out_monotonic = mono;
    return max_layer + 1;
}

// Builds cumulative triangle end offsets per layer into out_ends[0..nlayers-1].
// When monotonic is nonzero, collapses runs in draw order without reordering indices (*out_bytes = 0).
// Otherwise stable-counting-sorts triangles by layer into sc->reord (uint16 for itype 0/1, uint32 for itype 2).
// Returns 0 on OOM.
static inline int fbs_build_layers(FbsScratch *sc, uint32_t nruns, uint32_t nlayers, int monotonic, int itype,
                                   uint32_t *out_ends, size_t *out_bytes) {
    if (nlayers == 0 || nlayers > FBS_MAX_LAYERS) return 0;
    if (monotonic) {
        for (uint32_t l = 0; l < nlayers; l++) out_ends[l] = 0;
        for (uint32_t r = 0; r < nruns; r++) out_ends[sc->run_layer[r]] = sc->run_end[r];
        for (uint32_t l = 1; l < nlayers; l++)
            if (out_ends[l] < out_ends[l - 1]) out_ends[l] = out_ends[l - 1];
        *out_bytes = 0;
        return 1;
    }
    if (!sc->layer_cnt) {
        sc->layer_cnt = malloc(sizeof *sc->layer_cnt * FBS_MAX_LAYERS);
        sc->layer_cur = malloc(sizeof *sc->layer_cur * FBS_MAX_LAYERS);
        if (!sc->layer_cnt || !sc->layer_cur) return 0;
    }
    uint32_t *cnt = sc->layer_cnt, *cur = sc->layer_cur;
    memset(cnt, 0, sizeof *cnt * nlayers);
    for (uint32_t r = 0, start = 0; r < nruns; start = sc->run_end[r++])
        cnt[sc->run_layer[r]] += sc->run_end[r] - start;
    uint32_t off = 0;
    for (uint32_t l = 0; l < nlayers; l++) {
        cur[l] = off;
        off += cnt[l];
        out_ends[l] = off;
    }
    size_t elem = itype == 2 ? 4 : 2;
    size_t bytes = (size_t)off * 3 * elem;
    if (!fbs_ensure_reord(sc, bytes)) return 0;
    const uint32_t *ix = sc->ix;
    if (elem == 2) {
        uint16_t *dst = (uint16_t *)sc->reord;
        for (uint32_t r = 0, start = 0; r < nruns; start = sc->run_end[r++]) {
            uint32_t l = sc->run_layer[r];
            uint32_t ntri_r = sc->run_end[r] - start;
            uint32_t d = cur[l] * 3, s = start * 3, m = ntri_r * 3;
            for (uint32_t i = 0; i < m; i++) dst[d + i] = (uint16_t)ix[s + i];
            cur[l] += ntri_r;
        }
    } else {
        uint32_t *dst = (uint32_t *)sc->reord;
        for (uint32_t r = 0, start = 0; r < nruns; start = sc->run_end[r++]) {
            uint32_t l = sc->run_layer[r];
            uint32_t ntri_r = sc->run_end[r] - start;
            memcpy(dst + cur[l] * 3, ix + start * 3, (size_t)ntri_r * 3 * sizeof *dst);
            cur[l] += ntri_r;
        }
    }
    *out_bytes = bytes;
    return 1;
}

#endif
