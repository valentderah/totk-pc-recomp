// Live button prompts (game 1.4.3): the Controls page and the Special Controls tips follow the device in use. After
// PR #1641 (dx09271, runtime/ov_controls.c), reworked so that neither the game's archive nor any texture storage is
// written; controls.bin keeps PR #1641's version 3 layout (version 4 adds a section) (tools/controls_page.py, tools/action_guide.py).
//
// - Pictures. The page's controller picture and its shadow are ASTC, block-linear textures of the Common layout
//   archive. vk_texture.c upload_controls knows them at their first upload by the FNV-1a 64 of their storage's first
//   bytes (any set's: the RomFS start choice may have put a device's in the archive) and from then on uploads a copy
//   of the storage with the set shown laid over it (prompts_controls_storage), through the same CPU path as the game's
//   bytes. A new set or a new keyboard picture changes prompts_controls_generation, which uploads them again.
// - The keyboard and mouse picture marks the keys the page's buttons are bound to (the user's PR #1641 design, its
//   painter and encoder ported unchanged). The worker thread paints the rings over controls.bin's keyboard picture
//   and encodes it as ASTC 4x4 in the storage layout whenever the bindings change while it is shown, then publishes
//   it; the render thread only copies the published buffer.
// - Lines. The page's callout lines and the tips' callouts are panes whose places, sizes and visibility Pattern
//   animations set, one frame per controller type; controls.bin has each set's copy of them. The curves are read from
//   set 0's copy once (as PR #1641 ov_controls.c read_curves did for the tips) into tables of values per set and
//   frame. On each Layout::Calculate of a layout that has those panes, the frame shown is found from the panes (they
//   hold some set's values at that frame) and the shown set's values go into the panes, as prompts_diamond.c moves
//   the diamond's panes (pane + 0x30 + 4 x target, the flags' dirty bit). The keyboard's page has its lines hidden
//   (PR #1641 hide_lines, applied to a copy of set 0's Pattern).
//
// controls.bin (version 3, or version 4, which has one more section at the end; little endian): 'TKCP', u32 version,
// archive size, slots, Pattern offset, Pattern bytes,
// picture bytes, shadow bytes, sets; slots x (u32 offset, kind); sets x (picture, shadow, Pattern); u32 width and height
// in blocks, block height, keys; the keyboard picture (luminance, alpha; PIC_W x PIC_H x 2); its shadow; keys x i16 x0,
// y0, x1, y1; the mouse's i16 x4; N_LINES x (u8 kind, f32 dir, hx, hy, hty, N_VALUES x (u8 n, u32 offsets[6])); f32
// box x, rows[4]; 'TKAG', u32 tips, tips x (u32 offset, size), (sets + 1) x the tips' animations. The slots' and
// regions' archive offsets are not used here (nothing is written to the archive).
// Version 4 (the upload path's need) adds one section at the end: 'TKTX', u32 n, n x (u32 kind: 9 a picture, 10 a
// shadow; u32 0; u64 the FNV-1a 64 of that texture's storage as the RomFS archive holds it, picture or shadow bytes
// long). Set 0 has only the first picture's and shadow's bytes, and the page has three of each (Pro, Grip, Console):
// without the list the upload knows only those two of the game's own. Version 3 still loads.
// Either version may end with one more optional section: 'TKXL', u32 sets, sets x the tips' animations, the tips for
// the Xbox pad layout (the game's A is the south button; tools/action_guide.py retarget) of each set but the keyboard's.
// Without it the tips are the Switch layout's for both layouts.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "input_map.h"
#include "pad_family.h"
#include "platform/platform.h"
#include "prompts_controls.h"

enum { PIC_W = 580, PIC_H = 340, N_LINES = 10, N_VALUES = 8, MAX_OFFS = 6, MAX_KEY_IDS = 128, MAX_GUIDES = 4,
       MAX_SETS = 8, MAX_SLOTS = 32, MAX_CURVES = 256, MAX_FRAMES = 64, MAX_ANIMS = 1 + MAX_GUIDES, PANE_NAME_N = 24,
       MAX_TEX = 16 };
enum { K_DOWN, K_UP, K_WINDOW, K_SIDE };                           // controls_page.py KINDS
enum { V_H_W, V_H_Y, V_V_X, V_V_H, V_E_X, V_E_Y, V_E_W, V_E_H };   // controls_page.py VALUES
// nn::ui2d (1.4.3), as prompts_diamond.c: Layout root pane and name; Pane parent, children, the floats an FLPA key
// sets (+0x30 + 4 x target), flags (bit 0 shown, bit 4 the matrix to be made again), name
enum { LYT_ROOT = 0x18, LYT_NAME = 0x30, PANE_PARENT = 0x18, PANE_CHILDREN = 0x20, PANE_LINK = 0x8, PANE_FLOATS = 0x30,
       PANE_FLAGS = 0x58, PANE_NAME = 0xb0, PANE_READ = 0xe0, PANE_SHOWN = 0x1, PANE_DIRTY = 0x10, T_SIZE_X = 8 };

typedef struct {
    uint8_t kind;
    float dir, hx, hy, hty;
    uint8_t n[N_VALUES];
    uint32_t off[N_VALUES][MAX_OFFS];   // offsets of each value's keys in the Pattern animation
} Line;

typedef struct {
    char name[PANE_NAME_N + 1];
    uint8_t vis, target, moves;          // moves: not the same in every set at some frame
    uint32_t keys, n, stride;
} Curve;

