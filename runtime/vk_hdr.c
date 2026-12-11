// HDR output (TOTK_HDR=1): an HDR10 or scRGB swapchain and a game picture with highlights above the
// SDR white. Settings: TOTK_HDR (read at start), TOTK_HDR_PEAK_NITS (the display's peak), TOTK_HDR_GAME_NITS (the
// picture's white, "paper white") and TOTK_HDR_UI_NITS (the HUD's and this menu's white), the three read when the
// settings change. With TOTK_HDR=0 nothing here runs and the present is what it was.
//
// The game tonemaps its scene, upscales it and draws the HUD into a float target, then copies into a window texture.
// In HDR, eligible window textures also have float backing (vk_texture.c).
// 1. vk_hdr_shader_variant prepares the tonemap and FSR fragment shaders for HDR. The tonemap preserves values above
//    HUD white and rolls off at the display peak. The FSR variant keeps those values through scaling. The shaders are
//    identified by their constants and resources. The renderer selects the variants when the swapchain uses HDR.
// 2. vk_hdr_draw / vk_hdr_present_source: when the window has 8-bit backing, a last draw sampling a same-size float
//    texture lets the present read the float source. An 8-bit menu or movie stays at HUD white.
// 3. vk_hdr_present_linear scales and blends the host menu in linear light before HDR10 or scRGB encoding. The
//    original present path remains available for comparison and for devices without the new pipeline.
// The tonemap's colour reconstruction is adapted from RenoDX's TotK mod by souperman9 and Musa on ShortFuse's RenoDX
// (github.com/clshortfuse/renodx, src/games/totk, MIT; THIRD_PARTY_NOTICES.md); the rest of this file is ours.
#include "vk.h"

#include <math.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "hdr_encode_spv.h"
#include "hdr_composite_spv.h"
#include "hdr_dither_spv.h"
#include "hdr_fullscreen_spv.h"
#include "hdr_tonemap_spv.h"
#include "hdr_ui_spv.h"
#include "host.h"
#include "nvn_api.h"
#include "vk_exec.h"
#include "platform/platform.h"

#define SLOTS 8

// ---- settings

static int g_wanted = -1;

int vk_hdr_wanted(void) {
    if (g_wanted < 0) g_wanted = cfg_bool("TOTK_HDR");
    return g_wanted;
}

void vk_hdr_off(void) { g_wanted = 0; }

// Read configuration again when the menu changes it or the window moves to a display with other levels.
typedef struct { float peak, game, ui, hue, boost, expansion; } Nits;
static uint32_t display_nits;   // whole nits: low 16 bits peak, high 16 bits SDR white

void vk_hdr_set_display_levels(float peak, float white) {
    uint32_t p = isfinite(peak) && peak >= 100 && peak <= 10000 ? (uint32_t)(peak + 0.5f) : 0;
    uint32_t w = isfinite(white) && white >= 80 && white <= 500 ? (uint32_t)(white + 0.5f) : 0;
    uint32_t levels = p | w << 16;
    if (__atomic_exchange_n(&display_nits, levels, __ATOMIC_ACQ_REL) != levels)
        rt_log("hdr: display reports peak %u, SDR white %u nits (0 means unavailable)", p, w);
}

static Nits nits(void) {
    static _Thread_local unsigned cfg_seen = ~0u;
    static _Thread_local uint32_t display_seen;
    static _Thread_local Nits n;
    unsigned version = cfg_version();
    uint32_t display = __atomic_load_n(&display_nits, __ATOMIC_ACQUIRE);
    if (cfg_seen == version && display_seen == display) return n;
    cfg_seen = version;
    display_seen = display;
    float peak = (float)cfg_double("TOTK_HDR_PEAK_NITS");
    float game = (float)cfg_double("TOTK_HDR_GAME_NITS");
    float ui = (float)cfg_double("TOTK_HDR_UI_NITS");
    float reported_peak = (float)(display & 65535), white = (float)(display >> 16);
    float auto_peak = reported_peak > 0 ? reported_peak : 1000.0f;
    float auto_white = white > 0 ? white : 203.0f;
    n.peak = peak > 0 ? fminf(fmaxf(peak, 100.0f), 10000.0f) : auto_peak;
    n.game = game > 0 ? fminf(fmaxf(game, 80.0f), 500.0f) : auto_white;
    n.ui = ui > 0 ? fminf(fmaxf(ui, 80.0f), 500.0f) : auto_white;
    n.hue = fminf(fmaxf((float)cfg_double("TOTK_HDR_HUE"), 0.0f), 100.0f) / 100.0f;
    n.boost = fminf(fmaxf((float)cfg_double("TOTK_HDR_HIGHLIGHT_BOOST"), 0.0f), 200.0f) / 100.0f;
    n.expansion = fminf(fmaxf((float)cfg_double("TOTK_HDR_COLOR_EXPANSION"), 0.0f), 100.0f) / 100.0f;
    return n;
}

float vk_hdr_peak_nits(void) { return nits().peak; }

// The present-time options, read again only when a setting changes (each lookup walks the environment and the table).
typedef struct {
    int linear;
    int fsr;          // TOTK_UPSCALER = fsr
    int pattern;      // TOTK_HDR_PATTERN: 1 near-black, 2 peak
    float dither;     // TOTK_HDR_DITHER_STRENGTH / 100 while TOTK_HDR_DITHER is on, else 0 (not clamped)
} PresentOpts;

static PresentOpts present_opts(void) {
    static _Thread_local unsigned seen = ~0u;
    static _Thread_local PresentOpts o;
    unsigned version = cfg_version();
    if (seen == version) return o;
    seen = version;
    const char *linear = cfg_get("TOTK_HDR_LINEAR");
    o.linear = !linear || strcmp(linear, "0");
    o.fsr = !strcmp(cfg_value("TOTK_UPSCALER"), "fsr");
    const char *pattern = cfg_value("TOTK_HDR_PATTERN");
    o.pattern = pattern && !strcmp(pattern, "near-black") ? 1 : pattern && !strcmp(pattern, "peak") ? 2 : 0;
    o.dither = cfg_bool("TOTK_HDR_DITHER") ? (float)cfg_double("TOTK_HDR_DITHER_STRENGTH") / 100.0f : 0;
    return o;
}

