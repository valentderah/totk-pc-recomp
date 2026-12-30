// The Map-slot badge and expanded sage wheel share a four-column RGBA atlas, one column per D-pad direction.
// Both views draw initials until the local or RomFS icons are ready.
#include <initializer_list>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "imgui_internal.h"

#include "ach_icon.h"
#include "sage_wheel.h"

extern "C" {
#include "host.h"              // rt_config, rt_log
#include "platform/platform.h" // plat_exe_path, plat_file_read, plat_now_ns
#include "sage_covenant.h"
#include "ui_text.h"           // menu_text_lang
void gfx_fit_rect(int cw, int ch, int dw, int dh, int out[4]);
}

// ---- palette and copy
struct Rgb { float r, g, b; };
static const Rgb kInk{9, 15, 19};
static const Rgb kCream{243, 235, 214};
static const Rgb kGold{214, 187, 124};
static const Rgb kGoldBright{255, 233, 172};
static const Rgb kSlate{116, 124, 130};
static const Rgb kSlateText{146, 153, 158};   // #92999e, locked captions
static const Rgb kDarkRim{30, 36, 40};
static const Rgb kLockedIn{17, 23, 27};
static const Rgb kLockedOut{27, 33, 38};
static const Rgb kCooldownIn{8, 24, 49};
static const Rgb kCooldownOut{14, 58, 106};
static const Rgb kCooldownEdge{84, 184, 238};
static const Rgb kCooldownText{179, 229, 255};
static const Rgb kTextBright{236, 242, 236};
static const Rgb kKeyInk{60, 42, 34};         // the B badge letter on cream

struct SageDef {
    UiTextId name, title;
    Rgb colour;                        // measured from the v1.4.3 Vow icons
};
// Slot order is the D-pad order and the atlas column order: up Tulin/wind, right Riju/lightning, down Yunobo/fire,
// left Sidon/water.
static const SageDef kSages[SAGE_COUNT] = {
    {UI_SAGE_TULIN, UI_ACH_S_SAGE_WIND, {71, 191, 119}},
    {UI_SAGE_RIJU, UI_ACH_S_SAGE_LIGHTNING, {230, 173, 40}},
    {UI_SAGE_YUNOBO, UI_ACH_S_SAGE_FIRE, {235, 70, 70}},
    {UI_SAGE_SIDON, UI_ACH_S_SAGE_WATER, {56, 170, 251}},
};
static const ImVec2 kDirection[SAGE_COUNT] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
static constexpr float kDeg = IM_PI / 180.0f;

// The atlas has three rows. Only a ready avatar uses the luminous row.
enum { SAGE_LOCKED = 0, SAGE_UNLOCKED = 1, SAGE_READY = 2 };

// ---- small helpers
static float ease_out_cubic(float t) {
    t = ImSaturate(t);
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}
static Rgb mix(Rgb a, Rgb b, float t) {
    return Rgb{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}
// A palette colour at alpha * fade. Everything drawn goes through this so the opening fade covers the whole wheel.
static ImU32 col(Rgb c, float alpha, float fade) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r / 255, c.g / 255, c.b / 255, alpha * fade));
}

// Letter spacing is applied between Unicode characters, including translated labels.
static float tracked_width(ImFont *font, float size, const char *s, float track) {
    float width = font->CalcTextSizeA(size, FLT_MAX, 0, s).x;
    return *s ? width + track * (ImTextCountCharsFromUtf8(s, nullptr) - 1) : 0;
}

static void tracked_draw(ImDrawList *dl, ImFont *font, float size, float x, float y, const char *s, ImU32 c, float track) {
    if (!track) {
        dl->AddText(font, size, ImVec2(x, y), c, s);
        return;
    }
    const float scale = size / font->FontSize;
    while (*s) {
        unsigned int glyph;
        const char *next = s + ImTextCharFromUtf8(&glyph, s, nullptr);
        dl->AddText(font, size, ImVec2(x, y), c, s, next);
        x += font->GetCharAdvance((ImWchar)glyph) * scale + track;
        s = next;
    }
}

static void tracked_centered(ImDrawList *dl, ImFont *font, float size, float cx, float y, const char *s, ImU32 c,
                             float track, float max_width = FLT_MAX) {
    float w = tracked_width(font, size, s, track);
    // Fit longer translations inside the same badge or hub, keeping their vertical centre.
    if (w > max_width) {
        float ratio = max_width / w;
        y += size * (1 - ratio) * 0.5f;
        size *= ratio;
        track *= ratio;
        w = max_width;
    }
    tracked_draw(dl, font, size, cx - w * 0.5f, y, s, c, track);
}

// A filled triangle pointing along a D-pad direction (0 up, 1 right, 2 down, 3 left), centred at (x, y).
static void add_arrow(ImDrawList *dl, float x, float y, int dir, float s, ImU32 c) {
    const ImVec2 axis = kDirection[dir];
    const ImVec2 base(x - axis.x * s * 0.68f, y - axis.y * s * 0.68f);
    const ImVec2 side(-axis.y * s * 0.86f, axis.x * s * 0.86f);
    dl->AddTriangleFilled(ImVec2(x + axis.x * s, y + axis.y * s),
                          ImVec2(base.x + side.x, base.y + side.y), ImVec2(base.x - side.x, base.y - side.y), c);
}