typedef struct {
    int guide;                           // a Special Controls tip's (the size compensation of PR #1641 tip_move)
    uint32_t n_curves, frames;
    Curve *curve;
    uint32_t *value;                     // [vsets][frames][curves]: the value's bits (FLVI: 0 or 1)
    // game threads, under `busy`
    uint64_t layout, root, name;
    uint64_t pane[MAX_CURVES];           // the pane of each curve, 0 none
    uint8_t found[MAX_CURVES];
} Anim;

static struct {
    uint8_t *data;
    uint32_t pat_size, pic_size, sh_size, sets;
    const uint8_t *set;                  // sets x (picture, shadow, Pattern)
    uint64_t *hash_pic, *hash_sh;        // per set
    int keyboard;
    uint32_t bw, bh, block_h, n_keys;
    const uint8_t *kbd_la, *kbd_shadow;
    int16_t key[MAX_KEY_IDS][4];
    Line line[N_LINES];
    uint8_t *kbd_pat;                    // set 0's Pattern with the lines hidden
    uint32_t n_guides, guide_size[MAX_GUIDES], guide_set;
    const uint8_t *guides;               // (sets + 1) x the tips' animations
    const uint8_t *xguides;              // sets x the tips' animations for the Xbox layout (NULL: none)
    uint32_t n_anims;
    Anim anim[MAX_ANIMS];                // 0 the page's Pattern, 1.. the tips
    uint32_t n_tex, tex_kind[MAX_TEX];   // version 4: every picture and shadow texture of the page, by the FNV-1a 64
    uint64_t tex_hash[MAX_TEX];          // of the game's own storage (set 0 has only the first of each)
} cb;
static volatile int32_t cb_active;

// Published by the worker, read by the render and game threads under pub_lock
static PlatMutex pub_lock = PLAT_MUTEX_INIT;
static volatile int32_t pub_set;         // the set shown: 0 the game's own, 1.. the devices', cb.sets the keyboard's
static volatile int32_t pub_xbox;        // 1: the tips take the Xbox layout's variant of the set (never with the keyboard)
static uint8_t *kbd_pic[2];
static int kbd_cur;
static volatile uint32_t pub_gen = 1;

static uint32_t u32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t u16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static uint64_t fnv64(const uint8_t *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}
static const uint8_t *set_pic(uint32_t s) { return cb.set + (uint64_t)s * (cb.pic_size + cb.sh_size + cb.pat_size); }
static const uint8_t *set_sh(uint32_t s) { return set_pic(s) + cb.pic_size; }
static const uint8_t *set_pat(uint32_t s) { return s == cb.sets ? cb.kbd_pat : set_sh(s) + cb.sh_size; }
// Value sets: 0..sets as the file has them (sets: the keyboard's), then, with the Xbox variants, sets + 1 + s for the
// tips of set s on the Xbox layout (the page's animation has no variant: those alias the sets themselves)
static uint32_t vsets(void) { return cb.xguides ? 2 * cb.sets + 1 : cb.sets + 1; }
// Animation a of set s (s == sets: the keyboard's)
static const uint8_t *anim_data(uint32_t a, uint32_t s) {
    const uint8_t *base = cb.guides;
    if (s > cb.sets) {
        s -= cb.sets + 1;
        base = cb.xguides;
    }
    if (!a) return set_pat(s);
    const uint8_t *p = base + (uint64_t)s * cb.guide_set;
    for (uint32_t i = 0; i + 1 < a; i++) p += cb.guide_size[i];
    return p;
}
static uint32_t anim_size(uint32_t a) { return a ? cb.guide_size[a - 1] : cb.pat_size; }

int prompts_controls_active(void) { return __atomic_load_n(&cb_active, __ATOMIC_ACQUIRE); }
uint32_t prompts_controls_generation(void) { return __atomic_load_n(&pub_gen, __ATOMIC_ACQUIRE); }

// ---- the keyboard picture (PR #1641 ov_controls.c: over, ring_box, astc_block, gob_offset, encode_picture, key_of)
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static void over(uint8_t *la, int x, int y, float c, float lum) {
    if (x < 0 || y < 0 || x >= PIC_W || y >= PIC_H || c <= 0) return;
    uint8_t *t = la + ((size_t)y * PIC_W + x) * 2;
    float a0 = t[1] / 255.0f, a = c + a0 * (1 - c);
    t[0] = (uint8_t)lroundf((lum * c + t[0] * a0 * (1 - c)) / (a > 1e-6f ? a : 1e-6f));
    t[1] = (uint8_t)lroundf(a * 255);
}

static void ring_box(uint8_t *la, float cx, float cy, float hw, float hh, float r, float ring, float lum) {
    for (int y = (int)(cy - hh - ring - 2); y <= (int)(cy + hh + ring + 2); y++)
        for (int x = (int)(cx - hw - ring - 2); x <= (int)(cx + hw + ring + 2); x++) {
            float qx = fabsf(x + 0.5f - cx) - hw + r, qy = fabsf(y + 0.5f - cy) - hh + r;
            float d = hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - r;
            d = fabsf(d + ring / 2) - ring / 2;
            over(la, x, y, clampf(0.5f - d, 0, 1), lum);
        }
}

// ASTC 4x4: one partition, luminance + alpha endpoints, dual plane (alpha its own), 2-bit weights: block mode 0x442
static const int weights4[4] = {0, 21, 43, 64};
static int nearest(int v, int lo, int hi) {
    int best = 0, err = 1 << 30;
    for (int i = 0; i < 4; i++) {
        int e = abs(lo * 64 + (hi - lo) * weights4[i] - v * 64);
        if (e < err) err = e, best = i;
    }
    return best;
}