void vk_hdr_get_levels(float out[3]) {
    Nits n = nits();
    out[0] = n.peak, out[1] = n.game, out[2] = n.ui;
}

int vk_hdr_linear_enabled(void) {
    return present_opts().linear;
}

void vk_hdr_support(float out[4]) {
    Nits n = nits();
    out[0] = n.game / n.ui;                              // the picture's white against the HUD's
    out[1] = n.peak > n.game ? n.peak / n.game : 1.0f;   // the peak against the picture's white
    out[2] = n.hue;                                      // hue correction of highlights (hdr_tonemap.frag)
    out[3] = n.boost;
}

// ---- 1. the tonemap shader

enum { SPV_OP_NAME = 5, SPV_OP_TYPE_FLOAT = 22, SPV_OP_CONSTANT = 43, SPV_OP_DECORATE = 71, SPV_DEC_BINDING = 33,
       SPV_DEC_SET = 34 };

// The variables of the game's shader, in the order of hdr_tonemap.frag's bindings 0..4.
static const char *const tm_names[5] = {"support_buffer", "fp_t_tcb_8", "fp_t_tcb_A", "fp_c1", "fp_c3"};

static int name_is(const uint32_t *a, uint32_t len, const char *s) {   // OpName operands after the id
    size_t n = strlen(s);
    return (len - 2) * 4 >= n + 1 && !memcmp(a + 1, s, n + 1);
}

// The game's FSR 1 pass after the tonemap (some frames take it in place of the plain pass, at 1:1 as well as when it
// scales up) clamps colour per channel. The 1.4.3 shader stores clamp(colour / 3.5, 0.0, 1.0) * 3.5.
// The filter weights have their own 0..1 clamps. Change only the clamps feeding an output store, directly or
// through the 3.5 multiplier, to max(x, 0.0). This shortens each changed instruction by one word. Recognised by FSR's two
// reciprocal constants (0x7ef07ebb, 0x7ef19fff) and its one texture fp_t_tcb_8. Returns the clamps changed, -1 for
// that shader with no output clamp found (a translator that stores the colour another way), 0 for any other shader.
enum { SPV_OP_EXT_INST_IMPORT = 11, SPV_OP_EXT_INST = 12, SPV_OP_VARIABLE = 59, SPV_OP_STORE = 62,
       SPV_OP_ACCESS_CHAIN = 65, SPV_OP_FMUL = 133, SPV_SC_OUTPUT = 3, GLSL_FMAX = 40, GLSL_FCLAMP = 43 };

static int fsr_unclamp(const uint32_t *w, uint64_t n, uint32_t **variant, uint64_t *variant_words) {
    uint32_t bound = w[3], glsl = 0, float_type = 0, zero = 0, one = 0, scale = 0;
    int magic = 0, tex = 0;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return 0;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_EXT_INST_IMPORT && len >= 3 && name_is(a, len, "GLSL.std.450")) glsl = a[0];
        else if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) float_type = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4) {
            magic |= (a[2] == 0x7ef07ebbu) | (a[2] == 0x7ef19fffu) << 1;
            if (a[0] == float_type && float_type && a[2] == 0) zero = a[1];
            if (a[0] == float_type && float_type && a[2] == 0x3f800000u) one = a[1];
            if (a[0] == float_type && float_type && a[2] == 0x40600000u) scale = a[1];   // 3.5
        } else if (op == SPV_OP_NAME && len >= 3 && name_is(a, len, "fp_t_tcb_8")) tex = 1;
        i += len;
    }
    if (magic != 3 || !tex) return 0;
    if (!glsl || !zero || !one || !bound) return -1;
    uint8_t *out = calloc(bound, 1);   // id -> 1: a pointer into an Output variable, 2: a value stored through one
    if (!out) return 0;
    for (uint64_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_VARIABLE && len >= 4 && a[2] == SPV_SC_OUTPUT && a[1] < bound) out[a[1]] = 1;
        else if (op == SPV_OP_ACCESS_CHAIN && len >= 4 && a[2] < bound && out[a[2]] == 1 && a[1] < bound) out[a[1]] = 1;
        else if (op == SPV_OP_STORE && len >= 3 && a[0] < bound && out[a[0]] == 1 && a[1] < bound) out[a[1]] = 2;
    }
    for (uint64_t i = 5; scale && i < n; i += w[i] >> 16) {
        const uint32_t *a = w + i + 1;
        if ((w[i] & 0xffff) != SPV_OP_FMUL || (w[i] >> 16) != 5 || a[0] != float_type || a[1] >= bound || out[a[1]] != 2)
            continue;
        if (a[2] == scale && a[3] < bound) out[a[3]] = 2;
        if (a[3] == scale && a[2] < bound) out[a[2]] = 2;
    }
    uint32_t *code = malloc(n * sizeof *code);
    if (!code) {
        free(out);
        return 0;
    }
    memcpy(code, w, 5 * sizeof *code);
    int changed = 0;
    uint64_t k = 5;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;   // result type, result, set, instruction, x, min, max
        if (op == SPV_OP_EXT_INST && len == 8 && a[2] == glsl && a[3] == GLSL_FCLAMP && a[1] < bound && out[a[1]] == 2 &&
            a[5] == zero && a[6] == one) {
            uint32_t ins[7] = {7u << 16 | SPV_OP_EXT_INST, a[0], a[1], a[2], GLSL_FMAX, a[4], zero};
            memcpy(code + k, ins, sizeof ins);
            k += 7, changed++;
        } else {
            memcpy(code + k, w + i, len * sizeof *w);
            k += len;
        }
        i += len;
    }
    free(out);
    if (!changed) {
        free(code);
        return -1;
    }
    *variant = code;
    *variant_words = k;
    return changed;
}

