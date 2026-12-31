// Adapted from SavageWindRecomp runtime/nvn/glyphs.c (MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp
// contributors, Copyright (c) 2026 Peiikai). Renders TotK's R8 HUD button guide textures (Nt_KeyTex*) directly into a
// Vulkan staging buffer. Guest RAM is never modified.
//
// The images come from the drawings the text prompts use (after PR #1641, button_icons.live_hud_icons): the live
// folder's hud_glyphs.bin (tools/button_icons.py live_hud_glyphs) holds, rasterized at the game's size, each variant's
// glyph of every button a guide image can show and every key's keycap. prompts_hud_load reads it once at start (the
// thread that loads the RomFS overlays, never the render thread); prompts_hud_draw copies the image of the button or
// key the image's action is bound to, and keeps the game's own image where the variant's drawing is the game's glyph of
// that very button (the Switch style as bound by default) or where there is no drawing (a pad's stick images, a key
// label the fonts lack). A live folder from an older setup has no hud_glyphs.bin: then the images are drawn here with
// SDF shapes and imstb_truetype with the embedded Roboto-Medium font (Apache-2.0, already shipped in runtime/ui/fonts/),
// as before.
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "prompts_hud.h"
#include "prompts_live.h"

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#pragma clang diagnostic pop

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
static const unsigned char g_roboto_ttf[] = {
#embed "ui/fonts/Roboto-Medium.ttf"
};
#pragma clang diagnostic pop

static PlatOnce g_font_once = PLAT_ONCE_INIT;
static stbtt_fontinfo g_font;
static int g_font_ok;

static void font_init(void *arg) {
    (void)arg;
    g_font_ok = stbtt_InitFont(&g_font, g_roboto_ttf, 0) != 0;
}

enum {
    PH_A = 1, PH_B, PH_X, PH_Y, PH_L, PH_ZL, PH_LST_UP, PH_LST_FULL
};

// Verified FNV-1a64 hashes of deswizzled R8_UNORM textures in Common.Product.140 (108x108) and Common.Product.110 (72x72)
// timg/__Combined.bntx.
static const struct { uint32_t w, h; uint64_t hash; uint8_t id; } k_hud_icons[] = {
    {108, 108, 0xfb4256aa32869dbdull, PH_A},
    {108, 108, 0xd21d6e6bb3e91304ull, PH_B},
    {108, 108, 0xa076321774804548ull, PH_X},
    {108, 108, 0x15f8bd7e7135d933ull, PH_Y},
    {108, 108, 0x861777b99bd3546full, PH_L},
    {108, 108, 0x8478aec02e1aff69ull, PH_ZL},
    {108, 108, 0xb1897a6aa58175eaull, PH_LST_UP},
    {108, 108, 0x728aea324e53dcddull, PH_LST_FULL},
    {72, 72, 0xf5fa276c0db85b9eull, PH_A},
    {72, 72, 0x8d62876ac1f05354ull, PH_B},
    {72, 72, 0xbf5205b59b620a17ull, PH_X},
    {72, 72, 0xa44742dccbcffe40ull, PH_Y},
    {72, 72, 0x344f449c62ab2013ull, PH_L},
    {72, 72, 0x59a663392f0826d6ull, PH_ZL},
    {72, 72, 0x57f9c82d4dd02281ull, PH_LST_UP},
    {72, 72, 0x71508d9ebaa7f2beull, PH_LST_FULL},
};