static void astc_block(const uint8_t lum[16], const uint8_t alpha[16], uint8_t out[16]) {
    int l0 = 255, l1 = 0, a0 = 255, a1 = 0, seen = 0;
    for (int i = 0; i < 16; i++) {
        if (alpha[i]) seen = 1, l0 = lum[i] < l0 ? lum[i] : l0, l1 = lum[i] > l1 ? lum[i] : l1;
        a0 = alpha[i] < a0 ? alpha[i] : a0, a1 = alpha[i] > a1 ? alpha[i] : a1;
    }
    if (!seen) l0 = l1 = 0;
    uint64_t lo = 0x442 | (4ull << 13) | ((uint64_t)l0 << 17) | ((uint64_t)l1 << 25) | ((uint64_t)a0 << 33) |
                  ((uint64_t)a1 << 41) | (3ull << 62);
    uint64_t stream = 0, hi = 0;
    for (int i = 0; i < 16; i++) {
        stream |= (uint64_t)nearest(lum[i], l0, l1) << (4 * i);
        stream |= (uint64_t)nearest(alpha[i], a0, a1) << (4 * i + 2);
    }
    for (int k = 0; k < 64; k++)   // the weights run down from the block's top bit
        if (stream >> k & 1) hi |= 1ull << (63 - k);
    memcpy(out, &lo, 8), memcpy(out + 8, &hi, 8);
}

// Byte offset of (x bytes, y rows) in a block-linear surface (GOBs of 64 bytes x 8 rows), as button_icons.gob_offset
static uint64_t gob_offset(uint64_t x, uint64_t y, uint64_t width_gobs, uint64_t bh) {
    return (y / (8 * bh)) * 512 * bh * width_gobs + (x / 64) * 512 * bh + ((y % (8 * bh)) / 8) * 512 +
           ((x % 64) / 32) * 256 + ((y % 8) / 2) * 64 + ((x % 32) / 16) * 32 + (y % 2) * 16 + (x % 16);
}

static void encode_picture(const uint8_t *la, uint8_t *storage) {
    memset(storage, 0, cb.pic_size);
    uint64_t wg = (cb.bw * 16 + 63) / 64;
    for (uint32_t by = 0; by < cb.bh; by++)
        for (uint32_t bx = 0; bx < cb.bw; bx++) {
            uint8_t lum[16], alpha[16], block[16];
            for (int i = 0; i < 16; i++) {
                int x = (int)bx * 4 + i % 4, y = (int)by * 4 + i / 4;
                x = x < PIC_W ? x : PIC_W - 1, y = y < PIC_H ? y : PIC_H - 1;
                lum[i] = la[((size_t)y * PIC_W + x) * 2], alpha[i] = la[((size_t)y * PIC_W + x) * 2 + 1];
            }
            astc_block(lum, alpha, block);
            uint64_t at = gob_offset(bx * 16ull, by, wg, cb.block_h);
            if (at + 16 <= cb.pic_size) memcpy(storage + at, block, 16);
        }
}

static int key_drawn(int k) { return k > 0 && (uint32_t)k < cb.n_keys && cb.key[k][2] > cb.key[k][0]; }

// The key bound to action that the picture has: the first, or for Y (attack: the left mouse button and T by default)
// the first that is not a mouse button; 0 for none
static int key_of(const InputMap *m, int action) {
    uint8_t k[INPUT_BINDING_MAX];
    int n = input_map_keys_of(m, action, k, INPUT_BINDING_MAX);
    for (int i = 0; action == B_Y && i < n; i++)
        if ((k[i] < KEY_MOUSE_L || k[i] > KEY_MOUSE_X2) && key_drawn(k[i])) return k[i];
    for (int i = 0; i < n; i++)
        if (key_drawn(k[i])) return k[i];
    return 0;
}

// The keyboard picture with the keys of the page's buttons ringed, as ASTC storage into out (worker thread)
static int make_keyboard(uint8_t *out) {
    uint8_t *la = malloc((size_t)PIC_W * PIC_H * 2);
    InputMap *m = malloc(sizeof *m);
    if (!la || !m) { free(la); free(m); return 0; }
    memcpy(la, cb.kbd_la, (size_t)PIC_W * PIC_H * 2);
    input_map_snapshot(m);
    static const int actions[] = {B_A, B_B, B_X, B_Y, B_L, B_R, B_ZL, B_ZR, B_PLUS, B_MINUS, B_LEFT, B_UP, B_RIGHT,
                                  B_DOWN, B_SL_LEFT, B_SL_UP, B_SL_RIGHT, B_SL_DOWN, B_STICK_L, B_STICK_R};
    for (size_t i = 0; i < sizeof actions / sizeof *actions; i++) {
        int k = key_of(m, actions[i]);
        if (!k) continue;
        float cx = (cb.key[k][0] + cb.key[k][2]) / 2.0f, cy = (cb.key[k][1] + cb.key[k][3]) / 2.0f;
        ring_box(la, cx, cy, (cb.key[k][2] - cb.key[k][0]) / 2.0f + 1.5f, (cb.key[k][3] - cb.key[k][1]) / 2.0f + 1.5f,
                 4, 2.2f, 235);
    }
    encode_picture(la, out);
    free(m);
    free(la);
    return 1;
}