static void add_dpad(ImDrawList *dl, float cx, float cy, float size, ImU32 fill, ImU32 ink) {
    for (int i = 0; i < SAGE_COUNT; i++)
        add_arrow(dl, cx + kDirection[i].x * size, cy + kDirection[i].y * size, i, size * 0.62f, fill);
    float r = size * 0.42f;
    dl->AddRectFilled(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), fill, r * 0.35f);
    dl->AddRect(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), ink, r * 0.35f, 0, fmaxf(1.0f, size * 0.09f));
}

// A cream circular B badge with the letter in ink, as in the TotK button prompts.
static void add_b_badge(ImDrawList *dl, ImFont *font, float cx, float cy, float r, ImU32 fill, ImU32 ink) {
    dl->AddCircleFilled(ImVec2(cx, cy), r, fill, 32);
    float fs = r * 1.15f;
    ImVec2 sz = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, "B");
    dl->AddText(font, fs, ImVec2(cx - sz.x * 0.5f, cy - sz.y * 0.5f), ink, "B");
}

// ---- the icon atlas: CPU pixels and one Vulkan texture
enum {
    SAGE_ATLAS_CELL = 192, SAGE_ATLAS_ROWS = SAGE_READY + 1,
    SAGE_ATLAS_W = SAGE_ATLAS_CELL * SAGE_COUNT, SAGE_ATLAS_H = SAGE_ATLAS_CELL * SAGE_ATLAS_ROWS
};
static const uint32_t kAtlasBytes = (uint32_t)SAGE_ATLAS_W * SAGE_ATLAS_H * 4;

static uint64_t g_atlas_retry_ns;
static PlatThread *g_atlas_worker;
static uint8_t *g_atlas_result;   // the render thread takes ownership only after joining the worker

// Use the inventory's Vow and Solemn Vow icons, in D-pad order. The locked row shares the Vow silhouette.
static uint8_t *atlas_from_romfs(void) {
    static const char *const tribes[] = {"Rito", "Gerudo", "Goron", "Zora"};
    uint8_t *atlas = (uint8_t *)calloc(1, kAtlasBytes);
    if (!atlas) return nullptr;
    for (int col = 0; col < SAGE_COUNT; col++) {
        for (int row = SAGE_UNLOCKED; row <= SAGE_READY; row++) {
            char path[80];
            snprintf(path, sizeof path, "UI/Tex/Icon/Obj_SageSoul%s_%s.bntx.zs", row == SAGE_READY ? "Plus" : "", tribes[col]);
            uint32_t w, h;
            uint8_t *icon = romfs_icon_rgba(path, &w, &h);
            if (!icon) {
                free(atlas);
                return nullptr;
            }
            // Keep the native 144 px emblems at full resolution and fit larger texture packs into the same cells.
            const unsigned size = 144, pad = (SAGE_ATLAS_CELL - size) / 2;
            for (unsigned y = 0; y < size; y++) {
                size_t offset = (y + pad) * SAGE_ATLAS_W + col * SAGE_ATLAS_CELL + pad;
                uint8_t *locked = atlas + 4 * offset;
                uint8_t *dest = locked + 4 * row * SAGE_ATLAS_CELL * SAGE_ATLAS_W;
                const uint8_t *src = icon + 4 * (y * h / size) * w;
                for (unsigned x = 0; x < size; x++) {
                    const uint8_t *pixel = src + 4 * (x * w / size);
                    memcpy(dest + 4 * x, pixel, 4);
                    if (row == SAGE_UNLOCKED) {
                        int grey = (77 * pixel[0] + 150 * pixel[1] + 29 * pixel[2]) / 256;
                        memset(locked + 4 * x, grey, 3);
                        locked[4 * x + 3] = pixel[3] * 5 / 8;
                    }
                }
            }
            free(icon);
        }
    }
    return atlas;
}

