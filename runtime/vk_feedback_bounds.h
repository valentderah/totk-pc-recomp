// Conservative screen bounds for feedback draws. The caller identifies the exact shader programs,
// buffers and viewport. This part needs neither a Vulkan device nor any game data.
#ifndef TOTK_VK_FEEDBACK_BOUNDS_H
#define TOTK_VK_FEEDBACK_BOUNDS_H

#include <math.h>
#include <stdint.h>
#include <string.h>

// Compare completed GPU work with replay over several frames. The completion
// thread can still be reporting parts of the previous frame. Require two
// windows of timing evidence. On above 110%: with the GPU 7 to 8% longer than
// the replay (Radeon 680M with FSR 3.1) the bounds cost up to 1.6% of the frame
// rate, from 11% on they gained. Off below 85%, since sharing the barriers itself
// cuts the ratio by up to a fifth. Missing data or too few feedback draws to
// justify the uniform copies veto the work immediately.
typedef struct {
    uint64_t frame, gpu, replay, draws;
    int ready, active, pending;
} FbBudget;

static inline int fb_budget(FbBudget *b, uint64_t frame, uint64_t gpu) {
    if (!b->ready || frame < b->frame || gpu < b->gpu) {
        *b = (FbBudget){.ready = 1, .frame = frame, .gpu = gpu};
    } else if (frame - b->frame >= 48) {
        uint64_t work = gpu - b->gpu, cpu = b->replay;
        // Copying the transforms costs time even if only a few draws sample a target.
        if (!cpu || !work || b->draws / (frame - b->frame) < 64) {
            b->active = b->pending = 0;
        } else {
            int change = b->active ? work < 17 * (cpu / 20) : work > cpu && work - cpu > cpu / 10;
            if (change && b->pending) {
                b->active = !b->active;
                b->pending = 0;
            } else b->pending = change;
        }
        b->frame = frame;
        b->gpu = gpu;
        b->draws = b->replay = 0;
    }
    return b->active;
}

typedef struct { float lo[3], hi[3]; } FbBox;
typedef struct FbRect { float left, bottom, right, top; } FbRect;
typedef struct {
    FbRect rect[16];
    unsigned n;
    uint32_t pass;
    uint64_t fence, next_draw, clears;
} FbBatch;

// Software IEEE 754 binary16 -> float conversion. Avoids Clang lowering _Float16 to
// __extendhfsf2 on x86-64-v2 targets without F16C, which is absent from older Linux libgcc.
static inline float fb_half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 31, m = h & 1023;
    if (e == 0) return m ? (s ? -1.0f : 1.0f) * (float)m * (1.0f / 16777216.0f) : 0.0f;
    uint32_t u = e == 31 ? (s | (255u << 23) | (m << 13)) : (s | ((e + 112) << 23) | (m << 13));
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

// Attribute 0 is tightly packed XYZ. Include every component in the bound range, including a
// partial last vertex, and zero for robustBufferAccess2 out-of-range fetches. W is unused.
static inline int fb_mesh_bounds(FbBox *box, const void *data, uint32_t size, unsigned stride) {
    if ((stride != 6 && stride != 12) || size < stride || (size % (stride / 3))) return 0;
    FbBox b = {0};
    unsigned step = stride / 3;
    for (uint32_t i = 0; i < size; i += step) {
        const uint8_t *p = (const uint8_t *)data + i;
        float v;
        if (step == 2) {
            uint16_t h;
            memcpy(&h, p, sizeof h);
            v = fb_half_to_float(h);
        } else memcpy(&v, p, sizeof v);
        if (!(fabsf(v) < 1.e7f)) return 0;
        unsigned k = (i / step) % 3;
        if (v < b.lo[k]) b.lo[k] = v;
        if (v > b.hi[k]) b.hi[k] = v;
    }
    *box = b;
    return 1;
}

// Some streams have unused allocation padding after their last vertex. Try successively
// shorter whole vertices only at the end. A limited prefix requires a proven index range.
// UINT32_MAX means even robust fetches from the partial last vertex are covered.
static inline uint32_t fb_vertex_limit(FbBox *box, const void *data, uint32_t size, unsigned stride) {
    if (fb_mesh_bounds(box, data, size, stride)) return UINT32_MAX;
    if ((stride != 6 && stride != 12) || size < stride || size % (stride / 3)) return 0;
    for (uint32_t n = (size - 1) / stride * stride; n && size - n < stride + 8; n -= stride)
        if (fb_mesh_bounds(box, data, n, stride)) return n / stride;
    return 0;
}

// Exclusive upper bound. Treat restart markers as vertices too, so they can only reject a draw.
static inline uint32_t fb_index_end(const void *data, uint32_t size) {
    if (!size || (size & 1)) return 0;
    uint16_t top = 0;
    for (uint32_t i = 0; i < size; i += 2) {
        uint16_t index;
        memcpy(&index, (const uint8_t *)data + i, sizeof index);
        if (index > top) top = index;
    }
    return (uint32_t)top + 1;
}

static inline int fb_within(uint32_t end, int32_t base, uint32_t limit) {
    return base >= 0 && end && (uint64_t)base + end <= limit;
}