uint32_t *vk_hdr_shader_variant(const uint32_t *w, uint64_t n, uint64_t *variant_words) {
    if (!vk_hdr_wanted() || !w || n < 5) return NULL;
    uint32_t *variant;
    int unclamped = fsr_unclamp(w, n, &variant, variant_words);
    if (unclamped > 0) {
        static volatile int32_t fsrs;
        rt_log("hdr: prepared the game's HDR FSR variant (%d output clamps; %d so far)", unclamped,
               plat_inc32(&fsrs));
        return variant;
    }
    if (unclamped < 0) {
        static volatile int32_t missed;
        if (plat_inc32(&missed) == 1)
            rt_log("hdr: the game's FSR pass was found but no clamp of its output; it still clips HDR highlights");
        return NULL;
    }
    // the game's constants: the BT.601 red weight, -1/ln 2 (e^-x as exp2), 2/3 (the grade's red weight), the bloom clamp
    static const float want[4] = {0.298900008f, -1.44269502f, 0.666666687f, 10000.0f};
    uint32_t float_type = 0, found = 0, ids[5] = {0}, bind[5], set[5];
    int has_bind[5] = {0};
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) return NULL;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_TYPE_FLOAT && len == 3 && a[1] == 32) float_type = a[0];
        else if (op == SPV_OP_CONSTANT && len == 4 && a[0] == float_type && float_type)
            for (int k = 0; k < 4; k++) {
                float f;
                memcpy(&f, &a[2], 4);
                if (f == want[k]) found |= 1u << k;
            }
        else if (op == SPV_OP_NAME && len >= 3)
            for (int k = 0; k < 5; k++)
                if (name_is(a, len, tm_names[k])) ids[k] = a[0];
        i += len;
    }
    if (found != 15) return NULL;
    for (int k = 0; k < 5; k++)
        if (!ids[k]) return NULL;
    for (uint64_t i = 5; i < n;) {   // the bindings and sets of those variables
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (op == SPV_OP_DECORATE && len == 4)
            for (int k = 0; k < 5; k++)
                if (a[0] == ids[k]) {
                    if (a[1] == SPV_DEC_BINDING) bind[k] = a[2], has_bind[k] |= 1;
                    else if (a[1] == SPV_DEC_SET) set[k] = a[2], has_bind[k] |= 2;
                }
        i += len;
    }
    for (int k = 0; k < 5; k++)
        if (has_bind[k] != 3) return NULL;
    uint64_t m = sizeof hdr_tonemap_spv / 4;
    uint32_t *out = malloc(sizeof hdr_tonemap_spv);
    if (!out) return NULL;
    memcpy(out, hdr_tonemap_spv, sizeof hdr_tonemap_spv);
    // ours declares binding k for tm_names[k] in set 0: each gets the game's binding and set
    uint32_t bound = out[3], *ours = calloc(bound ? bound : 1, sizeof *ours);   // id -> our binding + 1
    if (!ours) {
        free(out);
        return NULL;
    }
    for (uint64_t i = 5; i < m;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_DECORATE && len == 4 && a[1] == SPV_DEC_BINDING && a[2] < 5) {
            if (a[0] < bound) ours[a[0]] = a[2] + 1;
            a[2] = bind[a[2]];
        }
        i += len;
    }
    for (uint64_t i = 5; i < m;) {
        uint32_t op = out[i] & 0xffff, len = out[i] >> 16;
        uint32_t *a = out + i + 1;
        if (op == SPV_OP_DECORATE && len == 4 && a[1] == SPV_DEC_SET && a[0] < bound && ours[a[0]]) a[2] = set[ours[a[0]] - 1];
        i += len;
    }
    free(ours);
    *variant_words = m;
    static volatile int32_t swaps;
    rt_log("hdr: prepared the game's HDR tonemap shader (%d so far)", plat_inc32(&swaps));
    return out;
}

// ---- 2. the picture the window texture is copied from

int vk_hdr_track;                 // vk_exec_draw.c calls vk_hdr_draw: set at the first present with active HDR
static volatile int32_t g_active;   // the swapchain's encoding (gfx_present.c build_swapchain)
static PlatMutex rec_lock = PLAT_MUTEX_INIT;
// Per presented window image: what the last draw in replay order copied, and where that draw is. Chunks of a replay
// record at once, so a draw of an earlier chunk can get here after one of a later chunk.
static struct { VkImage win, src; VkFormat fmt; uint64_t fence; uint32_t pos; } recs[4];
static int nrecs;

void vk_hdr_set_active(int on) { plat_xchg32(&g_active, on); }
int vk_hdr_active(void) { return plat_cas32(&g_active, 0, 0); }
int vk_hdr_is_pq(void) { return vk_hdr_active() == VK_HDR_HDR10; }

static int is_float(VkFormat f) {
    return f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT ||
           f == VK_FORMAT_R32G32B32A32_SFLOAT;
}

void vk_hdr_draw(VkExec *ex, const VkPipeInfo *info) {
    const VkExecTarget *t = &ex->color[0];
    if (!t->image) return;
    int known = 0;
    for (int i = 0; i < 4; i++)   // unlocked first look: most draws go elsewhere (a stale slot only costs the lock below)
        known |= __atomic_load_n(&recs[i].win, __ATOMIC_RELAXED) == t->image;
    if (!known) return;
    VkImage src = VK_NULL_HANDLE;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    int ntex = 0, slot = -1;
    for (uint32_t i = 0; i < info->n_bindings; i++) {
        const VkPipeBinding *bd = &info->bindings[i];
        if (bd->kind != GFX_RES_TEX || bd->stage != GFX_STAGE_FS || !bd->res) continue;
        ntex += bd->count ? bd->count : 1;
        if ((bd->res->type & 0x7ff) == 3 && !bd->res->separate) slot = bd->res->slot;   // a plain 2D texture
    }
    if (ntex == 1 && slot >= 0 && slot < 128 && ex->tex[1][slot]) {
        const VkTexImage *s = vk_texture_by_id(NVN_HANDLE_TEX(ex->tex[1][slot]), NULL, NULL);
        if (s && !s->gone && is_float(s->format) && s->width == t->width && s->height == t->height && s->samples == 1)
            src = s->image, fmt = s->format;
    }
    plat_mutex_lock(&rec_lock);
    for (int i = 0; i < nrecs; i++)
        if (recs[i].win == t->image && (ex->fence > recs[i].fence || (ex->fence == recs[i].fence && ex->pos >= recs[i].pos)))
            recs[i].src = src, recs[i].fmt = fmt, recs[i].fence = ex->fence, recs[i].pos = ex->pos;
    plat_mutex_unlock(&rec_lock);
}