static uint64_t fnv64(const uint8_t *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

int prompts_hud_match(uint32_t w, uint32_t h, const uint8_t *lin) {
    if (!lin || !((w == 108 && h == 108) || (w == 72 && h == 72))) return 0;
    uint64_t hash = fnv64(lin, (uint64_t)w * h);
    for (size_t i = 0; i < sizeof k_hud_icons / sizeof *k_hud_icons; i++)
        if (k_hud_icons[i].w == w && k_hud_icons[i].h == h && k_hud_icons[i].hash == hash)
            return k_hud_icons[i].id;
    return 0;
}

// ---- SDF helpers in normalized 0..108 coordinates
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float minf(float a, float b) { return a < b ? a : b; }
static float maxf(float a, float b) { return a > b ? a : b; }
static float smooth(float d) { return clampf(0.5f - d, 0.0f, 1.0f); }

static float sd_circle(float x, float y, float cx, float cy, float r) {
    return hypotf(x - cx, y - cy) - r;
}

static float sd_rbox(float x, float y, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(x - cx) - hw + r;
    float qy = fabsf(y - cy) - hh + r;
    return hypotf(maxf(qx, 0.0f), maxf(qy, 0.0f)) + minf(maxf(qx, qy), 0.0f) - r;
}

static float sd_tri(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
    float e0x = bx - ax, e0y = by - ay, e1x = cx - bx, e1y = cy - by, e2x = ax - cx, e2y = ay - cy;
    float v0x = px - ax, v0y = py - ay, v1x = px - bx, v1y = py - by, v2x = px - cx, v2y = py - cy;
    float t0 = clampf((v0x * e0x + v0y * e0y) / maxf(e0x * e0x + e0y * e0y, 1e-6f), 0.0f, 1.0f);
    float t1 = clampf((v1x * e1x + v1y * e1y) / maxf(e1x * e1x + e1y * e1y, 1e-6f), 0.0f, 1.0f);
    float t2 = clampf((v2x * e2x + v2y * e2y) / maxf(e2x * e2x + e2y * e2y, 1e-6f), 0.0f, 1.0f);
    float pq0x = v0x - e0x * t0, pq0y = v0y - e0y * t0;
    float pq1x = v1x - e1x * t1, pq1y = v1y - e1y * t1;
    float pq2x = v2x - e2x * t2, pq2y = v2y - e2y * t2;
    float s = (e0x * e2y - e0y * e2x) >= 0.0f ? 1.0f : -1.0f;
    float d0 = pq0x * pq0x + pq0y * pq0y;
    float d1 = pq1x * pq1x + pq1y * pq1y;
    float d2 = pq2x * pq2x + pq2y * pq2y;
    float s0 = s * (v0x * e0y - v0y * e0x);
    float s1 = s * (v1x * e1y - v1y * e1x);
    float s2 = s * (v2x * e2y - v2y * e2x);
    return -sqrtf(minf(d0, minf(d1, d2))) * (minf(s0, minf(s1, s2)) >= 0.0f ? 1.0f : -1.0f);
}

static float sd_seg(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float h = clampf(((px - ax) * dx + (py - ay) * dy) / maxf(dx * dx + dy * dy, 1e-6f), 0.0f, 1.0f);
    return hypotf(px - ax - dx * h, py - ay - dy * h);
}

static void cut_text(float *buf, uint32_t w, uint32_t h, const char *text, float cx, float cy, float cap_px, float max_w) {
    plat_once(&g_font_once, font_init, NULL);
    if (!g_font_ok || !text || !*text) return;
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&g_font, &asc, &desc, &gap);
    float scale = stbtt_ScaleForPixelHeight(&g_font, cap_px / 0.72f);
    float total_w = 0.0f;
    int x0, y0, x1, y1, adv, lsb;
    for (const char *p = text; *p; p++) {
        stbtt_GetCodepointHMetrics(&g_font, (unsigned char)*p, &adv, &lsb);
        total_w += adv * scale;
    }
    if (total_w > max_w && total_w > 0.0f) {
        float k = max_w / total_w;
        scale *= k;
        total_w = max_w;
    }
    float pen_x = cx - total_w * 0.5f;
    float base_y = cy + (asc * scale) * 0.36f;
    for (const char *p = text; *p; p++) {
        int cp = (unsigned char)*p;
        int gw, gh, gx, gy;
        unsigned char *bm = stbtt_GetCodepointBitmap(&g_font, 0, scale, cp, &gw, &gh, &gx, &gy);
        if (bm) {
            for (int ry = 0; ry < gh; ry++) {
                int dy = (int)floorf(base_y) + gy + ry;
                if (dy < 0 || (uint32_t)dy >= h) continue;
                for (int rx = 0; rx < gw; rx++) {
                    int dx = (int)floorf(pen_x) + gx + rx;
                    if (dx < 0 || (uint32_t)dx >= w) continue;
                    float cov = bm[ry * gw + rx] / 255.0f;
                    buf[dy * w + dx] *= (1.0f - cov);
                }
            }
            stbtt_FreeBitmap(bm, NULL);
        }
        stbtt_GetCodepointHMetrics(&g_font, cp, &adv, &lsb);
        pen_x += adv * scale;
        (void)x0; (void)y0; (void)x1; (void)y1;
    }
}