// A custom atlas takes precedence over the emblems in the player's RomFS.
static uint8_t *atlas_load_cpu(void) {
    char paths[3][PLAT_PATH_MAX + 80];
    int n = 0;
    char exe[PLAT_PATH_MAX];
    if (plat_exe_path(exe, sizeof exe)) {
        char *sep = plat_last_sep(exe);
        if (sep) {
            *sep = 0;
            snprintf(paths[n++], sizeof paths[0], "%s/sage_wheel/sage_icons_atlas.rgba", exe);
            snprintf(paths[n++], sizeof paths[0], "%s/mods/Sage Covenant Wheel/sage_wheel/sage_icons_atlas.rgba", exe);
        }
    }
    const RtConfig *cfg = rt_config();
    if (cfg && cfg->profile && cfg->profile[0])
        snprintf(paths[n++], sizeof paths[0], "%s/sage_wheel/sage_icons_atlas.rgba", cfg->profile);
    for (int i = 0; i < n; i++) {
        uint64_t size = 0;
        uint8_t *data = plat_file_read(paths[i], &size);
        if (!data) continue;
        if (size != kAtlasBytes) {
            rt_log("sage: icon atlas %s is %llu bytes, expected %u; skipping", paths[i], (unsigned long long)size, kAtlasBytes);
            free(data);
            continue;
        }
        rt_log("sage: icon atlas loaded from %s (%dx%d RGBA8, straight alpha)", paths[i], SAGE_ATLAS_W, SAGE_ATLAS_H);
        return data;
    }
    uint8_t *atlas = atlas_from_romfs();
    rt_log("sage: %s", atlas ? "loaded Vow icons from RomFS" : "icons unavailable; drawing vector emblems");
    return atlas;
}

static void atlas_load_worker(void *) {
    g_atlas_result = atlas_load_cpu();
}

extern "C" void sage_wheel_vk_reset(void) {
    if (g_atlas_worker) {
        plat_thread_join(g_atlas_worker);
        g_atlas_worker = nullptr;
        free(g_atlas_result);
        g_atlas_result = nullptr;
    }
    g_atlas_retry_ns = 0;   // the next back end gets another try at once
}

// ---- drawing
// Scaled geometry and shared state of one frame. R/r/hub and all sizes below are already multiplied by the current
// scale (including the opening animation).
struct Ui {
    ImDrawList *dl;
    ImFont *font;
    float scale, cx, cy;
    float R, r, hub;
    bool cjk;
    ImTextureID atlas_tex;
    int flash;                      // the sage whose direction was just pressed, -1 none
    SageSlotState slot[SAGE_COUNT];
};
static bool cooling(const SageSlotState &s) { return s.unlocked && s.summoned && s.cooldown > 0.0f; }

static int atlas_row(const SageSlotState &s) {
    if (!s.unlocked) return SAGE_LOCKED;
    return s.ready ? SAGE_READY : SAGE_UNLOCKED;
}

static const char *status_label(const SageSlotState &s) {
    if (!s.unlocked) return menu_text(UI_SAGE_LOCKED);
    if (!s.summoned) return menu_text(UI_SAGE_DISMISSED);
    if (cooling(s)) return menu_text(UI_SAGE_COOLDOWN);
    return menu_text(s.ready ? UI_SAGE_READY : UI_SAGE_UNAVAILABLE);
}

// The ornament behind the wedges: a faint ring, 72 tick marks that leave the cardinals and diagonals clear, and a
// gold diamond at each diagonal.
static void draw_ornament(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    dl->AddCircle(ImVec2(u.cx, u.cy), u.R + 6.0f * sc, col(kGold, 0.18f, fade), 128, fmaxf(1.0f, 1.2f * sc));
    dl->AddCircle(ImVec2(u.cx, u.cy), u.r - 4.0f * sc, col(kGold, 0.12f, fade), 96, fmaxf(1.0f, 1.0f * sc));
    for (int k = 0; k < 72; k++) {
        float deg = (float)k * 5.0f;
        if (k % 9 < 3 || k % 9 > 6) continue;   // skip the ticks within 14 degrees of each spoke
        float a = deg * kDeg;
        float c = cosf(a), s = sinf(a);
        dl->AddLine(ImVec2(u.cx + c * (u.R + 6.0f * sc), u.cy + s * (u.R + 6.0f * sc)),
                    ImVec2(u.cx + c * (u.R + 11.0f * sc), u.cy + s * (u.R + 11.0f * sc)), col(kGold, 0.18f, fade),
                    fmaxf(1.0f, 1.1f * sc));
    }
    for (int k = 0; k < 4; k++) {
        float a = (45.0f + 90.0f * (float)k) * kDeg;
        float x = u.cx + cosf(a) * (u.R + 6.0f * sc), y = u.cy + sinf(a) * (u.R + 6.0f * sc);
        float r = 4.8f * sc;
        dl->AddQuadFilled(ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImVec2(x - r, y), col(kGold, 0.59f, fade));
    }
}

// A filled annular sector with a radial colour gradient (colour at r -> colour at R), built as a triangle strip so
// every vertex carries its own colour. Vector prims use the font atlas's white pixel, like AddConvexPolyFilled.
static void add_wedge_fill(ImDrawList *dl, float cx, float cy, float r0, float r1, float a0, float a1, ImU32 c0, ImU32 c1,
                           int segs) {
    if (!((c0 | c1) & IM_COL32_A_MASK)) return;
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();   // the white pixel of the bound font atlas
    dl->PrimReserve(segs * 6, (segs + 1) * 2);
    const unsigned int base = dl->_VtxCurrentIdx;
    for (int i = 0; i <= segs; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)segs;
        float c = cosf(a), s = sinf(a);
        dl->PrimWriteVtx(ImVec2(cx + c * r0, cy + s * r0), uv, c0);
        dl->PrimWriteVtx(ImVec2(cx + c * r1, cy + s * r1), uv, c1);
    }
    for (int i = 0; i < segs; i++) {
        ImDrawIdx v = (ImDrawIdx)(base + (unsigned int)i * 2u);
        dl->PrimWriteIdx(v);
        dl->PrimWriteIdx((ImDrawIdx)(v + 1));
        dl->PrimWriteIdx((ImDrawIdx)(v + 2));
        dl->PrimWriteIdx((ImDrawIdx)(v + 2));
        dl->PrimWriteIdx((ImDrawIdx)(v + 1));
        dl->PrimWriteIdx((ImDrawIdx)(v + 3));
    }
}