void vk_hdr_present_source(const VkTexImage *win, VkImage *image, VkFormat *format) {
    if (!vk_hdr_active() || win->hdr_fp16 == VK_HDR_BACKING_DISPLAY) return;
    vk_hdr_track = 1;
    plat_mutex_lock(&rec_lock);
    int r = -1;
    for (int i = 0; i < nrecs; i++)
        if (recs[i].win == win->image) r = i;
    if (r < 0 && nrecs < 4) r = nrecs++, recs[r].win = win->image, recs[r].src = VK_NULL_HANDLE;
    // kept until the next draw into the window texture: a present again without a new copy shows the same picture
    if (r >= 0 && recs[r].src) *image = recs[r].src, *format = recs[r].fmt;
    plat_mutex_unlock(&rec_lock);
    static int logged;
    if (!logged && *image != win->image) logged = 1, rt_log("hdr: the present reads the game's float picture");
}

int vk_hdr_copy_source(VkImage win, VkImage *src, VkFormat *fmt) {
    int ok = 0;
    plat_mutex_lock(&rec_lock);
    for (int i = 0; i < nrecs; i++)
        if (recs[i].win == win) ok = recs[i].src != VK_NULL_HANDLE, *src = recs[i].src, *fmt = recs[i].fmt;
    plat_mutex_unlock(&rec_lock);
    return ok && vk_hdr_active();
}

void vk_hdr_image_gone(VkImage image) {   // a texture image went away: forget it as window or source
    if (!vk_hdr_track) return;   // no records before the first HDR present (vk_hdr_present_source): no lock per image
    plat_mutex_lock(&rec_lock);
    for (int i = 0; i < nrecs; i++) {
        if (recs[i].src == image) recs[i].src = VK_NULL_HANDLE;
        if (recs[i].win == image) recs[i] = recs[--nrecs], recs[nrecs] = (typeof(recs[0])){0}, i--;
    }
    plat_mutex_unlock(&rec_lock);
}

// ---- swapchain

// Set out to the preferred usable HDR surface format and return its encoding.
int vk_hdr_surface_format(const VkSurfaceFormatKHR *f, uint32_t n, VkSurfaceFormatKHR *out) {
    if (!vk_hdr_wanted()) return 0;
    static int logged;
    if (!logged) {
        char b[1024];
        int o = 0;
        for (uint32_t i = 0; i < n && o < (int)sizeof b - 32; i++)
            o += snprintf(b + o, sizeof b - (size_t)o, " %d/%d", (int)f[i].format, (int)f[i].colorSpace);
        rt_log("hdr: surface formats (VkFormat/VkColorSpaceKHR):%s", b);
    }
    const char *pref = cfg_value("TOTK_HDR_FORMAT");
    const int scrgb_first = !strcmp(pref, "scrgb");
    const VkSurfaceFormatKHR formats[] = {
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT},
    };
    VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    for (int pass = 0; pass < 3; pass++) {
        int k = (pass + (scrgb_first ? 2 : 0)) % 3;
        for (uint32_t i = 0; i < n; i++) {
            if (f[i].format != formats[k].format || f[i].colorSpace != formats[k].colorSpace) continue;
            int scrgb = k == 2;
            if (scrgb) {
                VkFormatProperties props;
                vkGetPhysicalDeviceFormatProperties(vk_ctx()->phys, f[i].format, &props);
                if ((props.optimalTilingFeatures & need) != need) continue;
            }
            *out = f[i];
            if (!logged) rt_log("hdr: %s swapchain (format %d)", scrgb ? "scRGB" : "HDR10", (int)f[i].format);
            logged = 1;
            return scrgb ? VK_HDR_SCRGB : VK_HDR_HDR10;
        }
    }
    if (!logged)
        rt_log("hdr: the display offers no usable HDR10 or scRGB format, so the picture stays SDR (Windows: turn on \"Use HDR\" in the "
               "display settings; Linux: a Wayland compositor with colour management and HDR on)");
    logged = 1;
    return 0;
}

// The display's peak and the picture's white for sc; again when the settings change (gfx_present.c calls it on every
// present to an HDR10 swapchain, with new = 1 for a new swapchain).
void vk_hdr_metadata(VkSwapchainKHR sc, int new_sc) {
    static unsigned sent = ~0u;
    VkCtx *c = vk_ctx();
    if (!c->has_hdr_metadata || (!new_sc && cfg_version() == sent)) return;
    sent = cfg_version();
    PFN_vkSetHdrMetadataEXT set = (PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(c->device, "vkSetHdrMetadataEXT");
    if (!set) return;
    Nits n = nits();
    VkHdrMetadataEXT m = {.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
                          .displayPrimaryRed = {0.708f, 0.292f}, .displayPrimaryGreen = {0.170f, 0.797f},
                          .displayPrimaryBlue = {0.131f, 0.046f}, .whitePoint = {0.3127f, 0.3290f},
                          .maxLuminance = n.peak, .minLuminance = 0.0f, .maxContentLightLevel = n.peak,
                          .maxFrameAverageLightLevel = n.game};
    set(c->device, 1, &sc, &m);
}

// ---- 3. present passes

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 ss,
                    VkAccessFlags2 sa, VkPipelineStageFlags2 ds, VkAccessFlags2 da) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = ss, .srcAccessMask = sa,
                               .dstStageMask = ds, .dstAccessMask = da, .oldLayout = from, .newLayout = to,
                               .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                               .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
                          .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

typedef struct { VkImage img; VmaAllocation alloc; VkImageView view; uint32_t w, h; } Img;

static void img_free(VkCtx *c, Img *m) {
    if (m->view) vkDestroyImageView(c->device, m->view, NULL);
    if (m->img) vmaDestroyImage(c->vma, m->img, m->alloc);
    *m = (Img){0};
}

// m at w x h in fmt; another size waits for the device first (earlier presents may still read the old image).
static int img_ensure(VkCtx *c, Img *m, uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage) {
    if (m->img && m->w == w && m->h == h) return 1;
    if (m->img) {
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        img_free(c, m);
    }
    VkImageCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
                            .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(c->vma, &ii, &ai, &m->img, &m->alloc, NULL) != VK_SUCCESS) {
        m->img = VK_NULL_HANDLE;
        return 0;
    }
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m->img,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &m->view) != VK_SUCCESS) {
        m->view = VK_NULL_HANDLE;
        img_free(c, m);
        return 0;
    }
    m->w = w, m->h = h;
    return 1;
}