static void draw_disc_label(float *buf, uint32_t w, uint32_t h, const char *label) {
    float cx = w * 0.5f, cy = h * 0.5f, r = minf(w, h) * 0.44f;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            buf[y * w + x] = smooth(sd_circle(x + 0.5f, y + 0.5f, cx, cy, r));
    cut_text(buf, w, h, label, cx, cy, r * 0.95f, r * 1.45f);
}

static void draw_pill_label(float *buf, uint32_t w, uint32_t h, const char *label, int trigger) {
    float s = w / 108.0f;
    float cx = w * 0.5f, cy = h * 0.5f;
    float hw = trigger ? w * 0.38f : w * 0.44f;
    float hh = trigger ? h * 0.40f : h * 0.30f;
    float rad = (trigger ? 16.0f : 12.0f) * s;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            buf[y * w + x] = smooth(sd_rbox(x + 0.5f, y + 0.5f, cx, cy, hw, hh, rad));
    float cap = strlen(label) <= 2 ? h * 0.40f : h * 0.27f;
    cut_text(buf, w, h, label, cx, cy, cap, hw * 1.65f);
}

static void draw_ps_shape(float *buf, uint32_t w, uint32_t h, char shape) {
    float cx = w * 0.5f, cy = h * 0.5f, r = minf(w, h) * 0.44f;
    float s = r * 0.62f, t = r * 0.14f;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float base = smooth(sd_circle(px, py, cx, cy, r));
            float hole = 0.0f;
            if (shape == 'O') {
                hole = smooth(fabsf(sd_circle(px, py, cx, cy, s * 0.90f)) - t * 0.65f);
            } else if (shape == 'X') {
                float d1 = sd_seg(px, py, cx - s * 0.78f, cy - s * 0.78f, cx + s * 0.78f, cy + s * 0.78f) - t * 0.7f;
                float d2 = sd_seg(px, py, cx - s * 0.78f, cy + s * 0.78f, cx + s * 0.78f, cy - s * 0.78f) - t * 0.7f;
                hole = smooth(minf(d1, d2));
            } else if (shape == 'S') {
                float d = fabsf(sd_rbox(px, py, cx, cy, s * 0.78f, s * 0.78f, 2.0f)) - t * 0.62f;
                hole = smooth(d);
            } else if (shape == 'T') {
                float d = fabsf(sd_tri(px, py, cx, cy - s * 0.90f, cx + s * 0.92f, cy + s * 0.68f,
                                       cx - s * 0.92f, cy + s * 0.68f)) - t * 0.62f;
                hole = smooth(d);
            }
            buf[y * w + x] = base * (1.0f - hole);
        }
    }
}

static void draw_mouse_btn(float *buf, uint32_t w, uint32_t h, int btn) {
    float s = w / 108.0f;
    float cx = w * 0.5f, cy = h * 0.5f, hw = w * 0.28f, hh = h * 0.42f;
    float mid_y = cy - hh * 0.08f;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float body = smooth(sd_rbox(px, py, cx, cy, hw, hh, hw * 0.85f));
            float inner = smooth(sd_rbox(px, py, cx, cy, hw - 5.0f * s, hh - 5.0f * s, (hw - 5.0f * s) * 0.82f));
            float cut = 0.0f;
            if (py < mid_y - 2.0f * s) {
                float left_side = (px < cx - 2.0f * s) ? 1.0f : 0.0f;
                float right_side = (px > cx + 2.0f * s) ? 1.0f : 0.0f;
                if (btn == KEY_MOUSE_L) cut = right_side * inner;
                else if (btn == KEY_MOUSE_R) cut = left_side * inner;
                else cut = (left_side + right_side) * inner;
                if (fabsf(px - cx) < 2.2f * s) cut = 1.0f;
            } else if (fabsf(py - mid_y) < 2.2f * s) {
                cut = inner;
            }
            float wheel = (btn == KEY_MOUSE_M) ? smooth(sd_rbox(px, py, cx, cy - hh * 0.35f, 4.5f * s, 9.0f * s, 3.0f * s)) : 0.0f;
            buf[y * w + x] = clampf(body * (1.0f - cut) + wheel, 0.0f, 1.0f);
        }
    }
}

