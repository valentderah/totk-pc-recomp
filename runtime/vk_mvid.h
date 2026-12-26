// Which of last frame's uniform blocks belonged to the object a draw shows, told by who bound them and not by their
// values (TOTK_MVPREV_ID, vk_exec_draw.c mo_id_blocks). An object's bones (c5), c6 and place (c7) blocks each have two
// copies that take turns, one block step apart (vk_mvprev.c), and the copies of neighbouring objects lie next to each
// other, so "the neighbour bound last frame" can be another object's. Three facts narrow it down:
//   draw   the same draw (vertex shader, vertex buffer, index range) bound the candidate last frame
//   tuple  that one draw bound the candidates of all its object banks together, so a bone copy of one object and a
//          place copy of another are no match
//   pair   two copies seen taking turns stay partners: a candidate with a living partner elsewhere is another object's.
//          This tells apart neighbours with the same mesh (a crowd, two horses), which the first two cannot
// More than one candidate left: MVID_AMBIG, the caller must not take either.
//
// Plain tables without locks (the callers hold mo_lock where the replay is chunked), entries aged by frame number, so
// nothing is cleared per frame. No dependencies: tests/mvid_check.c runs it without the game.
#ifndef VK_MVID_H
#define VK_MVID_H
#include <stdint.h>
#include <string.h>

enum { MVID_NONE, MVID_NEW_DRAW, MVID_SELF, MVID_ONLY, MVID_PAIR, MVID_AMBIG, MVID_RESULTS };
enum { MVID_BANKS = 3 };   // c5, c6, c7
enum { MVID_SURE = 8 };    // turns after which a pair is taken without looking at the values (a session in the game logged
                           // 60 jumps over 16 units with the limit at 3, 58 of them of pairs seen 3 or 4 times)
#define MVID_DRAWS (1u << 15)
#define MVID_PAIRS (1u << 14)
#define MVID_PROBE 8u

typedef struct { uint64_t key; uint32_t f0, f1; } MvidSeen;                // the last two frames the key was noted in
typedef struct { uint64_t addr, partner; uint32_t frame, turns; } MvidPair;   // addr 0: empty; bank in addr's low bits
typedef struct {
    MvidSeen seen[MVID_DRAWS];
    MvidPair pair[MVID_PAIRS];
    uint64_t lost;   // notes dropped: every probed entry still in use
} Mvid;

static inline uint64_t mvid_mix(uint64_t h, uint64_t v) {
    h = (h ^ v) * 0xff51afd7ed558ccdull;
    return h ^ h >> 32;
}

static inline uint64_t mvid_key(uint64_t draw, const uint64_t a[MVID_BANKS]) {
    uint64_t h = mvid_mix(0x9E3779B97F4A7C15ull, draw);
    for (int i = 0; i < MVID_BANKS; i++) h = mvid_mix(h, a[i]);
    return h ? h : 1;
}

static inline void mvid_put(Mvid *m, uint64_t key, uint32_t frame) {
    MvidSeen *old = NULL;
    for (uint32_t k = 0; k < MVID_PROBE; k++) {
        MvidSeen *s = &m->seen[(key + k) & (MVID_DRAWS - 1)];
        if (s->key == key) {
            if (s->f0 != frame) s->f1 = s->f0, s->f0 = frame;
            return;
        }
        if (!old && (!s->key || frame - s->f0 > 1)) old = s;
    }
    if (!old) {
        m->lost++;
        return;
    }
    *old = (MvidSeen){key, frame, 0};
}

static inline int mvid_last(const Mvid *m, uint64_t key, uint32_t frame) {
    for (uint32_t k = 0; k < MVID_PROBE; k++) {
        const MvidSeen *s = &m->seen[(key + k) & (MVID_DRAWS - 1)];
        if (s->key == key) return s->f0 == frame - 1 || (s->f0 == frame && s->f1 == frame - 1);
    }
    return 0;
}

// Notes a draw and its blocks (a[i]: 0 where the draw's position does not read that bank).
static inline void mvid_note(Mvid *m, uint32_t frame, uint64_t draw, const uint64_t a[MVID_BANKS]) {
    static const uint64_t none[MVID_BANKS];
    mvid_put(m, mvid_key(draw, a), frame);
    mvid_put(m, mvid_key(~draw, none), frame);   // the draw alone: tells a new draw from a new block
}

static inline MvidPair *mvid_pair(Mvid *m, int bank, uint64_t addr, uint32_t frame, int add) {
    uint64_t a = addr | (uint64_t)(bank + 1);   // blocks are 256-byte aligned
    uint32_t i = (uint32_t)(mvid_mix(0, a) >> 20);
    MvidPair *old = NULL;
    for (uint32_t k = 0; k < MVID_PROBE; k++) {
        MvidPair *p = &m->pair[(i + k) & (MVID_PAIRS - 1)];
        if (p->addr == a) return p;
        if (!old && (!p->addr || frame - p->frame > 2)) old = p;
    }
    if (!add || !old) return NULL;
    *old = (MvidPair){a, 0, frame, 0};
    return old;
}