// Cover the native wheel immediately. Use a solid centre and two gradient rings with no overlap.
static void draw_backdrop(const Ui &u) {
    u.dl->AddRectFilled(ImVec2(0, 0), ImVec2(2 * u.cx, 2 * u.cy), IM_COL32(3, 7, 10, 206));
    const ImU32 centre = col(kInk, 0.88f, 1), mid = col(kInk, 0.64f, 1);
    add_wedge_fill(u.dl, u.cx, u.cy, 0, u.R, 0, 2 * IM_PI, centre, centre, 64);
    add_wedge_fill(u.dl, u.cx, u.cy, u.R, 1.65f * u.R, 0, 2 * IM_PI, centre, mid, 64);
    add_wedge_fill(u.dl, u.cx, u.cy, 1.65f * u.R, 2.1f * u.R, 0, 2 * IM_PI, mid, col(kInk, 0, 1), 64);
}

static void add_arc_stroke(ImDrawList *dl, float cx, float cy, float radius, float a0, float a1, ImU32 c, float thickness) {
    if ((c & IM_COL32_A_MASK) == 0) return;
    dl->PathArcTo(ImVec2(cx, cy), radius, a0, a1, 40);
    dl->PathStroke(c, 0, thickness);
}

// Reuse the wedge halo and show a localized initial until the emblem is available.
static void add_fallback_emblem(const Ui &u, int i, int state, float x, float y, float cell, float fade) {
    const bool locked = state == SAGE_LOCKED;
    const Rgb colour = kSages[i].colour;
    const Rgb fill = locked ? kLockedOut : mix(kInk, colour, state == SAGE_READY ? 0.42f : 0.22f);
    const Rgb rim = locked ? kSlateText : mix(colour, kCream, 0.34f);
    const float radius = cell * 0.30f;
    u.dl->AddCircleFilled(ImVec2(x, y), radius, col(fill, 0.96f, fade), 48);
    u.dl->AddCircle(ImVec2(x, y), radius, col(rim, 0.9f, fade), 48, fmaxf(1.2f, cell * 0.016f));
    const char *txt = menu_text(kSages[i].name);
    const char *end = txt + ImTextCountUtf8BytesFromChar(txt, nullptr);
    float fs = cell * 0.44f;
    ImVec2 sz = u.font->CalcTextSizeA(fs, FLT_MAX, 0.0f, txt, end);
    ImU32 tc = state == SAGE_LOCKED ? col(kSlateText, 0.95f, fade) : col(kCream, 0.96f, fade);
    u.dl->AddText(u.font, fs, ImVec2(x - sz.x * 0.5f, y - sz.y * 0.5f), tc, txt, end);
}