static const char *key_label(int key, char tmp[16]) {
    if (key >= KEY_A && key <= KEY_Z) { tmp[0] = (char)('A' + key - KEY_A); tmp[1] = 0; return tmp; }
    if (key >= KEY_0 && key <= KEY_9) { tmp[0] = (char)('0' + key - KEY_0); tmp[1] = 0; return tmp; }
    switch (key) {
    case KEY_SPACE: return "SPC";
    case KEY_TAB: return "TAB";
    case KEY_LSHIFT: case KEY_RSHIFT: return "SHF";
    case KEY_LCTRL: case KEY_RCTRL: return "CTL";
    case KEY_LALT: return "ALT";
    case KEY_ENTER: return "ENT";
    case KEY_BACKSPACE: return "BS";
    case KEY_UP: return "^";
    case KEY_DOWN: return "v";
    case KEY_LEFT: return "<";
    case KEY_RIGHT: return ">";
    case KEY_MOUSE_X1: return "M4";
    case KEY_MOUSE_X2: return "M5";
    default: {
        const char *n = input_key_name(key);
        if (!n) return "?";
        size_t i = 0;
        for (; n[i] && i < 4; i++) tmp[i] = (char)toupper((unsigned char)n[i]);
        tmp[i] = 0;
        return tmp;
    }
    }
}

static void draw_keycap(float *buf, uint32_t w, uint32_t h, int key) {
    if (key == KEY_MOUSE_L || key == KEY_MOUSE_R || key == KEY_MOUSE_M) {
        draw_mouse_btn(buf, w, h, key);
        return;
    }
    char tmp[16];
    const char *lbl = key_label(key, tmp);
    float s = w / 108.0f;
    float cx = w * 0.5f, cy = h * 0.5f, hw = w * 0.40f, hh = h * 0.40f;
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            buf[y * w + x] = smooth(sd_rbox(x + 0.5f, y + 0.5f, cx, cy, hw, hh, 14.0f * s));
    float cap = strlen(lbl) == 1 ? h * 0.50f : strlen(lbl) == 2 ? h * 0.36f : h * 0.28f;
    cut_text(buf, w, h, lbl, cx, cy, cap, hw * 1.6f);
}

static void draw_keycap_into(float *buf, uint32_t w, uint32_t h, float cx, float cy, float side, int key, int lit) {
    char tmp[16];
    const char *lbl = key_label(key, tmp);
    float s = w / 108.0f;
    float hw = side * 0.5f, hh = side * 0.5f;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float d = sd_rbox(px, py, cx, cy, hw, hh, side * 0.18f);
            float cov = lit ? smooth(d) : smooth(fabsf(d) - 2.2f * s);
            if (cov > buf[y * w + x]) buf[y * w + x] = cov;
        }
    }
    if (lit) cut_text(buf, w, h, lbl, cx, cy, side * (strlen(lbl) == 1 ? 0.56f : 0.36f), side * 0.78f);
}

static void draw_lstick_pc(float *buf, uint32_t w, uint32_t h, const InputMap *m, int up_only) {
    int acts[4] = {B_SL_UP, B_SL_LEFT, B_SL_DOWN, B_SL_RIGHT};
    int keys[4] = {KEY_W, KEY_A, KEY_S, KEY_D};
    for (int a = 0; a < 4; a++) {
        for (int i = 0; i < m->nkeys; i++) {
            if (m->keys[i].action == acts[a] && m->keys[i].key > KEY_NONE && m->keys[i].key < KEY_COUNT) {
                keys[a] = m->keys[i].key;
                break;
            }
        }
    }
    if (up_only) {
        draw_keycap(buf, w, h, keys[0]);
        return;
    }
    memset(buf, 0, (size_t)w * h * sizeof(float));
    float s = w / 108.0f;
    float side = w * 0.28f, gap = 4.0f * s, step = side + gap;
    float cx = w * 0.5f, cy = h * 0.54f;
    draw_keycap_into(buf, w, h, cx, cy - step * 0.5f, side, keys[0], 1);
    draw_keycap_into(buf, w, h, cx - step, cy + step * 0.5f, side, keys[1], 1);
    draw_keycap_into(buf, w, h, cx, cy + step * 0.5f, side, keys[2], 1);
    draw_keycap_into(buf, w, h, cx + step, cy + step * 0.5f, side, keys[3], 1);
}