// PR #1641 hide_lines: the keyboard's page lists the keys in its labels, so its lines have no run, no rise, the
// diamonds no size, the dots far above the page
static void setv(uint8_t *pat, const Line *l, int v, float value) {
    for (int k = 0; k < l->n[v]; k++)
        if (l->off[v][k] + 4 <= cb.pat_size) memcpy(pat + l->off[v][k], &value, 4);
}
static void hide_lines(uint8_t *pat) {
    for (int i = 0; i < N_LINES; i++) {
        const Line *l = &cb.line[i];
        setv(pat, l, V_H_W, 0), setv(pat, l, V_V_H, 0);
        if (l->kind == K_WINDOW) setv(pat, l, V_E_W, 0), setv(pat, l, V_E_H, 0);
        else setv(pat, l, V_E_Y, 4000);
    }
}

// ---- the set for the device in use, and the worker that publishes it
static int wanted_xbox(void) { return cb.xguides && input_prompts_pad_layout() == PAD_LAYOUT_XBOX; }

static int wanted(void) {
    int style = input_prompts_active_style();
    if (style == PROMPTS_PC) return cb.keyboard ? (int)cb.sets : 0;
    if (style == PROMPTS_PLAYSTATION) return cb.sets > 3 ? 3 : 0;
    if (style != PROMPTS_XBOX) return 0;
    int s;
    switch (input_prompts_pad_family()) {
    case PAD_FAMILY_DECK: s = 1; break;
    case PAD_FAMILY_STEAM: s = cb.sets > 4 ? 4 : 1; break;   // a file without the Steam Controller's: the Deck's names
    default: s = 2;
    }
    return (uint32_t)s < cb.sets ? s : 0;
}

static void publish(int set, int xbox, int new_kbd) {
    static uint32_t serial;
    plat_mutex_lock(&pub_lock);
    if (new_kbd) kbd_cur ^= 1;
    __atomic_store_n(&pub_xbox, xbox, __ATOMIC_RELEASE);
    __atomic_store_n(&pub_set, set, __ATOMIC_RELEASE);
    uint32_t g = ++serial * 2654435761u;
    __atomic_store_n(&pub_gen, g ? g : 1, __ATOMIC_RELEASE);
    plat_mutex_unlock(&pub_lock);
}

static void controls_worker(void *arg) {
    (void)arg;
    int shown = 0, shown_xbox = 0, built = 0;
    uint32_t built_gen = 0;
    for (;;) {
        plat_sleep_ms(50);
        int want = wanted();
        uint32_t g = input_prompts_generation();
        if (want == (int)cb.sets && (!built || g != built_gen || shown != want)) {
            // into the buffer not published: the render thread copies only the published one, under pub_lock
            if (make_keyboard(kbd_pic[kbd_cur ^ 1])) {
                built = 1, built_gen = g;
                publish(want, 0, 1);
                if (shown != want) rt_log("controls: the Controls page shows the keyboard");
                shown = want, shown_xbox = 0;
            }
        } else if (want != (int)cb.sets && (want != shown || wanted_xbox() != shown_xbox)) {
            int xbox = wanted_xbox();
            publish(want, xbox, 0);
            rt_log("controls: the Controls page shows set %d%s", want, xbox ? " (Xbox layout tips)" : "");
            shown = want, shown_xbox = xbox;
        }
    }
}

// ---- the animations' curves (PR #1641 read_curves, for the page's Pattern and each tip)
static int read_curves(uint32_t a) {
    Anim *an = &cb.anim[a];
    const uint8_t *f = anim_data(a, 0);
    uint32_t size = anim_size(a), pos = size >= 8 ? u16(f + 6) : size;
    Curve c[MAX_CURVES];
    uint32_t n = 0, frames = 0;
    while (pos + 0x14 <= size) {
        uint32_t len = u32(f + pos + 4);
        if (!len || len > size - pos) return 0;
        if (!memcmp(f + pos, "pai1", 4)) {
            uint32_t table = pos + u32(f + pos + 0x10), entries = u16(f + pos + 0xe);
            for (uint32_t e = 0; e < entries; e++) {
                if (table + 4 * e + 4 > size) return 0;
                uint32_t eo = pos + u32(f + table + 4 * e);
                if (eo + 32 > size || eo + 32 + 4 * f[eo + 28] > size) return 0;
                for (uint32_t t = 0; t < f[eo + 28]; t++) {
                    uint32_t to = eo + u32(f + eo + 32 + 4 * t);
                    if (to + 8 > size || to + 8 + 4 * f[to + 4] > size) return 0;
                    int vis = !memcmp(f + to, "FLVI", 4);
                    if (!vis && memcmp(f + to, "FLPA", 4)) continue;
                    for (uint32_t k = 0; k < f[to + 4]; k++) {
                        uint32_t io = to + u32(f + to + 8 + 4 * k);
                        if (io + 12 > size || n == MAX_CURVES) return 0;
                        Curve v = {.vis = (uint8_t)vis, .target = f[io + 1], .keys = io + 12, .n = u16(f + io + 4),
                                   .stride = f[io + 2] == 2 ? 12 : 8};
                        if (!v.n || v.keys + (uint64_t)v.n * v.stride > size || v.target > (vis ? 0 : 9)) return 0;
                        memcpy(v.name, f + eo, PANE_NAME_N);
                        for (uint32_t s = 1; s < vsets(); s++)
                            v.moves |= memcmp(anim_data(a, s) + v.keys, f + v.keys, (size_t)v.n * v.stride) != 0;
                        float end;
                        memcpy(&end, f + v.keys + (v.n - 1) * v.stride, 4);
                        if (v.moves && end >= frames && end < MAX_FRAMES) frames = (uint32_t)end + 1;
                        c[n++] = v;
                    }
                }
            }
        }
        pos += len;
    }
    if (!n || !frames) return 0;
    an->curve = malloc(sizeof *c * n);
    an->value = malloc(sizeof *an->value * vsets() * frames * n);
    if (!an->curve || !an->value) return 0;
    memcpy(an->curve, c, sizeof *c * n);
    an->n_curves = n, an->frames = frames, an->guide = a > 0;
    // the value of each curve at each frame: the last key at or before it (4 bytes: a float, FLVI's an integer)
    for (uint32_t s = 0; s < vsets(); s++)
        for (uint32_t fr = 0; fr < frames; fr++)
            for (uint32_t i = 0; i < n; i++) {
                const uint8_t *k = anim_data(a, s) + c[i].keys;
                uint32_t v = u32(k + 4);
                for (uint32_t j = 0; j < c[i].n; j++) {
                    float at;
                    memcpy(&at, k + j * c[i].stride, 4);
                    if (at <= fr + 1e-4f) v = u32(k + j * c[i].stride + 4);
                }
                if (c[i].vis) v = v != 0;
                an->value[((uint64_t)s * frames + fr) * n + i] = v;
            }
    return 1;
}