// One wedge: glow, radial fill, rims and ornament arcs, halo rings and the atlas cell (or the vector medallion).
static void draw_wedge(const Ui &u, int i, float fade, float pulse, bool compact) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const SageSlotState &slot = u.slot[i];
    const int state = atlas_row(slot);
    const bool on_cooldown = cooling(slot);
    const Rgb colour = kSages[i].colour;
    const float mid = (i - 1) * (IM_PI / 2);
    const float half = 41.0f * kDeg;   // 82 degree span, 4 degree gap each side
    const float a0 = mid - half, a1 = mid + half;

    struct WedgeStyle {
        Rgb inner, outer, rim;
        float fill_alpha, rim_alpha;
    };
    WedgeStyle style;
    if (state == SAGE_LOCKED) {
        style = {kLockedIn, kLockedOut, mix(kSlate, kDarkRim, 0.25f), 0.91f, 0.59f};
    } else if (state == SAGE_UNLOCKED) {
        style = {mix(kInk, colour, 0.08f), mix(kInk, colour, 0.28f), mix(colour, kCream, 0.34f), 0.89f, 0.75f};
    } else {
        style = {mix(kInk, colour, 0.36f), mix(colour, kInk, 0.08f), kGoldBright, 0.96f, 0.80f + 0.20f * pulse};
    }
    const float outer_w = (state == SAGE_READY ? 3.2f : 2.0f) * sc;
    const bool casting = u.flash == i && state == SAGE_READY;

    if (state == SAGE_READY) {
        Rgb glow = casting ? kGoldBright : mix(kGoldBright, colour, 0.30f);
        float strength = casting ? 1.0f : 0.85f + 0.15f * pulse;
        // Fade the halo outwards from the rim in one pass.
        add_wedge_fill(dl, u.cx, u.cy, u.R, u.R + 18 * sc, a0, a1,
                       col(glow, 0.75f * strength, fade), col(glow, 0, fade), 32);
        add_arc_stroke(dl, u.cx, u.cy, u.r + 3.0f * sc, a0 + 2.0f * kDeg, a1 - 2.0f * kDeg,
                       col(mix(kGoldBright, colour, 0.30f), 0.59f * strength, fade), 4.0f * sc);
    }

    add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, a0, a1,
                   col(style.inner, style.fill_alpha, fade), col(style.outer, style.fill_alpha, fade), 32);
    if (on_cooldown) {
        // The dark sector shrinks clockwise, revealing the element colour. Its outer arc is also visible
        // on the small Map-slot badge, where there is no room for a numeric timer.
        const float edge = a1 - (a1 - a0) * ImSaturate(slot.remaining_fraction);
        style.rim = mix(kCooldownOut, kCooldownEdge, 0.42f);
        if (edge < a1) {
            add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, edge, a1, col(kCooldownIn, 1, fade), col(kCooldownOut, 1, fade), 32);
            const float width = (compact ? 13.0f : 7.0f) * sc;
            add_arc_stroke(dl, u.cx, u.cy, u.R - width, edge, a1, col(kCooldownEdge, 1, fade), width);
        }
    }
    if (casting) {
        // A little gold lift over the fill so the cast direction reads brighter without leaving its state.
        add_wedge_fill(dl, u.cx, u.cy, u.r, u.R, a0, a1, col(kGoldBright, 0.05f, fade), col(kGoldBright, 0.08f, fade), 32);
        style.rim_alpha = fmaxf(style.rim_alpha, 0.95f);
    }

    // Rims: outer arc, the two radial edges, the inner arc, and the fine ornament arc just inside the outer one.
    const ImU32 outline = col(style.rim, style.rim_alpha, fade);
    add_arc_stroke(dl, u.cx, u.cy, u.R, a0, a1, outline, outer_w);
    for (float angle : {a0, a1}) {
        const float x = cosf(angle), y = sinf(angle);
        dl->AddLine(ImVec2(u.cx + x * u.r, u.cy + y * u.r), ImVec2(u.cx + x * u.R, u.cy + y * u.R),
                    outline, outer_w);
    }
    add_arc_stroke(dl, u.cx, u.cy, u.r, a0, a1, col(style.rim, style.rim_alpha * 0.55f, fade), 1.6f * sc);
    if (!on_cooldown)
        add_arc_stroke(dl, u.cx, u.cy, u.R - 7.0f * sc, a0, a1, col(state == SAGE_LOCKED ? kSlate : kGold,
                                                                   state == SAGE_READY ? 0.51f : 0.24f, fade),
                       1.1f * sc);
    if (casting) add_arc_stroke(dl, u.cx, u.cy, u.R + 1.5f * sc, a0, a1, col(kGoldBright, 0.92f, fade), fmaxf(2.0f, 4.0f * sc));

    // Halo rings and the icon cell at the middle of the wedge radius.
    const float icon_radius = compact ? u.R * 0.58f : (u.R + u.r) * 0.5f - 7.0f * sc;
    const float ix = u.cx + kDirection[i].x * icon_radius;
    const float cy = u.cy + kDirection[i].y * icon_radius;
    const bool timer = on_cooldown && !compact;
    const float iy = cy - (timer ? 22.0f * sc : 0.0f);
    float cell = (state == SAGE_READY ? 198.0f : 170.0f) * sc;
    if (compact) cell = u.R * 0.92f;
    if (timer) cell = 144.0f * sc;
    if (!compact && state == SAGE_READY) {
        float hr = cell * (160.0f / 192.0f) * 0.62f;
        dl->AddCircle(ImVec2(ix, iy), hr, col(kGoldBright, 0.55f + 0.35f * pulse, fade), 64, fmaxf(1.0f, 1.8f * sc));
        dl->AddCircle(ImVec2(ix, iy), hr + 6.0f * sc, col(colour, 0.35f, fade), 64, fmaxf(1.0f, 1.2f * sc));
        cell *= 1.0f + 0.02f * pulse;   // the emblem breathes 1.00 -> 1.02
    }
    if (u.atlas_tex) {
        const float u0 = (float)i / (float)SAGE_COUNT;
        const float v0 = (float)state / (float)SAGE_ATLAS_ROWS;
        const ImVec2 uv_min(u0, v0);
        const ImVec2 uv_max(u0 + 1.0f / (float)SAGE_COUNT, v0 + 1.0f / (float)SAGE_ATLAS_ROWS);
        const float half_cell = cell * 0.5f;
        dl->AddImage(u.atlas_tex, ImVec2(ix - half_cell, iy - half_cell), ImVec2(ix + half_cell, iy + half_cell), uv_min,
                     uv_max, IM_COL32(255, 255, 255, (int)(255.0f * fade + 0.5f)));
    } else {
        add_fallback_emblem(u, i, state, ix, iy, cell, fade);
    }
    if (timer) {
        char seconds[24];
        snprintf(seconds, sizeof seconds, menu_text(UI_SAGE_SECONDS), ceilf(slot.cooldown));
        tracked_centered(dl, u.font, 36.0f * sc, ix, cy + 30.0f * sc, seconds, col(kCooldownText, 1, fade), 0, 126 * sc);
    }
}