static int first_key(const InputMap *m, int action, int fallback) {
    for (int i = 0; i < m->nkeys; i++)
        if (m->keys[i].action == action && m->keys[i].key > KEY_NONE && m->keys[i].key < KEY_COUNT)
            return m->keys[i].key;
    return fallback;
}

static int first_pad(const InputMap *m, int action, int layout, int fallback) {
    for (int i = 0; i < m->npads[layout]; i++)
        if (m->pads[layout][i].action == action) return m->pads[layout][i].pad;
    return fallback;
}

static int action_for_hud(int id) {
    switch (id) {
    case PH_A: return B_A;
    case PH_B: return B_B;
    case PH_X: return B_X;
    case PH_Y: return B_Y;
    case PH_L: return B_L;
    case PH_ZL: return B_ZL;
    default: return -1;
    }
}

static void draw_pad_stick(float *buf, uint32_t w, uint32_t h, int up_only) {
    float s = w / 108.0f;
    float cx = w * 0.5f, cy = h * 0.5f, r = minf(w, h) * 0.36f;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float base = smooth(sd_circle(px, py, cx, cy, r));
            if (up_only) {
                float arrow = smooth(sd_tri(px, py, cx, h * 0.08f, cx + 12.0f * s, h * 0.22f, cx - 12.0f * s, h * 0.22f));
                buf[y * w + x] = maxf(base, arrow);
            } else {
                buf[y * w + x] = base;
            }
        }
    }
    cut_text(buf, w, h, "L", cx, cy, r * 0.95f, r * 1.4f);
}

// ---- hud_glyphs.bin (tools/button_icons.py live_hud_glyphs): read once by prompts_hud_load, then read-only.
enum { HG_NONE = 0xffff, HG_OWN = 0x10000, HG_MAX_CODES = 64, HG_MAX_SIDE = 108 };
static struct {
    uint8_t *data;             // the whole file (plat_file_read), NULL when there is none
    uint32_t side, variants, ncodes, nkeys, nimages;
    const uint8_t *codes;      // u16 [ncodes]
    const uint8_t *entries;    // u32 [variants][ncodes]
    const uint8_t *keys;       // u32 [nkeys]
    const uint8_t *images;     // side * side bytes each
} hg;

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