// ---- loading (the thread that loads the RomFS overlays: the only file I/O)
static int load_fail(const char *path, const char *why) {
    rt_log("controls: %s %s; the Controls page keeps the game's pictures and lines", path, why);
    for (uint32_t a = 0; a < MAX_ANIMS; a++) free(cb.anim[a].curve), free(cb.anim[a].value);
    free(cb.hash_pic), free(cb.hash_sh), free(cb.kbd_pat), free(cb.data);
    memset(&cb, 0, sizeof cb);
    return 0;
}

int prompts_controls_load(const char *dir) {
    if (rt_game_version != 143 || prompts_controls_active()) return 0;
    char path[2200];
    if (snprintf(path, sizeof path, "%s/controls.bin", dir) >= (int)sizeof path) return 0;
    uint64_t n = 0;
    uint8_t *d = plat_file_read(path, &n);
    if (!d) {
        rt_log("controls: no %s; the Controls page keeps the game's pictures and lines", path);
        return 0;
    }
    cb.data = d;
    uint32_t h[8];
    if (n < 36 || memcmp(d, "TKCP", 4)) return load_fail(path, "is not a controls.bin");
    memcpy(h, d + 4, sizeof h);
    if (h[0] != 3 && h[0] != 4) return load_fail(path, "is not version 3 or 4");
    cb.pat_size = h[4], cb.pic_size = h[5], cb.sh_size = h[6], cb.sets = h[7];
    uint64_t per = (uint64_t)cb.pic_size + cb.sh_size + cb.pat_size, at = 36 + 8ull * h[2];
#define NEED(bytes) do { if ((uint64_t)(bytes) > n - at) return load_fail(path, "is cut short"); } while (0)
    if (h[2] > MAX_SLOTS || cb.sets < 1 || cb.sets > MAX_SETS || !cb.pic_size || !cb.sh_size || !cb.pat_size || n < at)
        return load_fail(path, "is out of range");
    NEED(per * cb.sets);
    cb.set = d + at, at += per * cb.sets;
    NEED(16);
    cb.bw = u32(d + at), cb.bh = u32(d + at + 4), cb.block_h = u32(d + at + 8), cb.n_keys = u32(d + at + 12);
    at += 16;
    if (cb.n_keys > MAX_KEY_IDS || cb.bw * 4 < PIC_W || cb.bh * 4 < PIC_H || !cb.block_h || cb.block_h > 32)
        return load_fail(path, "has a keyboard picture out of range");
    NEED((uint64_t)PIC_W * PIC_H * 2 + cb.sh_size + 8ull * cb.n_keys + 8 + N_LINES * (17 + N_VALUES * 25) + 20 + 8);
    cb.kbd_la = d + at, at += (uint64_t)PIC_W * PIC_H * 2;
    cb.kbd_shadow = d + at, at += cb.sh_size;
    memcpy(cb.key, d + at, 8ull * cb.n_keys), at += 8ull * cb.n_keys + 8;   // (and the mouse's box, not used)
    for (int i = 0; i < N_LINES; i++) {
        Line *l = &cb.line[i];
        l->kind = d[at];
        memcpy(&l->dir, d + at + 1, 4), memcpy(&l->hx, d + at + 5, 4), memcpy(&l->hy, d + at + 9, 4);
        memcpy(&l->hty, d + at + 13, 4);
        at += 17;
        for (int v = 0; v < N_VALUES; v++, at += 25) {
            l->n[v] = d[at] > MAX_OFFS ? MAX_OFFS : d[at];
            memcpy(l->off[v], d + at + 1, 4 * MAX_OFFS);
        }
    }
    at += 20;   // the face buttons' label box (box_x, rows): PR #1641 kept them for its labels, not used here
    if (memcmp(d + at, "TKAG", 4)) return load_fail(path, "has no Special Controls tips");
    cb.n_guides = u32(d + at + 4), at += 8;
    if (cb.n_guides > MAX_GUIDES) return load_fail(path, "has too many Special Controls tips");
    NEED(8ull * cb.n_guides);
    for (uint32_t i = 0; i < cb.n_guides; i++) cb.guide_size[i] = u32(d + at + 8 * i + 4), cb.guide_set += cb.guide_size[i];
    at += 8ull * cb.n_guides;
    NEED((uint64_t)cb.guide_set * (cb.sets + 1));
    cb.guides = d + at, at += (uint64_t)cb.guide_set * (cb.sets + 1);
    if (h[0] >= 4) {   // the game's own picture and shadow textures, each by its hash
        NEED(8);
        if (memcmp(d + at, "TKTX", 4) || u32(d + at + 4) > MAX_TEX) return load_fail(path, "has no texture list");
        cb.n_tex = u32(d + at + 4), at += 8;
        NEED(16ull * cb.n_tex);
        for (uint32_t i = 0; i < cb.n_tex; i++, at += 16) {
            cb.tex_kind[i] = u32(d + at);
            memcpy(&cb.tex_hash[i], d + at + 8, 8);
            if (cb.tex_kind[i] != PC_TEX_PICTURE && cb.tex_kind[i] != PC_TEX_SHADOW)
                return load_fail(path, "has a texture of an unknown kind");
        }
    }
    if (n - at >= 8 && !memcmp(d + at, "TKXL", 4)) {   // the tips for the Xbox layout
        if (u32(d + at + 4) != cb.sets) return load_fail(path, "has Xbox layout tips of another number of sets");
        at += 8;
        NEED((uint64_t)cb.guide_set * cb.sets);
        cb.xguides = d + at, at += (uint64_t)cb.guide_set * cb.sets;
    }
    if (at != n) return load_fail(path, "has bytes after its last section");
#undef NEED
    cb.keyboard = 1;
    cb.kbd_pat = malloc(cb.pat_size);
    cb.hash_pic = calloc(cb.sets, 8), cb.hash_sh = calloc(cb.sets, 8);
    kbd_pic[0] = malloc(cb.pic_size), kbd_pic[1] = malloc(cb.pic_size);
    if (!cb.kbd_pat || !cb.hash_pic || !cb.hash_sh || !kbd_pic[0] || !kbd_pic[1])
        return load_fail(path, "does not fit in memory");
    memcpy(cb.kbd_pat, set_pat(0), cb.pat_size);
    hide_lines(cb.kbd_pat);
    for (uint32_t s = 0; s < cb.sets; s++)
        cb.hash_pic[s] = fnv64(set_pic(s), cb.pic_size), cb.hash_sh[s] = fnv64(set_sh(s), cb.sh_size);
    cb.n_anims = 1 + cb.n_guides;
    for (uint32_t a = 0; a < cb.n_anims; a++)
        if (!read_curves(a)) {
            rt_log("controls: animation %u of %s does not read: its callouts stay the game's", a, path);
            free(cb.anim[a].curve), free(cb.anim[a].value);
            memset(&cb.anim[a], 0, sizeof cb.anim[a]);
        }
    if (!plat_thread_spawn(controls_worker, NULL, "controls", 0)) return load_fail(path, "got no worker thread");
    __atomic_store_n(&cb_active, 1, __ATOMIC_RELEASE);
    __atomic_fetch_or(&g_fnprof, FNPROF_DIAMOND, __ATOMIC_SEQ_CST);   // Layout::Calculate: the lines
    rt_log("controls: %u sets, a keyboard of %u keys, %u tips from %s", cb.sets, cb.n_keys, cb.n_guides, path);
    return 1;
}