// The hub: a calm default or the sage of the flashed direction, with its tag, name, title and four element dots.
static void draw_hub(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const float hx = u.cx, hy = u.cy;
    dl->AddCircle(ImVec2(hx, hy), u.hub + 7.0f * sc, col(kGold, 0.27f, fade), 96, fmaxf(1.0f, 1.2f * sc));
    dl->AddCircleFilled(ImVec2(hx, hy), u.hub, col(kInk, 0.96f, fade), 96);
    dl->AddCircle(ImVec2(hx, hy), u.hub, col(kGold, 0.88f, fade), 96, fmaxf(1.5f, 2.4f * sc));
    dl->AddCircle(ImVec2(hx, hy), u.hub - 6.0f * sc, col(kGold, 0.27f, fade), 96, fmaxf(1.0f, 1.0f * sc));

    const bool target = u.flash >= 0 && u.flash < SAGE_COUNT;
    const int state = target ? atlas_row(u.slot[u.flash]) : -1;
    const bool locked = state == SAGE_LOCKED;
    const Rgb colour = target ? (locked ? kSlate : kSages[u.flash].colour) : kGold;

    // Each size and spacing pair is in 1080p pixels. The longer localized titles shrink to the hub width.
    struct TextStyle { float size, spacing; };
    const TextStyle tag_style = u.cjk ? TextStyle{15, 2.4f} : TextStyle{12, 2.8f};
    TextStyle name_style = u.cjk ? TextStyle{32, 3} : TextStyle{20, 0.4f};
    TextStyle title_style = u.cjk ? TextStyle{17.4f, 2.64f} : TextStyle{13, 2.2f};
    const char *tag = menu_text(UI_SAGE_TITLE);
    UiTextId name = UI_SAGE_CHOOSE, title = UI_SAGE_HINT;
    if (target) {
        tag = state == SAGE_READY ? menu_text(UI_SAGE_SELECTED) : status_label(u.slot[u.flash]);
        name = kSages[u.flash].name;
        title = locked ? UI_SAGE_NO_VOW : kSages[u.flash].title;
        name_style = u.cjk ? TextStyle{39.6f, 3.6f} : TextStyle{34, 1.2f};
        if (locked) title_style = u.cjk ? TextStyle{13.5f, 0.8f} : TextStyle{13, 0.4f};
        else if (!u.cjk) title_style = {14, 1.6f};
    }
    auto line = [&](const char *text, TextStyle style, float y, float width, Rgb rgb, float alpha) {
        tracked_centered(dl, u.font, style.size * sc, hx, hy + y * sc, text,
                         col(locked ? kSlateText : rgb, alpha, fade), style.spacing * sc, width * sc);
    };
    line(tag, tag_style, -69.6f, 144, kGoldBright, 0.92f);
    dl->AddLine(ImVec2(hx - 31.2f * sc, hy - 40.8f * sc), ImVec2(hx + 31.2f * sc, hy - 40.8f * sc),
                col(colour, locked ? 0.5f : 0.75f, fade), fmaxf(1.0f, 1.68f * sc));
    line(menu_text(name), name_style, -32.4f, 186, kCream, 1.0f);
    line(menu_text(title), title_style, 26.4f, 166, mix(kGold, kCream, 0.45f), 0.92f);
    for (int i = 0; i < SAGE_COUNT; i++) {
        float x = hx + ((float)i - 1.5f) * 15.6f * sc;
        float r = 3.12f * sc;
        bool on = target && i == u.flash && !locked;
        dl->AddCircleFilled(ImVec2(x, hy + 62.4f * sc), r, col(kSages[i].colour, on ? 1.0f : 0.37f, fade), 16);
    }
}