int prompts_hud_load(const char *dir, uint32_t side) {
    char path[2200];
    if (snprintf(path, sizeof path, "%s/hud_glyphs.bin", dir) >= (int)sizeof path) return 0;
    uint64_t n = 0;
    uint8_t *d = plat_file_read(path, &n);
    if (!d) {
        rt_log("prompts: hud: no %s (a live folder from an older setup); the button guide is drawn in Roboto", path);
        return 0;
    }
    const char *why = NULL;
    uint32_t s = 0, nv = 0, nc = 0, nk = 0, ni = 0;
    uint64_t need = 0;
    if (n < 28 + 8 || memcmp(d, "TKHG", 4) || le32(d + 4) != 1) why = "not a version 1 file";
    else {
        s = le32(d + 8), nv = le32(d + 12), nc = le32(d + 16), nk = le32(d + 20), ni = le32(d + 24);
        need = 28 + 2ull * nc + 4ull * nv * nc + 4ull * nk + (uint64_t)s * s * ni + 8;
        if (s != side) why = "made for another game version";
        else if (s > HG_MAX_SIDE || !nv || nv > PL_VAR_COUNT || !nc || nc > HG_MAX_CODES || nk > 4096 || ni >= HG_NONE)
            why = "out of range";
        else if (need != n) why = "of the wrong size";
        else {
            uint64_t h = 0xcbf29ce484222325ull;
            for (uint64_t i = 0; i < n - 8; i++) h = (h ^ d[i]) * 0x100000001b3ull;
            uint64_t want = (uint64_t)le32(d + n - 8) | (uint64_t)le32(d + n - 4) << 32;
            if (h != want) why = "damaged (checksum)";
        }
    }
    if (why) {
        rt_log("prompts: hud: %s is %s; the button guide is drawn in Roboto", path, why);
        free(d);
        return 0;
    }
    hg.side = s, hg.variants = nv, hg.ncodes = nc, hg.nkeys = nk, hg.nimages = ni;
    hg.codes = d + 28;
    hg.entries = hg.codes + 2ull * nc;
    hg.keys = hg.entries + 4ull * nv * nc;
    hg.images = hg.keys + 4ull * nk;
    for (uint32_t i = 0; i < nv * nc; i++) {   // every index in range, so the lookups need no check
        uint32_t e = le32(hg.entries + 4ull * i) & 0xffff;
        if (e != HG_NONE && e >= ni) { rt_log("prompts: hud: %s has a bad index; Roboto drawing", path); free(d); return 0; }
    }
    for (uint32_t i = 0; i < nk; i++) {
        uint32_t e = le32(hg.keys + 4ull * i) & 0xffff;
        if (e != HG_NONE && e >= ni) { rt_log("prompts: hud: %s has a bad index; Roboto drawing", path); free(d); return 0; }
    }
    __atomic_store_n(&hg.data, d, __ATOMIC_RELEASE);   // the fields above first: the render thread reads them after
    rt_log("prompts: hud: %u images of %ux%u for %u variants and %u keys from %s", ni, s, s, nv, nk, path);
    return (int)nv;
}

static const uint8_t *hg_image(uint32_t entry) {
    entry &= 0xffff;
    return entry == HG_NONE ? NULL : hg.images + (size_t)entry * hg.side * hg.side;
}

static uint32_t hg_code_entry(int v, uint32_t cp) {
    if (v < 0 || (uint32_t)v >= hg.variants) return HG_NONE;
    for (uint32_t i = 0; i < hg.ncodes; i++)
        if (le16(hg.codes + 2ull * i) == cp) return le32(hg.entries + 4ull * ((uint32_t)v * hg.ncodes + i));
    return HG_NONE;
}

static const uint8_t *hg_key(int key) {
    return key > KEY_NONE && (uint32_t)key < hg.nkeys ? hg_image(le32(hg.keys + 4ull * (uint32_t)key)) : NULL;
}

// The keycap image src (side x side) shrunk into the cell of side `cell` at (x0, y0) of dst (w x h), each pixel the
// mean of the source pixels it covers, kept where it is darker than what dst holds (the cells do not overlap).
static void hg_blit_cell(uint8_t *dst, uint32_t w, uint32_t h, const uint8_t *src, uint32_t side, int x0, int y0,
                         int cell) {
    if (cell <= 0) return;
    for (int y = 0; y < cell; y++) {
        int dy = y0 + y;
        if (dy < 0 || (uint32_t)dy >= h) continue;
        uint32_t sy0 = (uint32_t)y * side / (uint32_t)cell, sy1 = (uint32_t)(y + 1) * side / (uint32_t)cell;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int x = 0; x < cell; x++) {
            int dx = x0 + x;
            if (dx < 0 || (uint32_t)dx >= w) continue;
            uint32_t sx0 = (uint32_t)x * side / (uint32_t)cell, sx1 = (uint32_t)(x + 1) * side / (uint32_t)cell;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            uint32_t sum = 0, cnt = 0;
            for (uint32_t sy = sy0; sy < sy1 && sy < side; sy++)
                for (uint32_t sx = sx0; sx < sx1 && sx < side; sx++) sum += src[sy * side + sx], cnt++;
            uint8_t v = (uint8_t)(cnt ? sum / cnt : 0);
            if (v > dst[(size_t)dy * w + dx]) dst[(size_t)dy * w + dx] = v;
        }
    }
}

static uint32_t own_code(int id) {
    switch (id) {
    case PH_A: return 0xE040;
    case PH_B: return 0xE041;
    case PH_X: return 0xE042;
    case PH_Y: return 0xE043;
    case PH_L: return 0xE044;
    case PH_ZL: return 0xE046;
    default: return 0;
    }
}