// One point through three rows of a transform, with a bound e on its error so far: the rounding of these terms, and what
// the rows make of the error it came with.
static inline int fb_point(float p[3], float e[3], const float *m, unsigned last) {
    float q[3], f[3];
    for (unsigned i = 0; i < 3; i++) {
        const float *a = m + 4 * (i == 2 ? last : i);
        float x = p[0] * a[0], y = p[1] * a[1], z = p[2] * a[2];
        float mag = fabsf(x) + fabsf(y) + fabsf(z) + fabsf(a[3]);
        if (!(mag < 1.e15f)) return 0;
        q[i] = x + y + z + a[3];
        f[i] = e[0] * fabsf(a[0]) + e[1] * fabsf(a[1]) + e[2] * fabsf(a[2]) + (1.f + mag) * .00001f;
        if (!(f[i] < 1.e15f)) return 0;
    }
    memcpy(p, q, sizeof q), memcpy(e, f, sizeof f);
    return 1;
}

// Model rows 0..2, camera rows 0..2, then projection rows 7, 8 and 10 give clip X, Y and W. In front of the eye the
// projection of a box is the hull of its projected corners, so their extrema bound every point inside. A box that
// reaches within W 4 of the eye is left alone. FB_NOTHING: the box misses the screen, the draw covers no pixel. Else
// *rect is its rectangle; reads outside the screen clamp to the nearest edge and cannot leave it either. Limit the
// projection to two half-screens on either side of the centre. Both the inverted viewport and projected reads have Y up
// here. Include four pixels for rasterization, interpolation and filtering.
enum { FB_UNKNOWN, FB_RECT, FB_NOTHING };
static inline int fb_project(FbRect *rect, FbBox b, const float *model, const float *camera,
                             uint32_t width, uint32_t height) {
    if (!width || !height || width > 8192 || height > 8192) return FB_UNKNOWN;
    float lo[2] = {INFINITY, INFINITY}, hi[2] = {-INFINITY, -INFINITY};
    for (unsigned k = 0; k < 8; k++) {
        float p[3] = {k & 1 ? b.hi[0] : b.lo[0], k & 2 ? b.hi[1] : b.lo[1], k & 4 ? b.hi[2] : b.lo[2]}, e[3] = {0};
        if (!fb_point(p, e, model, 2) || !fb_point(p, e, camera, 2) || !fb_point(p, e, camera + 28, 3)) return FB_UNKNOWN;
        float near_w = p[2] - e[2], far_w = p[2] + e[2];
        if (!(near_w > 4.f)) return FB_UNKNOWN;
        for (unsigned i = 0; i < 2; i++) {
            float l = p[i] - e[i], h = p[i] + e[i];
            l /= l < 0 ? near_w : far_w, h /= h > 0 ? near_w : far_w;
            if (l < lo[i]) lo[i] = l;
            if (h > hi[i]) hi[i] = h;
        }
    }
    float x = width * .5f, y = height * .5f;
    FbRect r = {lo[0] * x - 4, lo[1] * y - 4, hi[0] * x + 4, hi[1] * y + 4};
    if (r.left >= x || r.bottom >= y || r.right <= -x || r.top <= -y) return FB_NOTHING;
    if (!(lo[0] > -2.f && lo[1] > -2.f && hi[0] < 2.f && hi[1] < 2.f)) return FB_UNKNOWN;
    // A box that ends just past an edge still reads at that edge, where its clamped coordinates land.
    *rect = (FbRect){fminf(r.left, x - 4), fminf(r.bottom, y - 4), fmaxf(r.right, 4 - x), fmaxf(r.top, 4 - y)};
    return FB_RECT;
}

// Out to whole blocks of 8x8 pixels, counted from the picture's top left corner.
static inline void fb_blocks(FbRect *r, uint32_t width, uint32_t height) {
    float x = width * .5f, y = height * .5f;
    *r = (FbRect){floorf((x + r->left) / 8) * 8 - x, y - ceilf((y - r->bottom) / 8) * 8,
                  ceilf((x + r->right) / 8) * 8 - x, y - floorf((y - r->top) / 8) * 8};
}

// Only a nonempty batch whose every earlier draw is disjoint can share its barrier.
static inline int fb_can_share(const FbBatch *batch, FbRect r) {
    if (!batch->n || batch->n >= sizeof batch->rect / sizeof *batch->rect) return 0;
    for (unsigned i = 0; i < batch->n; i++) {
        FbRect p = batch->rect[i];
        if (r.left <= p.right && p.left <= r.right && r.bottom <= p.top && p.bottom <= r.top) return 0;
    }
    return 1;
}

// Only immediate neighbours in one render pass may share. An unbounded draw
// clears the batch. A bounded draw that needs its own barrier starts a new one.
static inline int fb_append(FbBatch *b, const FbRect *r, uint64_t fence, uint32_t pass, uint64_t draw, uint64_t clears) {
    if (!r) {
        b->n = 0;
        return 0;
    }
    int share = b->fence == fence && b->pass == pass && b->next_draw == draw && b->clears == clears && fb_can_share(b, *r);
    if (!share) b->n = 0;
    b->rect[b->n++] = *r;
    b->fence = fence, b->pass = pass, b->next_draw = draw + 1, b->clears = clears;
    return share;
}

// A draw that covers no pixel needs no barrier and leaves the group as it is.
static inline void fb_skip(FbBatch *b, uint64_t draw) {
    if (b->next_draw == draw) b->next_draw++;
}

#endif