// Each caption pairs the direction and name with the current skill status.
static void draw_captions(const Ui &u, float fade) {
    ImDrawList *dl = u.dl;
    const float sc = u.scale;
    const float sub_fs = (u.cjk ? 23.0f : 21.0f) * sc, sub_tr = (u.cjk ? 1.8f : 0.5f) * sc;
    const float arrow_s = 9.0f * sc, gap = 10.8f * sc;
    for (int i = 0; i < SAGE_COUNT; i++) {
        const SageSlotState &slot = u.slot[i];
        const bool locked = !slot.unlocked;
        const Rgb colour = kSages[i].colour;
        const char *name = menu_text(kSages[i].name);
        const char *status = status_label(slot);
        const float r_cap = u.R + ((i == 0 || i == 2) ? 55.0f : 91.0f) * sc;
        const float cxp = u.cx + kDirection[i].x * r_cap, cyp = u.cy + kDirection[i].y * r_cap;
        const float width = tracked_width(u.font, 34.8f * sc, name, 2.4f * sc);
        const float fit = fminf(1.0f, 138 * sc / width);
        const float name_fs = 34.8f * sc * fit, name_tr = 2.4f * sc * fit;
        const float name_w = width * fit;
        const float total = arrow_s * 2.0f + gap + name_w;
        const ImU32 name_col = col(locked ? kSlateText : kTextBright, 1.0f, fade);
        Rgb status_colour = kSlateText;
        if (cooling(slot)) status_colour = kCooldownText;
        if (slot.ready) status_colour = mix(colour, kCream, 0.48f);
        const ImU32 arrow_col = col(locked ? kSlate : colour, 0.94f, fade);
        const float x0 = cxp - total * 0.5f;
        add_arrow(dl, x0 + arrow_s, cyp - 17.0f * sc, i, arrow_s, arrow_col);
        tracked_draw(dl, u.font, name_fs, x0 + arrow_s * 2.0f + gap,
                     cyp - 17.4f * sc - name_fs * 0.5f, name, name_col, name_tr);
        tracked_centered(dl, u.font, sub_fs, cxp, cyp + 9.0f * sc, status, col(status_colour, 1, fade), sub_tr, 162 * sc);
    }
}

// The editorial header: the title, its subtitle and a gold rule with a centre diamond. Kept compact at
// the top so the up caption of the centred wheel clears it at every height.
static void draw_header(const Ui &u, float scale, float fade) {
    ImDrawList *dl = u.dl;
    tracked_centered(dl, u.font, (u.cjk ? 60 : 42) * scale, u.cx, (u.cjk ? 12 : 20) * scale,
                     menu_text(UI_SAGE_TITLE), col(kCream, 0.97f, fade), (u.cjk ? 14 : 8) * scale, 770 * scale);
    tracked_centered(dl, u.font, 13.5f * scale, u.cx, (u.cjk ? 68 : 72) * scale, menu_text(UI_SAGE_SUBTITLE),
                     col(mix(kGold, kCream, 0.35f), 0.92f, fade), (u.cjk ? 6.4f : 5.0f) * scale, 470 * scale);
    const float ry = 94.0f * scale, near_x = 52.0f * scale, far_x = 240.0f * scale;
    dl->AddLine(ImVec2(u.cx - far_x, ry), ImVec2(u.cx - near_x, ry), col(kGold, 0.37f, fade), fmaxf(1.0f, 1.0f * scale));
    dl->AddLine(ImVec2(u.cx + near_x, ry), ImVec2(u.cx + far_x, ry), col(kGold, 0.37f, fade), fmaxf(1.0f, 1.0f * scale));
    const float dr = 4.0f * scale;
    dl->AddQuadFilled(ImVec2(u.cx, ry - dr), ImVec2(u.cx + dr, ry), ImVec2(u.cx, ry + dr), ImVec2(u.cx - dr, ry),
                      col(kGold, 0.80f, fade));
}

// The bottom hints: the D-pad glyph + "方向键 发动" (or "D-pad: cast"), a separator dot, and the B badge + "返回".
static void draw_prompts(const Ui &u, float scale, float fade) {
    ImDrawList *dl = u.dl;
    ImFont *font = u.font;
    const float fs = 22.0f * scale, tr = 1.8f * scale;
    const char *a = menu_text(UI_SAGE_DPAD);
    const char *b = menu_text(UI_SAGE_CAST);
    const char *c = menu_text(UI_SAGE_BACK);
    const float w_dpad = 40.8f * scale, w_badge = 36.0f * scale;
    const float gap = 10.8f * scale, gap2 = 9.6f * scale, big = 57.6f * scale;
    const float wa = tracked_width(font, fs, a, tr), wb = tracked_width(font, fs, b, tr), wc = tracked_width(font, fs, c, tr);
    const float total = w_dpad + gap + wa + gap2 + wb + big + w_badge + gap2 + wc;
    const float y = 1018.0f * scale;
    float x = u.cx - total * 0.5f;
    add_dpad(dl, x + w_dpad * 0.5f, y + 15.6f * scale, 12.6f * scale, col(kGold, 0.96f, fade), col(kInk, 0.96f, fade));
    x += w_dpad + gap;
    tracked_draw(dl, font, fs, x, y, a, col(kCream, 0.98f, fade), tr);
    x += wa + gap2;
    tracked_draw(dl, font, fs, x, y, b, col(kGoldBright, 0.98f, fade), tr);
    x += wb + big * 0.5f;
    tracked_centered(dl, font, fs, x, y, "·", col(kGold, 0.55f, fade), 0.0f);
    x += big * 0.5f;
    add_b_badge(dl, font, x + w_badge * 0.5f, y + 16.8f * scale, 15.6f * scale, col(kCream, 0.99f, fade), col(kKeyInk, 1.0f, fade));
    x += w_badge + gap2;
    tracked_draw(dl, font, fs, x, y, c, col(kCream, 0.98f, fade), tr);
}