// From hud_glyphs.bin: 1 with dst drawn, 0 to keep the game's image.
static int hg_draw(int glyph_id, uint32_t w, uint32_t h, uint8_t *dst, int style, int layout, const InputMap *m) {
    int stick = glyph_id == PH_LST_UP || glyph_id == PH_LST_FULL;
    int act = action_for_hud(glyph_id);
    if (style == PROMPTS_PC) {
        if (stick) {
            int acts[4] = {B_SL_UP, B_SL_LEFT, B_SL_DOWN, B_SL_RIGHT};
            int defs[4] = {KEY_W, KEY_A, KEY_S, KEY_D};
            const uint8_t *img[4];
            for (int a = 0; a < 4; a++)
                if (!(img[a] = hg_key(first_key(m, acts[a], defs[a])))) return 0;
            if (glyph_id == PH_LST_UP) {
                memcpy(dst, img[0], (size_t)w * h);
                return 1;
            }
            memset(dst, 0, (size_t)w * h);   // W above A S D, as draw_lstick_pc lays them out
            int cell = (int)(w * 0.32f), step = cell, cx = (int)w / 2, cy = (int)(h * 0.5f);
            hg_blit_cell(dst, w, h, img[0], hg.side, cx - cell / 2, cy - step, cell);
            hg_blit_cell(dst, w, h, img[1], hg.side, cx - cell / 2 - step, cy, cell);
            hg_blit_cell(dst, w, h, img[2], hg.side, cx - cell / 2, cy, cell);
            hg_blit_cell(dst, w, h, img[3], hg.side, cx - cell / 2 + step, cy, cell);
            return 1;
        }
        int def = act == B_A ? KEY_E : act == B_B ? KEY_LSHIFT : act == B_X ? KEY_SPACE
                : act == B_Y ? KEY_MOUSE_L : act == B_L ? KEY_Q : KEY_MOUSE_R;
        const uint8_t *img = hg_key(first_key(m, act, def));
        if (!img) return 0;
        memcpy(dst, img, (size_t)w * h);
        return 1;
    }
    if (stick || act < 0) return 0;   // a pad's stick images: the game's own
    int def_p = act == B_L ? PAD_L : act == B_ZL ? PAD_ZL
              : layout == PAD_LAYOUT_NINTENDO
                  ? (act == B_A ? PAD_EAST : act == B_B ? PAD_SOUTH : act == B_X ? PAD_NORTH : PAD_WEST)
                  : (act == B_A ? PAD_SOUTH : act == B_B ? PAD_EAST : act == B_X ? PAD_WEST : PAD_NORTH);
    uint32_t cp = prompts_live_cp_for_pad(first_pad(m, act, layout, def_p), layout);
    if (!cp) return 0;   // bound to no button the font has a glyph for (a paddle): the game's own
    int v = prompts_live_variant_usable(prompts_live_variant_for(style, layout, input_prompts_pad_family()));
    uint32_t e = hg_code_entry(v, cp);
    const uint8_t *img = hg_image(e);
    if (!img || ((e & HG_OWN) && cp == own_code(glyph_id))) return 0;
    memcpy(dst, img, (size_t)w * h);
    return 1;
}