static struct {
    int tried, ok;
    int dither_tried, composite_tried;
    VkDescriptorSetLayout dsl_composite;
    VkPipelineLayout composite_layout;
    VkPipeline composite;
    VkSampler composite_linear;
    VkFormat last_filter_format;
    int last_filter_linear;
    Img composite_out, decoded;
    PFN_vkCmdPushDescriptorSetKHR push;
    VkSampler sampler, linear;
    VkDescriptorSetLayout dsl_enc, dsl_ui;
    VkPipelineLayout enc_layout, ui_layout;
    VkPipeline enc;
    VkPipeline dither;
    VkPipeline ui;                  // for ui_fmt
    VkFormat ui_fmt;
    Img out;                        // PQ code values of the crop, RGBA16F
    Img dithered;                   // PQ codes rounded to the 10-bit grid, at output size
    Img menu;                       // the in-game menu, RGBA8
    VkImageView src_view[SLOTS];
} H;

static VkShaderModule module(VkCtx *c, const uint32_t *code, size_t size) {
    VkShaderModuleCreateInfo mi = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
    VkShaderModule m = VK_NULL_HANDLE;
    return vkCreateShaderModule(c->device, &mi, NULL, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

static VkDescriptorSetLayout set_layout(VkCtx *c, const VkDescriptorSetLayoutBinding *b, uint32_t n) {
    VkDescriptorSetLayoutCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                          .bindingCount = n, .pBindings = b};
    VkDescriptorSetLayout l = VK_NULL_HANDLE;
    return vkCreateDescriptorSetLayout(c->device, &ci, NULL, &l) == VK_SUCCESS ? l : VK_NULL_HANDLE;
}

static VkPipelineLayout pipe_layout(VkCtx *c, VkDescriptorSetLayout *dsl, VkShaderStageFlags st, uint32_t pc) {
    VkPushConstantRange pr = {st, 0, pc};
    VkPipelineLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                     .pSetLayouts = dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
    VkPipelineLayout l = VK_NULL_HANDLE;
    return vkCreatePipelineLayout(c->device, &li, NULL, &l) == VK_SUCCESS ? l : VK_NULL_HANDLE;
}

static int init(VkCtx *c) {
    H.tried = 1;
    H.push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(c->device, "vkCmdPushDescriptorSetKHR");
    VkDescriptorSetLayoutBinding enc[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutBinding ui = {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    VkSamplerCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
                              .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
                              .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                              .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0};
    if (!H.push || vkCreateSampler(c->device, &si, NULL, &H.sampler) != VK_SUCCESS ||
        !(H.dsl_enc = set_layout(c, enc, 2)) || !(H.dsl_ui = set_layout(c, &ui, 1)) ||
        !(H.enc_layout = pipe_layout(c, &H.dsl_enc, VK_SHADER_STAGE_COMPUTE_BIT, 48)) ||
        !(H.ui_layout = pipe_layout(c, &H.dsl_ui, VK_SHADER_STAGE_FRAGMENT_BIT, 16))) {
        rt_log("hdr: the present passes could not be created; the picture goes out unconverted");
        return 0;
    }
    VkShaderModule m = module(c, hdr_encode_spv, sizeof hdr_encode_spv);
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                      .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                                      .layout = H.enc_layout};
    VkResult r = m ? vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &H.enc) : VK_ERROR_UNKNOWN;
    if (m) vkDestroyShaderModule(c->device, m, NULL);
    if (r != VK_SUCCESS) {
        rt_log("hdr: the present passes could not be created; the picture goes out unconverted");
        return 0;
    }
    return H.ok = 1;
}

VkImage vk_hdr_encode(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, const int crop[4]) {
    VkCtx *c = vk_ctx();
    if (!H.tried) init(c);
    if (!H.ok || !img_ensure(c, &H.out, (uint32_t)crop[2], (uint32_t)crop[3], VK_FORMAT_R16G16B16A16_SFLOAT,
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return VK_NULL_HANDLE;
    slot %= SLOTS;
    if (H.src_view[slot]) vkDestroyImageView(c->device, H.src_view[slot], NULL);
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = src,
                                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.src_view[slot]) != VK_SUCCESS) {
        H.src_view[slot] = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    Nits n = nits();
    // an sRGB format decodes itself through the view; 8-bit UNORM holds sRGB codes the shader decodes
    int decode = fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_UNORM;
    const VkPipelineStageFlags2 CS = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, ALL = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, ALL, VK_ACCESS_2_MEMORY_WRITE_BIT, CS,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    barrier(cb, H.out.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, ALL, 0, CS,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorImageInfo ii = {H.sampler, H.src_view[slot], VK_IMAGE_LAYOUT_GENERAL},
                          oi = {VK_NULL_HANDLE, H.out.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &oi}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.enc);
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.enc_layout, 0, 2, w);
    struct { int32_t offset[2], size[2]; float p[4], grade[4]; } pc = {{crop[0], crop[1]}, {crop[2], crop[3]},
                                                            {n.ui, n.peak, decode ? 1.0f : 0.0f,
                                                             vk_hdr_active() == VK_HDR_SCRGB}, {n.expansion}};
    vkCmdPushConstants(cb, H.enc_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, ((uint32_t)crop[2] + 7) / 8, ((uint32_t)crop[3] + 7) / 8, 1);
    barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, CS, 0, ALL, 0);
    barrier(cb, H.out.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, CS, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, ALL,
            VK_ACCESS_2_MEMORY_READ_BIT);
    return H.out.img;
}

enum { HDR_COMPOSITE_LINEAR_COPY = 3, HDR_COMPOSITE_SRGB_VIEW = 4 };

typedef struct {
    int crop[4], picture[4], output[4];
    float levels[4], grade[4];
} CompositeParams;
_Static_assert(sizeof(CompositeParams) == 80, "hdr_composite.comp push constants");