// The 1.4.3 wheel sits 90 pixels above centre at 1080p. Selection moves the Map icon another seven pixels
// towards the upper left. Match the game picture rectangle even in a letterboxed or high-DPI window.
static void draw_badge(Ui &u, const MenuTarget *t, bool selected) {
    int rect[4];
    gfx_fit_rect(t->image_w, t->image_h, t->width, t->height, rect);
    const float sy = rect[3] / 1080.0f;
    const float sx = t->image_w > 0 ? rect[2] * (float)t->image_h / (1080.0f * t->image_w) : sy;
    const float offset = selected ? 136.0f : 129.0f;
    u.cx -= offset * sx;
    u.cy -= (90.0f + offset) * sy;
    u.R = (selected ? 55.0f : 51.0f) * sy;
    u.r = u.R * 0.06f;
    u.scale = u.R / 200.0f;
    u.flash = -1;
    u.dl->AddCircleFilled(ImVec2(u.cx, u.cy), u.R + 2.0f * sy, col(kInk, 1, 1), 64);
    const float pulse = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 5.34f);
    for (int i = 0; i < SAGE_COUNT; ++i) draw_wedge(u, i, 1, pulse, true);
    if (!selected) return;

    const float cx = t->width * 0.5f, cy = t->height * 0.5f + 201.0f * sy;
    const float half = (u.cjk ? 98.0f : 135.0f) * sy;
    u.dl->AddRectFilled(ImVec2(cx - half, cy - 22 * sy), ImVec2(cx + half, cy + 22 * sy),
                        col(kInk, 1, 1), 22 * sy);
    tracked_centered(u.dl, u.font, 30 * sy, cx, cy - 15 * sy, menu_text(UI_SAGE_TITLE),
                     col(kCream, 1, 1), 2 * sy, 2 * half - 26 * sy);
}

extern "C" void sage_wheel_frame(const MenuTarget *t) {
    if (!t || !t->device || !t->width || !t->height) return;
    const bool expanded = sage_covenant_ui_active();
    const int badge = sage_covenant_badge_visible();
    if (!expanded && !badge) return;

    // File access and ASTC decoding run off the render thread. Missing icons fall back until a backend reset.
    const bool loaded = g_atlas_worker && plat_thread_join_ns(g_atlas_worker, 0);
    ImTextureID atlas = menu_icon_atlas(loaded ? g_atlas_result : nullptr, SAGE_ATLAS_W, SAGE_ATLAS_H);
    if (loaded) {
        g_atlas_worker = nullptr;
        if (g_atlas_result && !atlas) g_atlas_retry_ns = plat_now_ns() + 5000000000ull;
        free(g_atlas_result);
        g_atlas_result = nullptr;
    } else if (!atlas && !g_atlas_worker && plat_now_ns() >= g_atlas_retry_ns) {
        g_atlas_worker = plat_thread_new(atlas_load_worker, nullptr, "sage icons");
        g_atlas_retry_ns = g_atlas_worker ? UINT64_MAX : plat_now_ns() + 5000000000ull;
    }

    Ui u = {};
    u.dl = ImGui::GetForegroundDrawList();
    u.font = ImGui::GetFont();
    u.cx = t->width * 0.5f;
    u.cy = t->height * 0.5f;
    u.atlas_tex = atlas;
    const char *lang = menu_text_lang();
    u.cjk = !strcmp(lang, "zh-Hans") || !strcmp(lang, "ja") || !strcmp(lang, "ko");
    sage_covenant_slots(u.slot);
    if (!expanded) {
        draw_badge(u, t, badge == 2);
        return;
    }

    // The captions, hub, title and hints follow the opening by 40 ms.
    const float secs = sage_covenant_ui_seconds();
    const float open = ease_out_cubic(secs / 0.12f);
    const float cap = ease_out_cubic((secs - 0.04f) / 0.12f);
    const float pulse = 0.5f + 0.5f * sinf(secs * (2 * IM_PI * 0.85f));
    const float scale = fminf(t->height / 1080.0f, t->width / 1100.0f);
    u.scale = scale * (0.94f + 0.06f * open);
    u.R = 330.0f * u.scale;
    u.r = 138.0f * u.scale;
    u.hub = 110.0f * u.scale;
    u.flash = sage_covenant_ui_dir() - 1;   // SAGE_DIR_NONE maps to -1
    draw_backdrop(u);
    draw_ornament(u, open);
    for (int i = 0; i < SAGE_COUNT; i++) draw_wedge(u, i, open, pulse, false);
    draw_hub(u, cap);
    draw_captions(u, cap);
    draw_header(u, scale, cap);
    draw_prompts(u, scale, cap);
}