int prompts_hud_draw(int glyph_id, uint32_t w, uint32_t h, uint8_t *dst) {
    int style = input_prompts_active_style();
    int layout = input_prompts_pad_layout();
    if (layout < 0 || layout >= PAD_LAYOUT_COUNT) layout = PAD_LAYOUT_XBOX;
    InputMap m;
    input_map_snapshot(&m);
    if (__atomic_load_n(&hg.data, __ATOMIC_ACQUIRE)) return hg.side == w && hg.side == h ? hg_draw(glyph_id, w, h, dst, style, layout, &m) : 0;
    float *buf = calloc((size_t)w * h, sizeof(float));
    if (!buf) { memset(dst, 0, (size_t)w * h); return 1; }
    if (glyph_id == PH_LST_UP || glyph_id == PH_LST_FULL) {
        if (style == PROMPTS_PC) draw_lstick_pc(buf, w, h, &m, glyph_id == PH_LST_UP);
        else draw_pad_stick(buf, w, h, glyph_id == PH_LST_UP);
    } else if (style == PROMPTS_PC) {
        int act = action_for_hud(glyph_id);
        int def = act == B_A ? KEY_E : act == B_B ? KEY_LSHIFT : act == B_X ? KEY_SPACE
                : act == B_Y ? KEY_MOUSE_L : act == B_L ? KEY_Q : KEY_MOUSE_R;
        draw_keycap(buf, w, h, first_key(&m, act, def));
    } else {
        int act = action_for_hud(glyph_id);
        int def_p = act == B_L ? PAD_L : act == B_ZL ? PAD_ZL
                  : layout == PAD_LAYOUT_NINTENDO
                      ? (act == B_A ? PAD_EAST : act == B_B ? PAD_SOUTH : act == B_X ? PAD_NORTH : PAD_WEST)
                      : (act == B_A ? PAD_SOUTH : act == B_B ? PAD_EAST : act == B_X ? PAD_WEST : PAD_NORTH);
        int p = first_pad(&m, act, layout, def_p);
        if (p == PAD_L)
            draw_pill_label(buf, w, h, style == PROMPTS_XBOX ? "LB" : style == PROMPTS_PLAYSTATION ? "L1" : "L", 0);
        else if (p == PAD_R)
            draw_pill_label(buf, w, h, style == PROMPTS_XBOX ? "RB" : style == PROMPTS_PLAYSTATION ? "R1" : "R", 0);
        else if (p == PAD_ZL)
            draw_pill_label(buf, w, h, style == PROMPTS_XBOX ? "LT" : style == PROMPTS_PLAYSTATION ? "L2" : "ZL", 1);
        else if (p == PAD_ZR)
            draw_pill_label(buf, w, h, style == PROMPTS_XBOX ? "RT" : style == PROMPTS_PLAYSTATION ? "R2" : "ZR", 1);
        else if (p == PAD_SOUTH || p == PAD_EAST || p == PAD_WEST || p == PAD_NORTH) {
            if (style == PROMPTS_PLAYSTATION) {
                char sh = p == PAD_SOUTH ? 'X' : p == PAD_EAST ? 'O' : p == PAD_WEST ? 'S' : 'T';
                draw_ps_shape(buf, w, h, sh);
            } else if (style == PROMPTS_XBOX) {
                const char *lbl = p == PAD_SOUTH ? "A" : p == PAD_EAST ? "B" : p == PAD_WEST ? "X" : "Y";
                draw_disc_label(buf, w, h, lbl);
            } else {
                const char *lbl = p == PAD_EAST ? "A" : p == PAD_SOUTH ? "B" : p == PAD_NORTH ? "X" : "Y";
                draw_disc_label(buf, w, h, lbl);
            }
        } else {
            const char *lbl = p == PAD_LSTICK     ? (style == PROMPTS_PLAYSTATION ? "L3" : "LS")
                            : p == PAD_RSTICK     ? (style == PROMPTS_PLAYSTATION ? "R3" : "RS")
                            : p == PAD_START      ? "+"
                            : p == PAD_BACK       ? "-"
                            : p == PAD_DPAD_LEFT  ? "DL"
                            : p == PAD_DPAD_RIGHT ? "DR"
                            : p == PAD_DPAD_UP    ? "DU"
                            : p == PAD_DPAD_DOWN  ? "DD"
                            : p == PAD_LPADDLE1   ? "P1"
                            : p == PAD_RPADDLE1   ? "P2"
                            : p == PAD_LPADDLE2   ? "P3"
                            : p == PAD_RPADDLE2   ? "P4"
                            : p == PAD_TOUCHPAD   ? "TP"
                            : p == PAD_TOUCHPAD_LEFT  ? "TL"
                            : p == PAD_TOUCHPAD_RIGHT ? "TR"
                                                  : "?";
            draw_pill_label(buf, w, h, lbl, 0);
        }
    }
    for (size_t i = 0; i < (size_t)w * h; i++)
        dst[i] = (uint8_t)clampf(buf[i] * 255.0f + 0.5f, 0.0f, 255.0f);
    free(buf);
    return 1;
}