static void composite_init(VkCtx *c) {
    H.composite_tried = 1;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R16G16B16A16_SFLOAT, &fp);
    const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
                                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((fp.optimalTilingFeatures & features) != features) return;
    VkDescriptorSetLayoutBinding bindings[3] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 2, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    H.dsl_composite = set_layout(c, bindings, 3);
    if (!H.dsl_composite) return;
    // Five vec4s in hdr_composite.comp, within Vulkan's guaranteed 128-byte limit.
    H.composite_layout = pipe_layout(c, &H.dsl_composite, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(CompositeParams));
    if (!H.composite_layout) return;
    VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    if (vkCreateSampler(c->device, &sampler, NULL, &H.composite_linear) != VK_SUCCESS)
        H.composite_linear = VK_NULL_HANDLE;
    VkShaderModule m = module(c, hdr_composite_spv, sizeof hdr_composite_spv);
    if (!m) return;
    VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = m, .pName = "main"},
        .layout = H.composite_layout};
    if (vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &H.composite) != VK_SUCCESS)
        H.composite = VK_NULL_HANDLE;
    vkDestroyShaderModule(c->device, m, NULL);
}

static void composite_dispatch(VkCommandBuffer cb, VkImage in, VkImageView view, VkSampler sampler,
                               const Img *out, const CompositeParams *params) {
    const VkPipelineStageFlags2 cs = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, all = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    barrier(cb, in, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, all, VK_ACCESS_2_MEMORY_WRITE_BIT,
            cs, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    barrier(cb, out->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, all, 0,
            cs, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    int menu = params->output[3];
    if (menu)
        barrier(cb, H.menu.img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                cs, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    VkDescriptorImageInfo images[3] = {
        {sampler, view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, out->view, VK_IMAGE_LAYOUT_GENERAL},
        {H.sampler, menu ? H.menu.view : view, menu ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[3];
    for (uint32_t i = 0; i < 3; i++) {
        writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i,
            .descriptorCount = 1, .descriptorType = i == 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE :
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &images[i]};
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.composite);
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.composite_layout, 0, 3, writes);
    vkCmdPushConstants(cb, H.composite_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *params, params);
    vkCmdDispatch(cb, (out->w + 7) / 8, (out->h + 7) / 8, 1);
    barrier(cb, in, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, 0, all, 0);
    barrier(cb, out->img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            all, VK_ACCESS_2_MEMORY_READ_BIT);
}

VkImage vk_hdr_present_linear(VkCommandBuffer cb, unsigned slot, VkImage src, VkFormat fmt, int sw, int sh,
                              const int crop[4], int width, int height, const int picture[4], int encoding,
                              VkFormat output_format, int menu, int *scaled) {
    *scaled = 0;
    if (crop[2] <= 0 || crop[3] <= 0 || picture[2] <= 0 || picture[3] <= 0) return VK_NULL_HANDLE;
    VkCtx *c = vk_ctx();
    if (!H.tried) init(c);
    if (!H.ok) return VK_NULL_HANDLE;
    if (!H.composite_tried) {
        composite_init(c);
        rt_log("hdr: linear presentation %s", H.composite ? "ready" : "unavailable");
    }
    if (!H.composite || !img_ensure(c, &H.composite_out, (uint32_t)width, (uint32_t)height,
                                   VK_FORMAT_R16G16B16A16_SFLOAT,
                                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return VK_NULL_HANDLE;
    slot %= SLOTS;
    if (H.src_view[slot]) vkDestroyImageView(c->device, H.src_view[slot], NULL);
    H.src_view[slot] = VK_NULL_HANDLE;
    VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = src,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(c->device, &vi, NULL, &H.src_view[slot]) != VK_SUCCESS) {
        H.src_view[slot] = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    VkImageView view = H.src_view[slot];
    int decode = fmt == VK_FORMAT_R8G8B8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_UNORM;
    PresentOpts opt = present_opts();
    int fsr = opt.fsr && (picture[2] > crop[2] || picture[3] > crop[3]);
    Nits n = nits();
    const int source_rect[4] = {0, 0, crop[2], crop[3]};
    if (fsr && decode && img_ensure(c, &H.decoded, (uint32_t)crop[2], (uint32_t)crop[3], VK_FORMAT_R16G16B16A16_SFLOAT,
                                    VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)) {
        CompositeParams cp = {.picture = {0, 0, crop[2], crop[3]}, .output = {crop[2], crop[3], HDR_COMPOSITE_LINEAR_COPY, 0},
                              .levels = {n.ui, n.peak, 1, n.game}};
        memcpy(cp.crop, crop, sizeof cp.crop);
        composite_dispatch(cb, src, view, H.sampler, &H.decoded, &cp);
        src = H.decoded.img, view = H.decoded.view, fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
        sw = crop[2], sh = crop[3], crop = source_rect, decode = 0;
    }
    if (H.last_filter_format != fmt) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(c->phys, fmt, &properties);
        H.last_filter_format = fmt;
        H.last_filter_linear = (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    }
    int linear = H.composite_linear && H.last_filter_linear;
    const int scaled_rect[4] = {0, 0, picture[2], picture[3]};
    if (fsr && !decode && linear) {
        VkImageView result_view;
        VkImage result = vk_fsr_scale(cb, slot, src, fmt, sw, sh, crop, picture[2], picture[3],
                                      fmaxf(1.0f, n.peak / n.ui), &result_view);
        if (result) {
            src = result, view = result_view, crop = scaled_rect;
            *scaled = 1;
        }
    }
    int test = opt.pattern;
    float strength = opt.dither;
    if (encoding == VK_HDR_SDR && (output_format == VK_FORMAT_R8G8B8A8_SRGB || output_format == VK_FORMAT_B8G8R8A8_SRGB))
        encoding = HDR_COMPOSITE_SRGB_VIEW;   // the final Vulkan blit applies the transfer curve
    CompositeParams cp = {.output = {width, height, encoding, menu},
                          .levels = {n.ui, n.peak, (float)decode, n.game}, .grade = {n.expansion, strength, (float)test, (float)linear}};
    memcpy(cp.crop, crop, sizeof cp.crop);
    memcpy(cp.picture, picture, sizeof cp.picture);
    composite_dispatch(cb, src, view, linear ? H.composite_linear : H.sampler, &H.composite_out, &cp);
    return H.composite_out.img;
}

VkImage vk_hdr_dither(VkCommandBuffer cb, VkImage src, VkImageView view, const int rect[4]) {
    if (!H.ok) return VK_NULL_HANDLE;
    float strength = fminf(1.0f, present_opts().dither);
    if (!(strength > 0.0f)) return VK_NULL_HANDLE;
    if (!view && src == H.out.img) view = H.out.view;
    if (!view) return VK_NULL_HANDLE;
    VkCtx *c = vk_ctx();
    if (!H.dither_tried) {
        H.dither_tried = 1;
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(c->phys, VK_FORMAT_R16G16B16A16_SFLOAT, &props);
        VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
        if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) &&
            vkCreateSampler(c->device, &sampler, NULL, &H.linear) == VK_SUCCESS) {
            VkShaderModule m = module(c, hdr_dither_spv, sizeof hdr_dither_spv);
            VkComputePipelineCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                          .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = m, .pName = "main"},
                .layout = H.enc_layout};
            if (m) {
                if (vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &ci, NULL, &H.dither) != VK_SUCCESS)
                    H.dither = VK_NULL_HANDLE;
                vkDestroyShaderModule(c->device, m, NULL);
            }
        }
        rt_log("hdr: HDR10 output dithering %s", H.dither ? "ready" : "unavailable");
    }
    uint32_t w = (uint32_t)rect[2], h = (uint32_t)rect[3];
    if (!H.dither || !img_ensure(c, &H.dithered, w, h, VK_FORMAT_R16G16B16A16_SFLOAT,
                                VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
        return VK_NULL_HANDLE;
    const VkPipelineStageFlags2 cs = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, xf = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            cs, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    barrier(cb, H.dithered.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, xf, 0,
            cs, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    VkDescriptorImageInfo input = {H.linear, view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo output = {VK_NULL_HANDLE, H.dithered.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &input},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &output}};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.dither);
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_COMPUTE, H.enc_layout, 0, 2, writes);
    struct { int rect[4]; float strength; } pc = {{rect[0], rect[1], rect[2], rect[3]}, strength};
    vkCmdPushConstants(cb, H.enc_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
    barrier(cb, H.dithered.img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, cs,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, xf, VK_ACCESS_2_TRANSFER_READ_BIT);
    return H.dithered.img;
}

// The in-game menu's target: an RGBA8 image of the swapchain's size in COLOR_ATTACHMENT_OPTIMAL (its old content
// dropped); the caller renders the menu into the view with a clear to 0.
VkImageView vk_hdr_ui_target(VkCommandBuffer cb, uint32_t w, uint32_t h) {
    VkCtx *c = vk_ctx();
    if (!H.tried) init(c);
    if (!H.ok || !img_ensure(c, &H.menu, w, h, VK_FORMAT_R8G8B8A8_UNORM,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
        return VK_NULL_HANDLE;
    barrier(cb, H.menu.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    return H.menu.view;
}

static int ui_pipeline(VkCtx *c, VkFormat fmt) {
    if (H.ui && H.ui_fmt == fmt) return 1;
    if (H.ui) {   // another swapchain format: earlier presents may still use the old pipeline
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        vkDestroyPipeline(c->device, H.ui, NULL);
        H.ui = VK_NULL_HANDLE;
    }
    VkShaderModule vs = module(c, hdr_fullscreen_spv, sizeof hdr_fullscreen_spv),
                   fs = module(c, hdr_ui_spv, sizeof hdr_ui_spv);
    VkPipelineShaderStageCreateInfo st[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs,
         .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                            .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
                                                 .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState ba = {
        .blendEnable = VK_TRUE, .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD, .colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = 1, .pAttachments = &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                        .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt};
    VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
                                       .stageCount = 2, .pStages = st, .pVertexInputState = &vi,
                                       .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
                                       .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds,
                                       .layout = H.ui_layout};
    VkResult r = vs && fs ? vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gi, NULL, &H.ui) : VK_ERROR_UNKNOWN;
    if (vs) vkDestroyShaderModule(c->device, vs, NULL);
    if (fs) vkDestroyShaderModule(c->device, fs, NULL);
    if (r != VK_SUCCESS) {
        H.ui = VK_NULL_HANDLE;
        rt_log("hdr: the menu pass could not be created; the menu is not shown");
        return 0;
    }
    H.ui_fmt = fmt;
    return 1;
}

// The menu image onto dst (a swapchain image in COLOR_ATTACHMENT_OPTIMAL, view dst_view of format fmt).
void vk_hdr_ui_compose(VkCommandBuffer cb, VkImageView dst_view, VkFormat fmt, uint32_t w, uint32_t h) {
    VkCtx *c = vk_ctx();
    if (!H.ok || !H.menu.img || !ui_pipeline(c, fmt)) return;
    barrier(cb, H.menu.img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dst_view,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca};
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.ui);
    VkViewport v = {0, 0, (float)w, (float)h, 0, 1};
    VkRect2D s = {{0, 0}, {w, h}};
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &s);
    VkDescriptorImageInfo ii = {H.sampler, H.menu.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
                               .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
    rec_push(H.push, cb, VK_PIPELINE_BIND_POINT_GRAPHICS, H.ui_layout, 0, 1, &wr);
    float pc[4] = {nits().ui, fmt == VK_FORMAT_R16G16B16A16_SFLOAT, 0, 0};
    vkCmdPushConstants(cb, H.ui_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
}

void vk_hdr_release(void) {
    VkCtx *c = vk_ctx();
    for (int i = 0; i < SLOTS; i++)
        if (H.src_view[i]) vkDestroyImageView(c->device, H.src_view[i], NULL), H.src_view[i] = VK_NULL_HANDLE;
    img_free(c, &H.out);
    img_free(c, &H.dithered);
    img_free(c, &H.menu);
    img_free(c, &H.composite_out);
    img_free(c, &H.decoded);
    if (H.composite) vkDestroyPipeline(c->device, H.composite, NULL);
    if (H.composite_layout) vkDestroyPipelineLayout(c->device, H.composite_layout, NULL);
    if (H.dsl_composite) vkDestroyDescriptorSetLayout(c->device, H.dsl_composite, NULL);
    if (H.composite_linear) vkDestroySampler(c->device, H.composite_linear, NULL);
    if (H.enc) vkDestroyPipeline(c->device, H.enc, NULL);
    if (H.dither) vkDestroyPipeline(c->device, H.dither, NULL);
    if (H.ui) vkDestroyPipeline(c->device, H.ui, NULL);
    if (H.enc_layout) vkDestroyPipelineLayout(c->device, H.enc_layout, NULL);
    if (H.ui_layout) vkDestroyPipelineLayout(c->device, H.ui_layout, NULL);
    if (H.dsl_enc) vkDestroyDescriptorSetLayout(c->device, H.dsl_enc, NULL);
    if (H.dsl_ui) vkDestroyDescriptorSetLayout(c->device, H.dsl_ui, NULL);
    if (H.sampler) vkDestroySampler(c->device, H.sampler, NULL);
    if (H.linear) vkDestroySampler(c->device, H.linear, NULL);
    memset(&H, 0, sizeof H);
}

// PQ code (0..1023) of a 10-bit channel to the sRGB byte of the same colour at the HUD's white (menu test shots and
// flight thumbnails of an HDR10 swapchain).
static float pq_nits(float e) {
    const float m1 = 0.1593017578125f, m2 = 78.84375f, c1 = 0.8359375f, c2 = 18.8515625f, c3 = 18.6875f;
    float p = powf(e, 1.0f / m2);
    return 10000.0f * powf(fmaxf(p - c1, 0.0f) / (c2 - c3 * p), 1.0f / m1);
}

static float half_to_float(uint16_t bits) {
    int e = (bits >> 10) & 31, m = bits & 1023;
    float v = e == 31 ? (m ? 0.0f : INFINITY) : ldexpf((float)(e ? 1024 + m : m), (e ? e : 1) - 25);
    return bits & 0x8000 ? -v : v;
}

// The swapchain is display-referred. Keep the signed Rec.709 components in scRGB captures and exports.
static void capture_pixel(const uint8_t *in, VkFormat format, float out[3]) {
    if (format == VK_FORMAT_R16G16B16A16_SFLOAT) {
        uint16_t c[4];
        memcpy(c, in, sizeof c);
        for (int k = 0; k < 3; k++) {
            float v = half_to_float(c[k]) * 80.0f;
            out[k] = isfinite(v) ? v : 0.0f;
        }
        return;
    }
    // Rec.2020 to Rec.709 (the inverse of ITU-R BT.2087's matrix).
    static const float m[9] = {1.660491f, -0.587641f, -0.072850f, -0.124550f, 1.132900f, -0.008349f,
                               -0.018151f, -0.100579f, 1.118730f};
    uint32_t v;
    memcpy(&v, in, sizeof v);
    int r = format == VK_FORMAT_A2R10G10B10_UNORM_PACK32 ? 20 : 0;
    float c[3] = {pq_nits((float)(v >> r & 1023) / 1023.0f),
                  pq_nits((float)(v >> 10 & 1023) / 1023.0f),
                  pq_nits((float)(v >> (20 - r) & 1023) / 1023.0f)};
    for (int k = 0; k < 3; k++) out[k] = m[3 * k] * c[0] + m[3 * k + 1] * c[1] + m[3 * k + 2] * c[2];
}

void vk_hdr_to_srgb8(const uint8_t *in, uint8_t *out, size_t px, VkFormat format) {
    float white = nits().ui;
    size_t stride = format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    for (size_t i = 0; i < px; i++) {
        float c[3];
        capture_pixel(in + stride * i, format, c);
        for (int k = 0; k < 3; k++) {
            float l = fminf(fmaxf(c[k] / white, 0.0f), 1.0f);
            float s = l <= 0.0031308f ? 12.92f * l : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
            out[4 * i + k] = (uint8_t)(s * 255.0f + 0.5f);
        }
        out[4 * i + 3] = 255;
    }
}

static void heat_pixel(uint8_t out[4], float luminance, float white) {
    float relative = luminance / white;
    if (relative <= 1.0f) {
        uint8_t grey = (uint8_t)(sqrtf(relative) * 255.0f);
        out[0] = out[1] = out[2] = grey;
    } else {
        out[0] = 255;
        out[1] = (uint8_t)(255.0f * fmaxf(1.0f - (relative - 1.0f) / 3.0f, 0.0f));
        out[2] = (uint8_t)(255.0f * fminf(fmaxf((relative - 4.0f) / 4.0f, 0.0f), 1.0f));
    }
    out[3] = 255;
}

int vk_hdr_save_capture(const char *base, const uint8_t *pixels, uint32_t width, uint32_t height, VkFormat format) {
    if (!width || !height || !pixels || strlen(base) > PLAT_PATH_MAX - 16 ||
        (format != VK_FORMAT_R16G16B16A16_SFLOAT && format != VK_FORMAT_A2B10G10R10_UNORM_PACK32 &&
         format != VK_FORMAT_A2R10G10B10_UNORM_PACK32)) return 0;
    size_t count = (size_t)width * height;
    float *row = malloc((size_t)width * 3 * sizeof *row);
    uint8_t *map = malloc(count * 4);
    char path[PLAT_PATH_MAX];
    snprintf(path, sizeof path, "%s.pfm", base);
    FILE *file = row && map ? fopen(path, "wb") : NULL;
    if (!file) {
        free(row);
        free(map);
        return 0;
    }
    // PFM uses bottom-up rows. A scale of -1 denotes little-endian float data.
    int ok = fprintf(file, "PF\n%u %u\n-1.0\n", width, height) > 0;
    Nits n = nits();
    double sum = 0;
    float peak = 0;
    size_t above_white = 0, stride = format == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
    for (uint32_t y = height; y-- > 0 && ok;) {
        for (uint32_t x = 0; x < width; x++) {
            size_t i = (size_t)y * width + x;
            float *c = row + x * 3;
            capture_pixel(pixels + stride * i, format, c);
            float luma = fmaxf(c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f, 0);
            sum += luma;
            peak = fmaxf(peak, luma);
            above_white += luma > n.game;
            heat_pixel(map + i * 4, luma, n.game);
        }
        ok = fwrite(row, sizeof *row, (size_t)width * 3, file) == (size_t)width * 3;
    }
    if (fclose(file)) ok = 0;
    if (ok) {
        snprintf(path, sizeof path, "%s-heat.png", base);
        rt_write_png(path, map, width, height);
        rt_log("hdr: %ux%u format %d capture %s; mean %.2f nits, peak %.2f nits, %.2f%% above %.0f-nit Game brightness",
               width, height, format, base, sum / (double)count, peak, 100.0 * (double)above_white / (double)count, n.game);
    }
    free(row);
    free(map);
    return ok;
}
