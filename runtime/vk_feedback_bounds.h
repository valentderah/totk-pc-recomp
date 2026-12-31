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

// The image of an axis-aligned box under a row is its transformed centre plus or minus
// the dot product of the absolute row and the half-extents. Widen each interval before
// the next transform, including the magnitudes of terms that cancel in the dot product.
static inline int fb_transform(FbBox *box, const float *m, unsigned last) {
    float c[3], r[3];
    for (unsigned i = 0; i < 3; i++) {
        c[i] = (box->hi[i] + box->lo[i]) * .5f;
        r[i] = (box->hi[i] - box->lo[i]) * .5f;
    }
    for (unsigned i = 0; i < 3; i++) {
        const float *a = m + 4 * (i == 2 ? last : i);
        float x = c[0] * a[0], y = c[1] * a[1], z = c[2] * a[2];
        float mid = x + y + z + a[3];
        float rad = r[0] * fabsf(a[0]) + r[1] * fabsf(a[1]) + r[2] * fabsf(a[2]);
        float mag = fabsf(x) + fabsf(y) + fabsf(z) + fabsf(a[3]) + rad;
        if (!(mag < 1.e15f)) return 0;
        rad += (1.f + mag) * .00001f;
        box->lo[i] = mid - rad;
        box->hi[i] = mid + rad;
    }
    return 1;
}

// Model rows 0..2, camera rows 0..2, then projection rows 7, 8 and 10 give clip X, Y and W.
// With positive W the extrema after perspective division are at interval endpoints. Keep
// partially visible boxes intact. Each interval intersects the screen, so clamping its
// texture reads to the nearest edge cannot move them outside it. Limit the projection to
// two half-screens on either side of the centre. Both the inverted viewport and projected
// reads have Y up here. Include four pixels for rasterization, interpolation and filtering.
static inline int fb_project(FbRect *rect, FbBox b, const float *model, const float *camera,
                             uint32_t width, uint32_t height) {
    if (!width || !height || width > 8192 || height > 8192 ||
        !fb_transform(&b, model, 2) || !fb_transform(&b, camera, 2) || !fb_transform(&b, camera + 28, 3) ||
        !(b.lo[2] > 4.f && b.hi[2] <= b.lo[2] * 2.f)) return 0;
    float near_inv = 1.f / b.lo[2], far_inv = 1.f / b.hi[2];
    for (unsigned i = 0; i < 2; i++) {
        b.lo[i] *= b.lo[i] < 0 ? near_inv : far_inv;
        b.hi[i] *= b.hi[i] > 0 ? near_inv : far_inv;
        if (!(b.lo[i] > -2.f && b.hi[i] < 2.f && b.lo[i] < 1.f && b.hi[i] > -1.f)) return 0;
    }
    float x = width * .5f, y = height * .5f;
    *rect = (FbRect){b.lo[0] * x - 4, b.lo[1] * y - 4, b.hi[0] * x + 4, b.hi[1] * y + 4};
    return 1;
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

#endif
