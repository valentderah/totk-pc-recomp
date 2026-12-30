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
    FBS_GRID_CELLS = 1 << 15,
    FBS_GRID_THRESHOLD = 256,
    FBS_OVERFLOW_CELLS = 27,
    FBS_NEAR_DIV = 64,               // surfaces further apart than extent / 64 are not layers of one surface
    FBS_SURFACE_TESTS = 1 << 20      // triangle box tests of one mesh before the piece boxes decide alone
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
    float (*tri_pos)[3][3], (*tri_nrm)[3];   // each triangle's corners and unit normal, 0 without an area
    uint32_t tri_cap;
    uint32_t *g_run, *g_next;   // spatial grid linked-list nodes (size >= gnode_cap)
    uint32_t gnode_cap;
    uint32_t *g_head;        // first node of each grid cell (size >= ghead_cap)
    uint32_t ghead_cap;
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

static inline int fbs_ensure_tris(FbsScratch *sc, uint32_t ntri) {
    if (ntri <= sc->tri_cap) return 1;
    uint32_t nc = sc->tri_cap ? sc->tri_cap : 256;
    while (nc < ntri) nc *= 2;
    void *p = realloc(sc->tri_pos, sizeof *sc->tri_pos * nc);
    if (p) sc->tri_pos = p;
    void *n = realloc(sc->tri_nrm, sizeof *sc->tri_nrm * nc);
    if (n) sc->tri_nrm = n;
    if (!p || !n) return 0;
    sc->tri_cap = nc;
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
    free(sc->tri_pos);
    free(sc->tri_nrm);
    free(sc->g_run);
    free(sc->g_next);
    free(sc->g_head);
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

// Whether a format fbs_decode_pos3 reads holds real distances. Integer positions come out raw, and a shader may scale
// each axis differently, which bends the angles and distances the surface test measures.
static inline int fbs_pos_float(uint32_t fmt) { return fmt == 0x22 || fmt == 0x2e || fmt == 0x1d || fmt == 0x29; }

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

static inline float fbs_dot(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// Unit normal of (b - a) x (c - a); 0 without an area.
static inline int fbs_normal(const float t[3][3], float n[3]) {
    float u[3], v[3];
    for (int c = 0; c < 3; c++) u[c] = t[1][c] - t[0][c], v[c] = t[2][c] - t[0][c];
    n[0] = u[1] * v[2] - u[2] * v[1], n[1] = u[2] * v[0] - u[0] * v[2], n[2] = u[0] * v[1] - u[1] * v[0];
    float l = sqrtf(fbs_dot(n, n));
    if (!(l > 0.0f) || !(l < 1e30f)) return n[0] = n[1] = n[2] = 0.0f, 0;
    for (int c = 0; c < 3; c++) n[c] /= l;
    return 1;
}

static inline int fbs_tri_box_meets(const float t[3][3], const float *b, float pad) {
    for (int c = 0; c < 3; c++) {
        if (t[0][c] > b[3 + c] + pad && t[1][c] > b[3 + c] + pad && t[2][c] > b[3 + c] + pad) return 0;
        if (t[0][c] < b[c] - pad && t[1][c] < b[c] - pad && t[2][c] < b[c] - pad) return 0;
    }
    return 1;
}

// Height of triangle t (corners in the plane frame: x, y, height) above the point (x, y) of the plane.
static inline float fbs_height(const float t[3][3], float x, float y) {
    float ax = t[1][0] - t[0][0], ay = t[1][1] - t[0][1], bx = t[2][0] - t[0][0], by = t[2][1] - t[0][1];
    float d = ax * by - ay * bx, px = x - t[0][0], py = y - t[0][1];
    return t[0][2] + ((px * by - py * bx) * (t[1][2] - t[0][2]) + (ax * py - ay * px) * (t[2][2] - t[0][2])) / d;
}

// Whether triangles a and b (unit normals na and nb) cover a common area of one surface. Seen along their mean normal
// they must share an area wider than touch, or than a quarter of the narrower triangle when that is less (neighbours
// that share an edge do not), and come within gap of each other somewhere in it. Triangles more than 60 degrees apart
// are taken to cross along a line at most. With both_sides clear the draw culls
// one side, so triangles that face away from each other are never drawn at one pixel.
static inline int fbs_tris_overlap(const float a[3][3], const float b[3][3], const float *na, const float *nb,
                                   float touch, float gap, int both_sides) {
    float facing = fbs_dot(na, nb), s = 1.0f;
    if (both_sides && facing < 0.0f) facing = -facing, s = -1.0f;
    if (!(facing >= 0.5f)) return 0;
    float n[3] = {na[0] + s * nb[0], na[1] + s * nb[1], na[2] + s * nb[2]}, u[3], v[3];
    float l = sqrtf(fbs_dot(n, n));   // at least sqrt(3): the normals are at most 60 degrees apart
    for (int c = 0; c < 3; c++) n[c] /= l;
    int k = fabsf(n[0]) <= fabsf(n[1]) && fabsf(n[0]) <= fabsf(n[2]) ? 0 : fabsf(n[1]) <= fabsf(n[2]) ? 1 : 2;
    int i1 = (k + 1) % 3, i2 = (k + 2) % 3;
    l = sqrtf(n[i1] * n[i1] + n[i2] * n[i2]);
    u[k] = 0.0f, u[i1] = -n[i2] / l, u[i2] = n[i1] / l;
    v[0] = n[1] * u[2] - n[2] * u[1], v[1] = n[2] * u[0] - n[0] * u[2], v[2] = n[0] * u[1] - n[1] * u[0];
    float t[2][3][3];   // both triangles in the frame (u, v, n) around a's first corner
    for (int i = 0; i < 3; i++) {
        float p[3], q[3];
        for (int c = 0; c < 3; c++) p[c] = a[i][c] - a[0][c], q[c] = b[i][c] - a[0][c];
        t[0][i][0] = fbs_dot(p, u), t[0][i][1] = fbs_dot(p, v), t[0][i][2] = fbs_dot(p, n);
        t[1][i][0] = fbs_dot(q, u), t[1][i][1] = fbs_dot(q, v), t[1][i][2] = fbs_dot(q, n);
    }
    // Separating axis test over the six edges: apart, or in contact only.
    for (int e = 0; e < 6; e++) {
        const float *p = t[e / 3][e % 3], *q = t[e / 3][(e + 1) % 3];
        float x = p[1] - q[1], y = q[0] - p[0], lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
        l = sqrtf(x * x + y * y);
        if (!(l > 0.0f)) return 0;
        for (int i = 0; i < 6; i++) {
            float d = (t[i / 3][i % 3][0] * x + t[i / 3][i % 3][1] * y) / l;
            if (d < lo[i / 3]) lo[i / 3] = d;
            if (d > hi[i / 3]) hi[i / 3] = d;
        }
        float narrow = 0.25f * fminf(hi[0] - lo[0], hi[1] - lo[1]);
        if (fminf(hi[0], hi[1]) - fmaxf(lo[0], lo[1]) <= fminf(touch, narrow)) return 0;
    }
    // The shared area: a clipped by b's edges. The height difference is linear in it, so its corners bound it.
    float poly[2][9][2];
    int m = 3, cur = 0;
    for (int i = 0; i < 3; i++) poly[0][i][0] = t[0][i][0], poly[0][i][1] = t[0][i][1];
    float turn = (t[1][1][0] - t[1][0][0]) * (t[1][2][1] - t[1][0][1]) -
                 (t[1][1][1] - t[1][0][1]) * (t[1][2][0] - t[1][0][0]);
    turn = turn < 0.0f ? -1.0f : 1.0f;
    for (int e = 0; e < 3; e++) {
        const float *o = t[1][e], *w = t[1][(e + 1) % 3];
        float dx = (w[0] - o[0]) * turn, dy = (w[1] - o[1]) * turn;
        float (*in)[2] = poly[cur], (*out)[2] = poly[cur ^= 1];
        int c = 0;
        for (int i = 0; i < m; i++) {
            const float *p = in[i], *q = in[(i + 1) % m];
            float dp = dx * (p[1] - o[1]) - dy * (p[0] - o[0]), dq = dx * (q[1] - o[1]) - dy * (q[0] - o[0]);
            if (dp >= 0.0f) out[c][0] = p[0], out[c++][1] = p[1];
            if ((dp >= 0.0f) != (dq >= 0.0f) && c < 9) {
                float f = dp / (dp - dq);
                out[c][0] = p[0] + f * (q[0] - p[0]), out[c++][1] = p[1] + f * (q[1] - p[1]);
            }
            if (c == 9) return 1;   // more corners than a clipped triangle has: rounding, taken as an overlap
        }
        m = c;
    }
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < m; i++) {
        const float *p = poly[cur][i];
        float d = fbs_height(t[1], p[0], p[1]) - fbs_height(t[0], p[0], p[1]);
        if (!(d == d)) return 1;
        if (d < lo) lo = d;
        if (d > hi) hi = d;
    }
    return !m || (lo <= gap && hi >= -gap);
}

// How fbs_layer_runs tests two pieces whose boxes meet. left counts triangle box tests down; at 0 the boxes decide.
typedef struct {
    float touch, gap;
    int both_sides;
    uint32_t left;
} FbsSurface;

// Whether runs q and r cover a common area of one surface (fbs_tris_overlap over their triangles).
static inline int fbs_runs_overlap(const FbsScratch *sc, uint32_t q, uint32_t r, FbsSurface *sf) {
    uint32_t q0 = q ? sc->run_end[q - 1] : 0, q1 = sc->run_end[q], r0 = r ? sc->run_end[r - 1] : 0, r1 = sc->run_end[r];
    for (uint32_t i = q0; i < q1; i++) {
        const float (*a)[3] = (const float (*)[3])sc->tri_pos[i];
        const float *na = sc->tri_nrm[i];
        if (!sf->left) return 1;
        sf->left--;
        if (fbs_dot(na, na) == 0.0f || !fbs_tri_box_meets(a, sc->box[r], sf->gap)) continue;
        float box[6];
        for (int c = 0; c < 3; c++)
            box[c] = fminf(a[0][c], fminf(a[1][c], a[2][c])), box[3 + c] = fmaxf(a[0][c], fmaxf(a[1][c], a[2][c]));
        if (sf->left < r1 - r0) return sf->left = 0, 1;
        sf->left -= r1 - r0;
        for (uint32_t j = r0; j < r1; j++) {
            const float (*b)[3] = (const float (*)[3])sc->tri_pos[j];
            const float *nb = sc->tri_nrm[j];
            if (fbs_dot(nb, nb) != 0.0f && fbs_tri_box_meets(b, box, sf->gap) &&
                fbs_tris_overlap(a, b, na, nb, sf->touch, sf->gap, sf->both_sides))
                return 1;
        }
    }
    return 0;
}

// Whether two boxes come within pad of each other. Unlike fbs_boxes_meet it takes boxes that share only a face: a whole
// triangle of each piece can lie in that face, one on the other.
static inline int fbs_boxes_near(const float *a, const float *b, float pad) {
    for (int c = 0; c < 3; c++)
        if (a[c] > b[3 + c] + pad || b[c] > a[3 + c] + pad) return 0;
    return 1;
}

// Whether run r must come after the earlier run q: another piece whose box meets r's or, with sf, whose surface
// overlaps r's. Only asked for a q that would raise r's layer above lay.
static inline int fbs_after(const FbsScratch *sc, uint32_t q, uint32_t r, uint32_t lay, float eps, FbsSurface *sf) {
    return sc->run_layer[q] + 1 > lay && sc->run_comp[q] != sc->run_comp[r] &&
           (sf ? fbs_boxes_near(sc->box[r], sc->box[q], eps) && fbs_runs_overlap(sc, q, r, sf)
               : fbs_boxes_meet(sc->box[r], sc->box[q], eps));
}

// Computes the overlap DAG longest-path layer for each run in draw order: for every q < r that r must come after
// (fbs_after), layer[r] >= layer[q] + 1. Boxes of neighbouring patches of curved ground nearly always meet although the
// patches only share an edge; sf (with sc->tri_pos and tri_nrm filled) tells those from pieces lying on each other.
// NULL lets the boxes decide.
// Uses a spatial grid of cube-shaped cells when nruns > FBS_GRID_THRESHOLD.
// Returns the number of layers (1 + max layer) and sets *out_monotonic to 1 if layer[] is non-decreasing; 0 on OOM.
static inline uint32_t fbs_layer_runs(FbsScratch *sc, uint32_t nruns, const float all[6], float eps, FbsSurface *sf,
                                      int *out_monotonic) {
    const float (*box)[6] = sc->box;
    uint32_t *layer = sc->run_layer;
    uint32_t max_layer = 0;
    int mono = 1;

    if (nruns <= FBS_GRID_THRESHOLD) {
        for (uint32_t r = 0; r < nruns; r++) {
            uint32_t lay = 0;
            for (uint32_t q = 0; q < r; q++)
                if (fbs_after(sc, q, r, lay, eps, sf)) lay = layer[q] + 1;
            layer[r] = lay;
            if (r && lay < layer[r - 1]) mono = 0;
            if (lay > max_layer) max_layer = lay;
        }
        *out_monotonic = mono;
        return max_layer + 1;
    }

    // Cube-shaped cells over the mesh's box, halved while the grid fits: a long mesh gets many cells along its length
    // instead of a few crowded slices.
    float cell = fmaxf(all[3] - all[0], fmaxf(all[4] - all[1], all[5] - all[2])) / 8.0f;
    if (!(cell > 1e-6f)) cell = 1e-6f;
    int dim[3];
    for (int halve = 1;;) {
        uint32_t cells = 1;
        for (int c = 0; c < 3; c++) dim[c] = 1 + (int)((all[3 + c] - all[c]) / cell), cells *= (uint32_t)dim[c];
        if (!halve) break;
        if (cells * 8 > FBS_GRID_CELLS) halve = 0;   // the next halving can take up to 8 times as many
        else cell *= 0.5f;
    }
    uint32_t ncells = (uint32_t)dim[0] * (uint32_t)dim[1] * (uint32_t)dim[2];
    if (!fbs_grow_u32(&sc->g_head, &sc->ghead_cap, ncells)) return 0;
    uint32_t *heads = sc->g_head;
    memset(heads, 0xff, sizeof *heads * ncells);
    uint32_t overflow = UINT32_MAX;
    uint32_t gused = 0;
    memset(sc->run_stamp, 0, sizeof *sc->run_stamp * nruns);
    uint32_t *stamp = sc->run_stamp;   // the last run that looked at this one: r + 1, so each is tested once

    for (uint32_t r = 0; r < nruns; r++) {
        int lo[3], hi[3];
        for (int c = 0; c < 3; c++) {
            lo[c] = (int)floorf((box[r][c] - eps - all[c]) / cell);
            hi[c] = (int)floorf((box[r][3 + c] + eps - all[c]) / cell);
            lo[c] = lo[c] < 0 ? 0 : lo[c] >= dim[c] ? dim[c] - 1 : lo[c];
            hi[c] = hi[c] < lo[c] ? lo[c] : hi[c] >= dim[c] ? dim[c] - 1 : hi[c];
        }
        uint32_t lay = 0;
        for (uint32_t ni = overflow; ni != UINT32_MAX; ni = sc->g_next[ni]) {
            uint32_t q = sc->g_run[ni];
            if (fbs_after(sc, q, r, lay, eps, sf)) lay = layer[q] + 1;
        }
        for (int z = lo[2]; z <= hi[2]; z++)
            for (int y = lo[1]; y <= hi[1]; y++)
                for (int x = lo[0]; x <= hi[0]; x++)
                    for (uint32_t ni = heads[(z * dim[1] + y) * dim[0] + x]; ni != UINT32_MAX; ni = sc->g_next[ni]) {
                        uint32_t q = sc->g_run[ni];
                        if (stamp[q] == r + 1) continue;
                        stamp[q] = r + 1;
                        if (fbs_after(sc, q, r, lay, eps, sf)) lay = layer[q] + 1;
                    }
        layer[r] = lay;
        if (r && lay < layer[r - 1]) mono = 0;
        if (lay > max_layer) max_layer = lay;

        int cells = (hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);
        if (!fbs_ensure_gnode(sc, gused + (cells > FBS_OVERFLOW_CELLS ? 1 : (uint32_t)cells))) return 0;
        if (cells > FBS_OVERFLOW_CELLS) {
            sc->g_run[gused] = r, sc->g_next[gused] = overflow, overflow = gused++;
            continue;
        }
        for (int z = lo[2]; z <= hi[2]; z++)
            for (int y = lo[1]; y <= hi[1]; y++)
                for (int x = lo[0]; x <= hi[0]; x++) {
                    uint32_t *head = &heads[(z * dim[1] + y) * dim[0] + x];
                    sc->g_run[gused] = r, sc->g_next[gused] = *head, *head = gused++;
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