// ---- the upload (render thread)
int prompts_controls_match(const void *storage, uint64_t size) {
    if (!prompts_controls_active() || !storage) return 0;
    // (the texture's storage is the BNTX texture's data: its size, or a little more for alignment)
    int pic = size >= cb.pic_size && size - cb.pic_size < 4096, sh = size >= cb.sh_size && size - cb.sh_size < 4096;
    uint64_t hp = pic ? fnv64(storage, cb.pic_size) : 0, hs = sh ? fnv64(storage, cb.sh_size) : 0;
    for (uint32_t s = 0; s < cb.sets; s++) {
        if (pic && hp == cb.hash_pic[s]) return PC_TEX_PICTURE;
        if (sh && hs == cb.hash_sh[s]) return PC_TEX_SHADOW;
    }
    for (uint32_t i = 0; i < cb.n_tex; i++)
        if ((cb.tex_kind[i] == PC_TEX_PICTURE && pic && hp == cb.tex_hash[i]) ||
            (cb.tex_kind[i] == PC_TEX_SHADOW && sh && hs == cb.tex_hash[i]))
            return (int)cb.tex_kind[i];
    return 0;
}

int prompts_controls_storage(int id, uint8_t *out, uint64_t size, uint32_t *gen) {
    if (!prompts_controls_active()) return 0;
    plat_mutex_lock(&pub_lock);
    uint32_t s = (uint32_t)pub_set;
    *gen = __atomic_load_n(&pub_gen, __ATOMIC_RELAXED);
    int kbd = s == cb.sets;
    const uint8_t *src = id == PC_TEX_PICTURE ? (kbd ? kbd_pic[kbd_cur] : set_pic(s))
                         : id == PC_TEX_SHADOW ? (kbd ? cb.kbd_shadow : set_sh(s)) : NULL;
    uint64_t len = id == PC_TEX_PICTURE ? cb.pic_size : cb.sh_size;
    if (src) memcpy(out, src, len < size ? len : size);   // (set 0 too: the RomFS may start with a device's)
    plat_mutex_unlock(&pub_lock);
    return src != NULL;
}

// ---- the lines (game threads, Layout::Calculate)
static volatile int32_t busy;
static int ok_at(uint64_t p, uint64_t n) { return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n); }
static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }

static uint32_t a_value(const Anim *an, uint32_t s, uint32_t f, uint32_t i) {
    return an->value[((uint64_t)s * an->frames + f) * an->n_curves + i];
}
static float as_float(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static float pane_float(uint64_t pane, uint8_t target) {
    float f;
    memcpy(&f, (const void *)(uintptr_t)(pane + PANE_FLOATS + 4u * target), 4);
    return f;
}
static int pane_is(const Anim *an, uint32_t i, uint32_t v) {
    uint64_t p = an->pane[i];
    if (an->curve[i].vis) return (*(const volatile uint8_t *)(uintptr_t)(p + PANE_FLAGS) & PANE_SHOWN) == (v != 0);
    return fabsf(pane_float(p, an->curve[i].target) - as_float(v)) < 0.06f;
}

static int walk(Anim *an, uint64_t pane, int depth, int *seen) {
    if (depth > 16 || ++*seen > 4000 || !ok_at(pane, PANE_READ)) return 0;
    const char *nm = (const char *)(uintptr_t)(pane + PANE_NAME);
    for (uint32_t i = 0; i < an->n_curves; i++)
        if (!strncmp(nm, an->curve[i].name, PANE_NAME_N)) an->pane[i] = pane, an->found[i]++;
    uint64_t head = pane + PANE_CHILDREN;
    int n = 0;
    for (uint64_t link = rd64(head); link != head && n < 512; link = rd64(link), n++) {
        if (!ok_at(link, 16)) return 0;
        uint64_t child = link - PANE_LINK;
        if (!ok_at(child, PANE_READ) || rd64(child + PANE_PARENT) != pane || !walk(an, child, depth + 1, seen)) return 0;
    }
    return 1;
}

// PR #1641 tip_score: -1 when the panes are not set s's frame f, else how many of the other values they share
static int score(const Anim *an, uint32_t s, uint32_t f) {
    int n = 0, sc = 0;
    for (uint32_t i = 0; i < an->n_curves; i++) {
        if (!an->curve[i].moves || an->curve[i].vis) continue;
        if (an->found[i] != 1 || !pane_is(an, i, a_value(an, s, f, i))) return -1;
        n++;
    }
    if (n < (an->guide ? 20 : 1)) return -1;
    for (uint32_t i = 0; i < an->n_curves; i++)
        if ((!an->curve[i].moves || an->curve[i].vis) && an->found[i] == 1) sc += pane_is(an, i, a_value(an, s, f, i));
    return sc;
}
static int same_result(const Anim *an, uint32_t s, uint32_t a, uint32_t b) {
    for (uint32_t i = 0; i < an->n_curves; i++)
        if (an->curve[i].moves && a_value(an, s, a, i) != a_value(an, s, b, i)) return 0;
    return 1;
}

// Why the panes of a layout the animation was found in take no set's values (the first few times, to the log): how many
// of its panes were found, and for the frame of set 0 that agrees with most of them the first values that differ.
static void diag_move(const Anim *an, int best, int clear) {
    static int budget = 6;
    if (budget <= 0) return;
    budget--;
    uint32_t one = 0, none = 0, many = 0, moving = 0;
    for (uint32_t i = 0; i < an->n_curves; i++) {
        one += an->found[i] == 1, none += an->found[i] == 0, many += an->found[i] > 1;
        moving += an->curve[i].moves && !an->curve[i].vis;
    }
    rt_log("controls: %s's panes take no set's values (best %d, %s): %u curves, %u found once, %u missing, %u more than "
           "once, %u that move", an->guide ? "a tip" : "the page", best, clear ? "clear" : "frames disagree", an->n_curves,
           one, none, many, moving);
    uint32_t bf = 0;
    int bs = -1;
    for (uint32_t f = 0; f < an->frames; f++) {
        int n = 0;
        for (uint32_t i = 0; i < an->n_curves; i++)
            if (an->curve[i].moves && !an->curve[i].vis && an->found[i] == 1 && pane_is(an, i, a_value(an, 0, f, i))) n++;
        if (n > bs) bs = n, bf = f;
    }
    int shown = 0;
    for (uint32_t i = 0; i < an->n_curves && shown < 6; i++) {
        if (!an->curve[i].moves || an->curve[i].vis || an->found[i] != 1) continue;
        if (pane_is(an, i, a_value(an, 0, bf, i))) continue;
        rt_log("controls:   %s target %u is %g, set 0 frame %u has %g", an->curve[i].name, an->curve[i].target,
               pane_float(an->pane[i], an->curve[i].target), bf, as_float(a_value(an, 0, bf, i)));
        shown++;
    }
    for (uint32_t i = 0; i < an->n_curves && shown < 9; i++)
        if (an->curve[i].moves && an->found[i] != 1) {
            rt_log("controls:   %s is %s", an->curve[i].name, an->found[i] ? "in the tree twice" : "not in the tree");
            shown++;
        }
}

// PR #1641 tip_move: the frame the panes show, when every best candidate leads to the same values of set want; then
// the panes get want's values. The number of values written.
static int move(Anim *an, uint32_t want) {
    int best = -1, clear = 0;
    uint32_t frame = 0;
    for (uint32_t s = 0; s < vsets(); s++)
        for (uint32_t f = 0; f < an->frames; f++) {
            int sc = score(an, s, f);
            if (sc < 0 || sc < best) continue;
            if (sc > best) best = sc, clear = 1, frame = f;
            else if (!same_result(an, want, f, frame)) clear = 0;
        }
    if (best < 0 || !clear) {
        diag_move(an, best, clear);
        return 0;
    }
    int changed = 0;
    for (uint32_t i = 0; i < an->n_curves; i++) {
        const Curve *c = &an->curve[i];
        uint32_t v = a_value(an, want, frame, i);
        uint64_t p = an->pane[i];
        if (!c->moves || an->found[i] != 1 || pane_is(an, i, v)) continue;
        mem_thaw(p + PANE_FLOATS, PANE_FLAGS + 1 - PANE_FLOATS);
        volatile uint8_t *flags = (volatile uint8_t *)(uintptr_t)(p + PANE_FLAGS);
        if (c->vis) {
            *flags = (uint8_t)((*flags & ~PANE_SHOWN) | (v ? PANE_SHOWN : 0));
        } else {
            float was = pane_float(p, c->target), to = as_float(v);
            memcpy((void *)(uintptr_t)(p + PANE_FLOATS + 4u * c->target), &to, 4);
            if (an->guide && c->target == T_SIZE_X) {   // PR #1641: the line's middle half its width from its near end
                float x = pane_float(p, 0) + (to - was) / 2;
                memcpy((void *)(uintptr_t)(p + PANE_FLOATS), &x, 4);
            }
        }
        *flags |= PANE_DIRTY;
        changed++;
    }
    return changed;
}

// Layouts seen to have none of an animation's panes (bit a), by address; a layout's instance is (address, root, name)
static struct { uint64_t x0, root, name; uint32_t miss; } seen_lyt[256];

static int instance_live(const Anim *an) {
    return an->layout && ok_at(an->layout, LYT_NAME + 8) && rd64(an->layout + LYT_ROOT) == an->root &&
           rd64(an->layout + LYT_NAME) == an->name;
}
static int panes_still(const Anim *an) {
    for (uint32_t i = 0; i < an->n_curves; i++)
        if (an->found[i] == 1 && (!ok_at(an->pane[i], PANE_READ) ||
                                  strncmp((const char *)(uintptr_t)(an->pane[i] + PANE_NAME), an->curve[i].name,
                                          PANE_NAME_N)))
            return 0;
    return 1;
}

void prompts_controls_layout_hit(uint64_t x0) {
    if (!prompts_controls_active() || !ok_at(x0, LYT_NAME + 8)) return;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    uint32_t want = (uint32_t)__atomic_load_n(&pub_set, __ATOMIC_ACQUIRE);
    int xbox = __atomic_load_n(&pub_xbox, __ATOMIC_ACQUIRE) && cb.xguides && want < cb.sets;
    uint64_t root = rd64(x0 + LYT_ROOT), name = rd64(x0 + LYT_NAME);
    unsigned slot = (unsigned)(x0 >> 4) & 255;
    if (seen_lyt[slot].x0 != x0 || seen_lyt[slot].root != root || seen_lyt[slot].name != name)
        seen_lyt[slot].x0 = x0, seen_lyt[slot].root = root, seen_lyt[slot].name = name, seen_lyt[slot].miss = 0;
    for (uint32_t a = 0; a < cb.n_anims; a++) {
        Anim *an = &cb.anim[a];
        if (!an->n_curves || (seen_lyt[slot].miss >> a & 1)) continue;
        if (an->layout != x0 || an->root != root || an->name != name) {
            if (instance_live(an)) continue;   // the screen it follows is still there (a part may be in two trees)
            Anim tmp = *an;
            memset(tmp.pane, 0, sizeof tmp.pane), memset(tmp.found, 0, sizeof tmp.found);
            int seen = 0, found = 0;
            // The walk may stop at a pane of the tree it cannot follow once it has met them all (the Controls page's
            // layout does, on the Deck); a result counts then only when every pane of the animation was met once.
            int complete = ok_at(root, PANE_READ) && walk(&tmp, root, 0, &seen), all_once = 1;
            for (uint32_t i = 0; i < tmp.n_curves; i++) all_once &= tmp.found[i] == 1;
            if (complete || all_once)
                for (uint32_t i = 0; i < tmp.n_curves; i++) found += tmp.found[i] == 1 && tmp.curve[i].moves;
            if (!found) {
                // Rate-limited: the first few misses of the page's animation that came close
                static int near_budget = 4;
                int near = 0, once = 0, twice = 0, mv = 0, mv_once = 0;
                for (uint32_t i = 0; i < tmp.n_curves; i++) {
                    near += tmp.found[i] != 0;
                    once += tmp.found[i] == 1, twice += tmp.found[i] > 1;
                    mv += tmp.curve[i].moves, mv_once += tmp.curve[i].moves && tmp.found[i] == 1;
                }
                if (a == 0 && near > 3 && near_budget-- > 0)
                    rt_log("controls: %d of the page's %u panes are in the layout at %#llx but none can be used (the "
                           "search %s): %d found once, %d more than once, %d curves move, %d of them found once", near,
                           tmp.n_curves, (unsigned long long)x0, seen > 4000 ? "was cut off" : "ended early", once,
                           twice, mv, mv_once);
                seen_lyt[slot].miss |= 1u << a;
                continue;
            }
            tmp.layout = x0, tmp.root = root, tmp.name = name;
            *an = tmp;
            rt_log("controls: %s's panes in the layout at %#llx (%d that move)",
                   a ? "a Special Controls tip" : "the Controls page", (unsigned long long)x0, found);
        }
        if (!panes_still(an)) {
            an->layout = 0;
            continue;
        }
        uint32_t w = a && xbox ? cb.sets + 1 + want : want;   // (the page has no variant)
        int changed = move(an, w);
        static uint32_t logged[MAX_ANIMS];
        if (changed && logged[a] != w + 1) {
            logged[a] = w + 1;
            rt_log("controls: %s follows set %u%s (%d values)", a ? "a Special Controls tip" : "the Controls page", want,
                   a && xbox ? " in the Xbox layout" : "", changed);
        }
    }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}