static inline uint64_t mvid_partner(Mvid *m, int bank, uint64_t addr, uint32_t frame) {
    MvidPair *p = mvid_pair(m, bank, addr, frame, 0);
    return p && p->partner && frame - p->frame <= 2 ? p->partner : 0;
}

static inline void mvid_link(Mvid *m, int bank, uint64_t addr, uint64_t partner, uint32_t frame) {
    MvidPair *p = mvid_pair(m, bank, addr, frame, 1);
    if (!p) return;
    if (p->partner != partner || frame - p->frame > 2) p->partner = partner, p->turns = 0;
    if (p->frame != frame || !p->turns) p->turns++;
    p->frame = frame;
}

// A pair another object's draw contradicts (its only candidate was taken by it): forgotten on both sides. A wrong first
// guess in a row of equal meshes would otherwise hold itself up, every object paired with its neighbour's copy.
static inline void mvid_unlink(Mvid *m, int bank, uint64_t addr, uint32_t frame) {
    MvidPair *p = mvid_pair(m, bank, addr, frame, 0);
    if (!p) return;
    MvidPair *q = p->partner ? mvid_pair(m, bank, p->partner, frame, 0) : NULL;
    if (q && q->partner == addr) q->partner = 0, q->turns = 0;
    p->partner = 0, p->turns = 0;
}

// Last frame's blocks of the object this draw shows: prev[i] for each a[i] that is not 0 (step[i]: the distance of its
// copies). MVID_SELF: every block is bound where it was; MVID_ONLY: one candidate left; MVID_PAIR: the known partner.
// *turns (MVID_PAIR and MVID_ONLY): how often the least known pair was seen taking turns, this one included; below
// MVID_SURE the caller also compares the values.
static inline int mvid_pick(Mvid *m, uint32_t frame, uint64_t draw, const uint64_t a[MVID_BANKS],
                            const uint64_t step[MVID_BANKS], uint64_t prev[MVID_BANKS], uint32_t *turns) {
    static const uint64_t none[MVID_BANKS];
    *turns = 0;
    int best_self = -1, n = 0, paired = 0;
    uint64_t pick[MVID_BANKS] = {0}, taken[MVID_BANKS] = {0};
    for (int c = 0; c < 27; c++) {
        uint64_t t[MVID_BANKS];
        int d = c, ok = 1, self = 0, known = 1;
        for (int i = 0; i < MVID_BANKS && ok; i++, d /= 3) {
            int w = d % 3;
            t[i] = a[i];
            if (!a[i]) ok = !w;
            else if (!w) self++;
            else if (!step[i] || (w == 2 && a[i] < step[i])) ok = 0;
            else t[i] = w == 1 ? a[i] + step[i] : a[i] - step[i];
        }
        if (!ok || self < best_self || !mvid_last(m, mvid_key(draw, t), frame)) continue;
        for (int i = 0; i < MVID_BANKS && ok; i++) {
            if (t[i] == a[i]) continue;
            uint64_t back = mvid_partner(m, i, t[i], frame);
            if (back && back != a[i]) ok = 0, taken[i] = t[i];   // takes turns with another block: another object's
            // both must name each other: a wrong first guess leaves a one-sided link
            if (back != a[i] || mvid_partner(m, i, a[i], frame) != t[i]) known = 0;
        }
        if (!ok) continue;
        // an unmoved block beats a neighbour, and a known pair beats a neighbour nothing is known of
        if (self > best_self || known > paired) best_self = self, paired = known, n = 0;
        else if (known < paired) continue;
        if (!n++) memcpy(pick, t, sizeof pick);
    }
    if (!n)
        for (int i = 0; i < MVID_BANKS; i++)
            if (taken[i]) mvid_unlink(m, i, taken[i], frame);
    if (!n) return mvid_last(m, mvid_key(~draw, none), frame) ? MVID_NONE : MVID_NEW_DRAW;
    if (n > 1) return MVID_AMBIG;
    memcpy(prev, pick, sizeof pick);
    int moved = 0, have_turns = 0;
    *turns = 0;
    for (int i = 0; i < MVID_BANKS; i++) {
        if (pick[i] == a[i]) continue;
        moved = 1;
        mvid_link(m, i, a[i], pick[i], frame), mvid_link(m, i, pick[i], a[i], frame);
        MvidPair *p = mvid_pair(m, i, a[i], frame, 0);
        uint32_t k = p ? p->turns : 0;
        if (!have_turns || k < *turns) *turns = k, have_turns = 1;
    }
    return !moved ? MVID_SELF : paired ? MVID_PAIR : MVID_ONLY;
}
#endif
