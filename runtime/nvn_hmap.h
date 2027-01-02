// Open-addressing hash table from fixed-length byte keys -> pointers (linear probing + backward shift on deletion, no
// tombstones). Single-allocation AoS slots (key at 0, value at stride - sizeof(void*)) with a trailing array of control
// bytes (0 = empty, else 0x80 | high 7 hash bits) so empty checks and probe chains scan one byte per slot (64 slots per
// cache line) and only touch the slot itself when the tag matches.
//
// Provenance: base table ported from MacNativeGames games/totk/third_party/d2r_gfx/gfx/nvn/nvn_hmap.h @ b75be8cf (MIT,
// Copyright (c) 2026 jhaizhou; origin d2r-mobile); AoS slot layout, control-byte array and 8-byte word-compare fast
// path adapted from s2arm @ e80ad9fc8 graphics/nvn/gfx/nvn/nvn_hmap.h (Apache-2.0); overflow-safe nvn_hm_try_grow /
// nvn_hm_reserve_one preserved from xc2-recomp @ c8641e05 (MIT).
// No locking: callers protect it with their own locks. Ownership of values belongs to the caller (put / del return the
// replaced / deleted old value). Invariant: value == NULL <=> empty slot <=> ctrl[i] == 0.
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "memx.h"

typedef struct { uint8_t *slots; uint32_t klen, cap, n; uint8_t *ctrl; } nvn_hmap;

static inline uint32_t nvn_hm_stride(uint32_t klen) {
    const uint32_t a = (uint32_t)sizeof(void *);
    return (klen + a - 1) / a * a + a;
}
static inline uint64_t nvn_hm_hash(const void *k, uint32_t len) {
    const uint8_t *p = k; uint64_t h = 0x9e3779b97f4a7c15ull ^ len;
    for (; len >= 8; p += 8, len -= 8) { uint64_t w; memcpy(&w, p, 8); h = (h ^ w) * 0xff51afd7ed558ccdull; h ^= h >> 32; }
    if (len) { uint64_t w = 0; memcpy(&w, p, len); h = (h ^ w) * 0xff51afd7ed558ccdull; }
    h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33;
    return h;
}
static inline uint8_t nvn_hm_tag(uint64_t h) { return (uint8_t)(0x80u | (uint32_t)(h >> 57)); }
static inline uint8_t *nvn_hm_key_at(nvn_hmap *m, uint32_t i) { return m->slots + (size_t)i * nvn_hm_stride(m->klen); }
static inline const uint8_t *nvn_hm_key_at_c(const nvn_hmap *m, uint32_t i) { return m->slots + (size_t)i * nvn_hm_stride(m->klen); }
static inline void *nvn_hm_val_at(const nvn_hmap *m, uint32_t i) {
    const uint32_t stride = nvn_hm_stride(m->klen);
    void *v;
    memcpy(&v, m->slots + (size_t)i * stride + stride - sizeof v, sizeof v);
    return v;
}
static inline void nvn_hm_val_set(nvn_hmap *m, uint32_t i, void *v) {
    const uint32_t stride = nvn_hm_stride(m->klen);
    uint8_t *s = m->slots + (size_t)i * stride;
    memcpy(s + stride - sizeof v, &v, sizeof v);
    m->ctrl[i] = v ? nvn_hm_tag(nvn_hm_hash(s, m->klen)) : 0;
}
static inline void nvn_hm_init(nvn_hmap *m, uint32_t klen) { memset(m, 0, sizeof *m); m->klen = klen; }
static inline void *nvn_hm_get(const nvn_hmap *m, const void *k) {
    if (!m->n) return NULL;
    const uint32_t stride = nvn_hm_stride(m->klen), mask = m->cap - 1;
    if (m->klen == 8) {
        uint64_t kw; memcpy(&kw, k, 8);
        const uint64_t h = nvn_hm_hash(k, 8);
        const uint8_t tag = nvn_hm_tag(h);
        for (uint32_t i = (uint32_t)h & mask;; i = (i + 1) & mask) {
            const uint8_t c = m->ctrl[i];
            if (!c) return NULL;
            if (c != tag) continue;
            const uint8_t *s = m->slots + (size_t)i * stride;
            uint64_t w; memcpy(&w, s, 8);
            if (w == kw) { void *v; memcpy(&v, s + stride - sizeof v, sizeof v); return v; }
        }
    }
    const uint64_t h = nvn_hm_hash(k, m->klen);
    const uint8_t tag = nvn_hm_tag(h);
    for (uint32_t i = (uint32_t)h & mask;; i = (i + 1) & mask) {
        const uint8_t c = m->ctrl[i];
        if (!c) return NULL;
        if (c != tag) continue;
        const uint8_t *s = m->slots + (size_t)i * stride;
        if (MX_EQ(s, k, m->klen)) { void *v; memcpy(&v, s + stride - sizeof v, sizeof v); return v; }
    }
}
static inline int nvn_hm_try_grow(nvn_hmap *m) {
    nvn_hmap o = *m;
    if (o.cap > UINT32_MAX / 2) return 0;
    uint32_t cap = o.cap ? o.cap * 2 : 64;
    const uint32_t stride = nvn_hm_stride(m->klen);
    if (stride + 1 > SIZE_MAX / cap) return 0;
    size_t slot_bytes = (size_t)cap * stride;
    uint8_t *slots = calloc(1, slot_bytes + cap);
    if (!slots) return 0;
    uint8_t *ctrl = slots + slot_bytes;
    const uint32_t mask = cap - 1;
    uint32_t n = 0;
    for (uint32_t i = 0; i < o.cap; i++) {
        if (!o.ctrl[i]) continue;
        const uint8_t *s = o.slots + (size_t)i * stride;
        const uint64_t h = nvn_hm_hash(s, m->klen);
        uint32_t j = (uint32_t)h & mask;
        while (ctrl[j]) j = (j + 1) & mask;
        memcpy(slots + (size_t)j * stride, s, stride);
        ctrl[j] = nvn_hm_tag(h);
        n++;
    }
    free(o.slots);
    m->slots = slots; m->ctrl = ctrl; m->cap = cap; m->n = n;
    return 1;
}
static inline void nvn_hm_grow(nvn_hmap *m) {
    if (!nvn_hm_try_grow(m)) abort();
}
static inline int nvn_hm_reserve_one(nvn_hmap *m) {
    return m->n < m->cap - m->cap / 4 || nvn_hm_try_grow(m);
}
// v must not be NULL; returns the old value for the same key (NULL if none)
static inline void *nvn_hm_put(nvn_hmap *m, const void *k, void *v) {
    if (!nvn_hm_reserve_one(m)) abort();   // Load factor <= 3/4
    const uint32_t stride = nvn_hm_stride(m->klen), mask = m->cap - 1;
    const uint64_t h = nvn_hm_hash(k, m->klen);
    const uint8_t tag = nvn_hm_tag(h);
    for (uint32_t i = (uint32_t)h & mask;; i = (i + 1) & mask) {
        const uint8_t c = m->ctrl[i];
        uint8_t *s = m->slots + (size_t)i * stride;
        if (!c) {
            memcpy(s, k, m->klen);
            memcpy(s + stride - sizeof v, &v, sizeof v);
            m->ctrl[i] = tag;
            m->n++;
            return NULL;
        }
        if (c == tag && !memcmp(s, k, m->klen)) {
            void *old;
            memcpy(&old, s + stride - sizeof old, sizeof old);
            memcpy(s + stride - sizeof v, &v, sizeof v);
            return old;
        }
    }
}
// After deletion, shift back later entries on the same probe chain to fill the hole, so that a lookup can stop at the
// first empty slot
static inline void *nvn_hm_del(nvn_hmap *m, const void *k) {
    if (!m->n) return NULL;
    const uint32_t stride = nvn_hm_stride(m->klen), mask = m->cap - 1;
    const uint64_t h = nvn_hm_hash(k, m->klen);
    const uint8_t tag = nvn_hm_tag(h);
    uint32_t i = (uint32_t)h & mask;
    for (;; i = (i + 1) & mask) {
        const uint8_t c = m->ctrl[i];
        if (!c) return NULL;
        if (c == tag && !memcmp(m->slots + (size_t)i * stride, k, m->klen)) break;
    }
    void *old = nvn_hm_val_at(m, i);
    for (uint32_t j = i;;) {
        nvn_hm_val_set(m, i, NULL);
        for (;;) {
            j = (j + 1) & mask;
            if (!m->ctrl[j]) { m->n--; return old; }
            uint32_t hj = (uint32_t)nvn_hm_hash(m->slots + (size_t)j * stride, m->klen) & mask;
            if (i <= j ? (i < hj && hj <= j) : (i < hj || hj <= j)) continue;   // Ideal position is within (i, j]: cannot move forward
            break;
        }
        memcpy(m->slots + (size_t)i * stride, m->slots + (size_t)j * stride, stride);
        m->ctrl[i] = m->ctrl[j];
        i = j;
    }
}
// Clear; when rel is non-null, call it once for each value (releasing ownership)
static inline void nvn_hm_clear(nvn_hmap *m, void (*rel)(void *)) {
    for (uint32_t i = 0; i < m->cap; i++)
        if (m->ctrl[i]) {
            void *v = nvn_hm_val_at(m, i);
            if (rel) rel(v);
            nvn_hm_val_set(m, i, NULL);
        }
    m->n = 0;
}
