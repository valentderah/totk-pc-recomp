// Screen tab (merged Screen + Graphics): Window & Display, Frame Rate, Resolution & Upscaling, Camera,
// World Quality & Shadows, Color & HDR. Shared by F1 in-game menu and totk --config.
#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ui/menu.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "ui_text.h"
void res_sizes(unsigned out[2], unsigned scene[2]);
}

static const char *const kScreenKeys[] = {
    "FULLSCREEN", "STARTUP_MONITOR", "WINDOW_SIZE", "VK_PRESENT", "GPU_INDEX", "PERF_OVERLAY", "ASPECT", "MOVIE_ASPECT",
    "FPS_LIMIT", "FPS60", "FRAME_GEN", "FRAME_QUEUE", "REFLEX",
    "OUTPUT_RES", "HUD_WIDTH", "RENDER_SCALE", "DYNAMIC_RES", "SCENE_UPSCALER", "DLAA", "DLSS", "UPSCALER_FXAA",
    "FSR_SHARPNESS", "FSR3_CHAR_MASK", "DLSS_PRESET", "DLSS_CHAR_MASK", "DLSS_FIXED_EXPOSURE", "DLSS_LOD_BIAS",
    "DLAA_EFFECTS_AFTER",
    "UPSCALER", "SHARPNESS", "FXAA",
    "FOV", "VERT_PLUS",
    "ANISO", "DRAW_DISTANCE", "LOD_STEADY", "GRASS_RANGE", "GRASS_FADE",
    "SHADOW_RES", "SHADOW_SCALE", "SHADOW_RANGE", "SHADOW_CASCADE_BLEND", "PCSS", "CONTACT_SHADOWS",
    "COLOR_PRESET", "COLOR_BRIGHTNESS", "COLOR_CONTRAST", "COLOR_SATURATION", "COLOR_GAMMA",
    "HDR", "HDR_PEAK_NITS", "HDR_GAME_NITS", "HDR_UI_NITS", "HDR_HUE",
};

int tab_screen_keys(const char *const **out) {
    *out = kScreenKeys;
    return (int)(sizeof kScreenKeys / sizeof *kScreenKeys);
}

static const int kSizes[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080},
                                {2560, 1440}, {3200, 1800}, {3840, 2160}};
enum { MAX_SIZES = sizeof kSizes / sizeof *kSizes + 2 };

static void row_window_size(int mw, int mh) {
    int sz[MAX_SIZES][2], n = 0, cw = 0, ch = 0;
    // Keep the current value even after moving to a smaller display. Either addition can already be a preset.
    auto add = [&](int w, int h) {
        int at = n;
        for (int i = 0; i < n; i++) {
            if (sz[i][0] == w && sz[i][1] == h) return;
            if ((int64_t)sz[i][0] * sz[i][1] > (int64_t)w * h) { at = i; break; }
        }
        memmove(sz[at + 1], sz[at], sizeof sz[0] * (n - at));
        sz[at][0] = w, sz[at][1] = h, n++;
    };
    int have = mw > 0 && mh > 0;
    unsigned current[2];
    int cur_ok = cfg_display_size("TOTK_WINDOW_SIZE", current);
    cw = (int)current[0], ch = (int)current[1];
    for (size_t i = 0; i < sizeof kSizes / sizeof *kSizes; i++) {
        int w = kSizes[i][0], h = kSizes[i][1];
        if (have && (w > mw || h > mh) && !(cur_ok && w == cw && h == ch) && !(w == 1920 && h == 1080)) continue;
        add(w, h);
    }
    if (cur_ok) add(cw, ch);
    if (mw >= 640 && mh >= 360 && mw <= 7680 && mh <= 4320) add(mw, mh);
    char vals[MAX_SIZES][24], shown[MAX_SIZES][32];
    const char *pv[MAX_SIZES], *pn[MAX_SIZES];
    for (int i = 0; i < n; i++) {
        snprintf(vals[i], sizeof vals[i], "%dx%d", sz[i][0], sz[i][1]);
        snprintf(shown[i], sizeof shown[i], "%d × %d", sz[i][0], sz[i][1]);
        pv[i] = vals[i];
        pn[i] = shown[i];
    }
    static char note[96];
    const char *mon = nullptr;
    if (have) {
        snprintf(note, sizeof note, menu_text(UI_MENU_MONITOR_HINT), mw, mh);
        mon = note;
    }
    opt_choice_list("TOTK_WINDOW_SIZE", UI_MENU_WINDOW_SIZE, pv, pn, n, UI_MENU_WINDOW_SIZE_DESC, -1, mon);
}

static void row_gpu(void) {
    enum { MAX_GPUS = 8 };
    int count = menu_gpu_count();
    if (count > MAX_GPUS) count = MAX_GPUS;
    const char *vals[MAX_GPUS + 1], *names[MAX_GPUS + 1];
    char idx[MAX_GPUS][4];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GPU_AUTO);
    for (int i = 0; i < count; i++) {
        snprintf(idx[i], sizeof idx[i], "%d", i);
        vals[i + 1] = idx[i];
        names[i + 1] = menu_gpu_name(i);
    }
    opt_choice_list("TOTK_GPU_INDEX", UI_MENU_GPU, vals, names, count + 1, UI_MENU_GPU_DESC);
}

static void row_startup_monitor(void) {
    enum { MAX_MONS = 8 };
    int count = gfx_window_monitor_count();
    if (count < 0) count = 0;
    if (count > MAX_MONS) count = MAX_MONS;
    const char *vals[MAX_MONS + 2], *names[MAX_MONS + 2];
    char idx[MAX_MONS + 1][12], labels[MAX_MONS][96];
    int n = 0;
    vals[n] = "0";
    names[n] = menu_text(UI_MENU_STARTUP_MONITOR_AUTO);
    n++;
    for (int i = 1; i <= count; i++) {
        snprintf(idx[i - 1], sizeof idx[i - 1], "%d", i);
        if (!gfx_window_monitor_label(i, labels[i - 1], sizeof labels[i - 1]))
            snprintf(labels[i - 1], sizeof labels[i - 1], "%d", i);
        vals[n] = idx[i - 1];
        names[n] = labels[i - 1];
        n++;
    }
    int cur = cfg_int("TOTK_STARTUP_MONITOR");
    if (cur > count) {
        snprintf(idx[MAX_MONS], sizeof idx[MAX_MONS], "%d", cur);
        vals[n] = idx[MAX_MONS];
        names[n] = idx[MAX_MONS];
        n++;
    }
    opt_choice_list("TOTK_STARTUP_MONITOR", UI_MENU_STARTUP_MONITOR, vals, names, n, UI_MENU_STARTUP_MONITOR_DESC);
}

static void row_fps_limit(void) {
    static const char *const vals[] = {"30", "40", "45", "60", "72", "80", "90", "120", "144", "display"};
    static const UiTextId ids[] = {UI_MENU_FPS_30, UI_MENU_FPS_40, UI_MENU_FPS_45,  UI_MENU_FPS_60,  UI_MENU_FPS_72,
                                   UI_MENU_FPS_80, UI_MENU_FPS_90, UI_MENU_FPS_120, UI_MENU_FPS_144, UI_MENU_FPS_DISPLAY};
    static_assert(sizeof vals / sizeof *vals == sizeof ids / sizeof *ids);
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    for (int i = 0; i < N; i++) names[i] = menu_text(ids[i]);
    static char display[64], note[192];
    double hz = gfx_window_refresh_hz();
    const char *hz_note = nullptr;
    if (hz > 0) {
        snprintf(display, sizeof display, menu_text(UI_MENU_FPS_DISPLAY_HZ), hz);
        names[N - 1] = display;
        snprintf(note, sizeof note, menu_text(UI_MENU_REFRESH_HINT), hz);
        hz_note = note;
    }
    const char *set = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    int cur = (!set || !*set) && old && !strcmp(old, "0") ? 0 : -1;
    opt_choice_list("TOTK_FPS_LIMIT", UI_MENU_FPS_LIMIT, vals, names, N, UI_MENU_FPS_LIMIT_DESC, cur, nullptr, hz_note);
}

static void row_output_res(int mw, int mh) {
    static const char *const presets[] = {"1280x720", "1600x900", "1920x1080", "2560x1440", "3200x1800", "3840x2160",
                                          "2560x1080", "3440x1440", "3840x1600", "5120x2160", "3840x1080", "5120x1440", "7680x2160",
                                          "1280x800", "1680x1050", "1920x1200", "2560x1600",
                                          "1920x1280", "2160x1440", "2256x1504", "2880x1920", "3000x2000",
                                          "1440x1080", "1600x1200", "2048x1536", "2732x2048",
                                          "2340x1080", "3120x1440", "2400x1080", "3200x1440"};
    enum { N = sizeof presets / sizeof *presets };
    char shown[N + 1][32], monitor[24];
    const char *names[N + 1], *vals[N + 1];
    int n = N;
    // resolution.c rounds odd dimensions down. Only offer an exact match.
    bool offer = mw >= 1280 && mh >= 720 && mw <= 7680 && mh <= 4320 && !(mw & 1) && !(mh & 1) &&
                 3 * mw >= 4 * mh && 9 * mw <= 32 * mh;
    for (int i = 0; i < N; i++) {
        int w = 0, h = 0;
        vals[i] = presets[i];
        sscanf(vals[i], "%dx%d", &w, &h);
        snprintf(shown[i], sizeof shown[i], "%d × %d", w, h);
        names[i] = shown[i];
        if (w == mw && h == mh) offer = false;
    }
    if (offer) {
        snprintf(monitor, sizeof monitor, "%dx%d", mw, mh);
        snprintf(shown[n], sizeof shown[n], "%d × %d", mw, mh);
        vals[n] = monitor;
        names[n] = shown[n];
        n++;
    }
    const int need = ROMFS_NEED_LAYOUT | ROMFS_NEED_SHAPED_PROMPTS;
    int state = menu_folders_state(need);
    const char *note = !(menu_folders_missing() & need) ? nullptr
                       : state > 0                      ? menu_text(UI_MENU_OUTPUT_RES_PREPARING)
                       : state < 0                      ? menu_text(UI_MENU_SHAPE_PREPARE_FAILED)
                                                        : menu_text(UI_MENU_OUTPUT_RES_NO_LAYOUT);
    opt_choice_list("TOTK_OUTPUT_RES", UI_MENU_OUTPUT_RES, vals, names, n, UI_MENU_OUTPUT_RES_DESC, -1, note);
    menu_folders_retry("##shape_prepare", need);
}

static void row_hud_width(void) {
    unsigned shape[2];
    cfg_display_size("TOTK_OUTPUT_RES", shape);
    unsigned w = shape[0], h = shape[1];
    cfg_shape_size(w, h, shape);
    double aspect = (double)shape[0] / shape[1];
    if (16.0 / 9 >= aspect * 0.99) return;
    const char *vals[3] = {"full", "21:9", "16:9"}, *names[3] = {menu_text(UI_MENU_HUD_WIDTH_FULL), "21:9", "16:9"};
    int n = 21.0 / 9 < aspect * 0.99 ? 3 : 2;
    if (n == 2) vals[1] = vals[2], names[1] = names[2];
    opt_choice_list("TOTK_HUD_WIDTH", UI_MENU_HUD_WIDTH, vals, names, n, UI_MENU_HUD_WIDTH_DESC);
}

static const char *row_scene_upscaler(void) {
    enum { N = 5 };
    static const char *const all[N] = {"off", "dlss", "fsr3", "fsr4", "xess"};
    static const int engines[N] = {UPSCALER_OFF, UPSCALER_DLSS, UPSCALER_FSR3, UPSCALER_FSR4, UPSCALER_XESS};
    static const UiTextId ids[N] = {UI_MENU_SCENE_UPSCALER_OFF, UI_MENU_SCENE_UPSCALER_DLSS, UI_MENU_SCENE_UPSCALER_FSR3,
                                    UI_MENU_SCENE_UPSCALER_FSR4, UI_MENU_SCENE_UPSCALER_XESS};
    const char *now = cfg_scene_upscaler();
    const char *vals[N], *names[N];
    static char note[256];
    note[0] = 0;
    int n = 0, cur = -1;
    for (int i = 0; i < N; i++) {
        int why = vk_upscaler_missing(engines[i]);
        if (why && ((why != UPSCALER_MISSING_OS && engines[i] != UPSCALER_XESS) || !strcmp(now, all[i]))) {
            UiTextId t = engines[i] == UPSCALER_FSR4
                             ? (why == UPSCALER_MISSING_DLL  ? UI_MENU_SCENE_UPSCALER_NO_FSR4_DLL
                                : why == UPSCALER_MISSING_OS ? UI_MENU_SCENE_UPSCALER_NO_FSR4_OS
                                                             : UI_MENU_SCENE_UPSCALER_NO_FSR4_GPU)
                         : engines[i] == UPSCALER_XESS
                             ? (why == UPSCALER_MISSING_DLL  ? UI_MENU_SCENE_UPSCALER_NO_XESS_DLL
                                : why == UPSCALER_MISSING_OS ? UI_MENU_SCENE_UPSCALER_NO_XESS_OS
                                                             : UI_MENU_SCENE_UPSCALER_NO_XESS_GPU)
                         : why == UPSCALER_MISSING_DLL ? UI_MENU_SCENE_UPSCALER_NO_DLSS_DLL
                                                       : UI_MENU_SCENE_UPSCALER_NO_DLSS_GPU;
            size_t k = strlen(note);
            snprintf(note + k, sizeof note - k, "%s%s", k ? "; " : "", menu_text(t));
        }
        if (why && strcmp(now, all[i])) continue;
        if (!strcmp(now, all[i])) cur = n;
        vals[n] = all[i], names[n] = menu_text(ids[i]), n++;
    }
    opt_choice_list("TOTK_SCENE_UPSCALER", UI_MENU_SCENE_UPSCALER, vals, names, n, UI_MENU_SCENE_UPSCALER_DESC, cur,
                    note[0] ? note : nullptr);
    return cfg_scene_upscaler();
}

static void row_render_scale(void) {
    static const char *const vals[] = {"game", "50", "67", "75", "100", "125", "150", "200"};
    enum { N = sizeof vals / sizeof *vals };
    char shown[N][32];
    const char *names[N];
    names[0] = menu_text(UI_MENU_RENDER_SCALE_GAME);
    for (int i = 1; i < N; i++) {
        snprintf(shown[i], sizeof shown[i], "%s %%", vals[i]);
        names[i] = shown[i];
    }
    static char note[96];
    const char *rnote = nullptr;
    if (menu_mode() == MENU_IN_GAME) {
        unsigned out[2] = {}, scene[2] = {};
        res_sizes(out, scene);
        if (scene[0] && scene[1]) {
            snprintf(note, sizeof note, menu_text(UI_MENU_RENDER_SIZE_HINT), scene[0], scene[1]);
            rnote = note;
        }
    }
    opt_choice_list("TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE, vals, names, N, UI_MENU_RENDER_SCALE_DESC, -1, rnote);
}

static void row_shadow_res(void) {
    static const char *const vals[] = {"game", "256", "512", "768", "1024", "1536", "2048"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_SHADOW_RES_GAME);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list("TOTK_SHADOW_RES", UI_MENU_SHADOW_RES, vals, names, N, UI_MENU_SHADOW_RES_DESC);
}

static void row_shadow_scale(void) {
    static const char *const vals[] = {"1", "2", "3", "4"};
    static const char *const names[] = {"960 (1x)", "1920 (2x)", "2880 (3x)", "3840 (4x)"};
    opt_choice_list("TOTK_SHADOW_SCALE", UI_MENU_SHADOW_SCALE, vals, names, 4, UI_MENU_SHADOW_SCALE_DESC);
}

static void row_shadow_range(void) {
    static const char *const vals[] = {"100", "150", "200", "300"};
    static const char *const names[] = {"160 m (1x)", "240 m (1.5x)", "320 m (2x)", "480 m (3x)"};
    opt_choice_list("TOTK_SHADOW_RANGE", UI_MENU_SHADOW_RANGE, vals, names, 4, UI_MENU_SHADOW_RANGE_DESC);
}

static void row_grass_range(void) {
    static const char *const vals[] = {"50", "100", "150", "200", "300", "400"};
    static const char *const names[] = {"31 m (0.5x)", "62 m (1x)",  "94 m (1.5x)",
                                        "125 m (2x)",  "188 m (3x)", "250 m (4x)"};
    opt_choice_list("TOTK_GRASS_RANGE", UI_MENU_GRASS_RANGE, vals, names, 6, UI_MENU_GRASS_RANGE_DESC);
}

static void row_draw_distance(void) {
    static const char *const vals[] = {"off", "subtle", "balanced", "extended"};
    const char *names[4] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_DRAW_DISTANCE_SUBTLE),
                            menu_text(UI_MENU_DRAW_DISTANCE_BALANCED), menu_text(UI_MENU_DRAW_DISTANCE_EXTENDED)};
    opt_choice_list("TOTK_DRAW_DISTANCE", UI_MENU_DRAW_DISTANCE, vals, names, 4, UI_MENU_DRAW_DISTANCE_DESC);
}

static const UiTextId color_names[] = {UI_MENU_COLOR_DEFAULT, UI_MENU_COLOR_VIVID, UI_MENU_COLOR_CLARITY,
                                       UI_MENU_COLOR_CUSTOM};
static const char *const color_keys[] = {"TOTK_COLOR_BRIGHTNESS", "TOTK_COLOR_CONTRAST",
                                         "TOTK_COLOR_SATURATION", "TOTK_COLOR_GAMMA"};
static const char *const color_profiles[] = {"default", "vivid", "clarity", "custom"};
static const char *custom_color[4];   // cfg_set retains old strings for readers, valid for this session

static const char *const color_presets[][4] = {
    {"0", "100", "100", "1"}, {"0", "115", "135", "0.95"}, {"2", "110", "115", "1"}};

static void apply_color(int profile) {
    if (profile == 3 && !custom_color[0]) return;
    for (int i = 0; i < 4; i++)
        cfg_set(color_keys[i], profile == 3 ? custom_color[i] : color_presets[profile][i]);
    opt_save_soon();
}

static std::atomic<unsigned> color_steps{0};
extern "C" void menu_cycle_color(void) { color_steps.fetch_add(1); }

// Apply on the present thread with the other settings changes. Remember a custom mix before
// leaving it so a full trip through the profiles restores the exact four slider values.
void tab_screen_color_tick(void) {
    if (!color_steps.load(std::memory_order_relaxed)) return;
    unsigned steps = color_steps.exchange(0);
    if (!steps || cfg_from_env("TOTK_COLOR_PRESET")) return;
    for (auto key : color_keys) if (cfg_from_env(key)) return;
    const char *cur = cfg_value("TOTK_COLOR_PRESET");
    unsigned profile = 0;
    while (profile < 3 && strcasecmp(cur, color_profiles[profile])) profile++;
    // vk_color.c reads the sliders directly. A hand-edited ini can leave the name at Default.
    // Compare numbers so spelling differences such as 1 and 1.00 do not add a fourth stop.
    if (profile < 3)
        for (int i = 0; i < 4; i++)
            if (cfg_double(color_keys[i]) != strtod(color_presets[profile][i], nullptr)) {
                profile = 3;
                break;
            }
    if (profile == 3)
        for (int i = 0; i < 4; i++) custom_color[i] = cfg_value(color_keys[i]);
    unsigned count = custom_color[0] ? 4 : 3;
    profile = (profile + steps) % count;
    cfg_set("TOTK_COLOR_PRESET", color_profiles[profile]);
    apply_color(profile);
    menu_toast(color_names[profile], 1500);
}

static void rows_color(void) {
    if (opt_choice("TOTK_COLOR_PRESET", UI_MENU_COLOR_PRESET, color_names, 4, UI_MENU_COLOR_PRESET_DESC)) {
        const char *p = cfg_value("TOTK_COLOR_PRESET");
        for (int i = 0; i < 4; i++)
            if (!strcmp(p, color_profiles[i])) apply_color(i);
    }
    opt_indent(1);
    bool moved = opt_slider("TOTK_COLOR_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS, -30, 30, UI_MENU_COLOR_BRIGHTNESS_DESC, 1,
                            "%+.0f %%");
    moved |= opt_slider("TOTK_COLOR_CONTRAST", UI_MENU_COLOR_CONTRAST, 70, 150, UI_MENU_COLOR_CONTRAST_DESC, 5, "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_SATURATION", UI_MENU_COLOR_SATURATION, 50, 200, UI_MENU_COLOR_SATURATION_DESC, 5,
                        "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_GAMMA", UI_MENU_COLOR_GAMMA, 0.8f, 1.2f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
    opt_indent(0);
    if (moved && strcmp(cfg_value("TOTK_COLOR_PRESET"), "custom")) {
        cfg_set("TOTK_COLOR_PRESET", "custom");
        opt_save_soon();
    }
}

void tab_screen_rows(float scale) {
    (void)scale;
    // 1. Window & Display
    opt_group(UI_MENU_GROUP_WINDOW);
    opt_toggle("TOTK_FULLSCREEN", UI_MENU_FULLSCREEN, UI_MENU_FULLSCREEN_DESC);
    row_startup_monitor();
    int mw = 0, mh = 0;
    if (!gfx_window_monitor_size(&mw, &mh) || mw <= 0 || mh <= 0) mw = mh = 0;
    row_window_size(mw, mh);
    static const UiTextId present[] = {UI_MENU_PRESENT_MAILBOX, UI_MENU_PRESENT_VSYNC, UI_MENU_PRESENT_IMMEDIATE};
    opt_choice("TOTK_VK_PRESENT", UI_MENU_PRESENT, present, 3, UI_MENU_PRESENT_DESC, menu_present_note());
    row_gpu();
    static const UiTextId perf[] = {UI_MENU_PERF_OFF, UI_MENU_PERF_FPS, UI_MENU_PERF_FULL};
    opt_choice("TOTK_PERF_OVERLAY", UI_MENU_PERF_OVERLAY, perf, 3, UI_MENU_PERF_OVERLAY_DESC);
    static const UiTextId aspect[] = {UI_MENU_ASPECT_FIT, UI_MENU_ASPECT_STRETCH};
    opt_choice("TOTK_ASPECT", UI_MENU_ASPECT, aspect, 2, UI_MENU_ASPECT_DESC);
    static const UiTextId movie_aspect[] = {UI_MENU_MOVIE_ASPECT_KEEP, UI_MENU_MOVIE_ASPECT_STRETCH};
    opt_choice("TOTK_MOVIE_ASPECT", UI_MENU_MOVIE_ASPECT, movie_aspect, 2, UI_MENU_MOVIE_ASPECT_DESC);

    // 2. Frame Rate
    opt_group(UI_MENU_GROUP_FRAMERATE);
    row_fps_limit();
    static const UiTextId frame_gen[] = {UI_MENU_FRAME_GEN_OFF, UI_MENU_FRAME_GEN_FSR3};
    opt_choice("TOTK_FRAME_GEN", UI_MENU_FRAME_GEN, frame_gen, 2, UI_MENU_FRAME_GEN_DESC);
    opt_toggle("TOTK_FRAME_QUEUE", UI_MENU_FRAME_QUEUE, UI_MENU_FRAME_QUEUE_DESC);
    static const UiTextId reflex[] = {UI_MENU_REFLEX_OFF, UI_MENU_REFLEX_AUTO, UI_MENU_REFLEX_ON, UI_MENU_REFLEX_BOOST};
    opt_choice("TOTK_REFLEX", UI_MENU_REFLEX, reflex, 4, UI_MENU_REFLEX_DESC);

    // 3. Resolution & Upscaling
    opt_group(UI_MENU_GRAPHICS);
    row_output_res(mw, mh);
    row_hud_width();
    row_render_scale();
    opt_toggle("TOTK_DYNAMIC_RES", UI_MENU_DYNAMIC_RES, UI_MENU_DYNAMIC_RES_DESC);
    const char *engine = row_scene_upscaler();
    opt_indent(1);
    if (strcmp(engine, "off")) {
        static const UiTextId dlss[] = {UI_MENU_DLSS_DLAA, UI_MENU_DLSS_QUALITY, UI_MENU_DLSS_BALANCED,
                                        UI_MENU_DLSS_PERFORMANCE, UI_MENU_DLSS_ULTRA};
        opt_choice("TOTK_DLSS", UI_MENU_DLSS, dlss, 5, UI_MENU_DLSS_DESC);
        opt_toggle("TOTK_UPSCALER_FXAA", UI_MENU_UPSCALER_FXAA, UI_MENU_UPSCALER_FXAA_DESC);
    }
    if (!strcmp(engine, "fsr3") || !strcmp(engine, "fsr4"))
        opt_slider("TOTK_FSR_SHARPNESS", UI_MENU_FSR_SHARPNESS, 0, 100, UI_MENU_FSR_SHARPNESS_DESC, 5, "%.0f %%");
    if (!strcmp(engine, "fsr3"))
        opt_slider("TOTK_FSR3_CHAR_MASK", UI_MENU_FSR3_CHAR_MASK, 0, 100, UI_MENU_FSR3_CHAR_MASK_DESC, 5, "%.0f %%");
    if (!strcmp(engine, "dlss")) {
        static const UiTextId preset[] = {UI_MENU_DLSS_PRESET_DEFAULT, UI_MENU_DLSS_PRESET_K, UI_MENU_DLSS_PRESET_J,
                                          UI_MENU_DLSS_PRESET_M, UI_MENU_DLSS_PRESET_L};
        opt_choice("TOTK_DLSS_PRESET", UI_MENU_DLSS_PRESET, preset, 5, UI_MENU_DLSS_PRESET_DESC);
        static const UiTextId chars[] = {UI_MENU_DLSS_CHARS_OFF, UI_MENU_DLSS_CHARS_LIGHT, UI_MENU_DLSS_CHARS_MEDIUM,
                                         UI_MENU_DLSS_CHARS_FULL};
        opt_choice("TOTK_DLSS_CHAR_MASK", UI_MENU_DLSS_CHARS, chars, 4, UI_MENU_DLSS_CHARS_DESC);
        opt_toggle("TOTK_DLSS_FIXED_EXPOSURE", UI_MENU_DLSS_FIXED_EXPOSURE, UI_MENU_DLSS_FIXED_EXPOSURE_DESC);
        opt_slider("TOTK_DLSS_LOD_BIAS", UI_MENU_DLSS_LOD_BIAS, -1.0f, 0.0f, UI_MENU_DLSS_LOD_BIAS_DESC, 0.1f, "%.1f");
        opt_toggle("TOTK_DLAA_EFFECTS_AFTER", UI_MENU_DLAA_EFFECTS_AFTER, UI_MENU_DLAA_EFFECTS_AFTER_DESC);
    }
    opt_indent(0);
    static const UiTextId up[] = {UI_MENU_UPSCALER_FSR, UI_MENU_UPSCALER_BILINEAR};
    opt_choice("TOTK_UPSCALER", UI_MENU_UPSCALER, up, 2, UI_MENU_UPSCALER_DESC);
    opt_slider("TOTK_SHARPNESS", UI_MENU_SHARPNESS, 0, 100, UI_MENU_SHARPNESS_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_FXAA", UI_MENU_FXAA, UI_MENU_FXAA_DESC);

    // 4. Camera
    opt_group(UI_MENU_GROUP_CAMERA);
    opt_slider("TOTK_FOV", UI_MENU_FOV, 70, 140, UI_MENU_FOV_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_VERT_PLUS", UI_MENU_VERT_PLUS, UI_MENU_VERT_PLUS_DESC);

    // 5. World Quality & Shadows
    opt_group(UI_MENU_GROUP_WORLD);
    static const char *const aniso[] = {"game", "2", "4", "8", "16"};
    const char *aniso_names[] = {menu_text(UI_MENU_ANISO_GAME), "2x", "4x", "8x", "16x"};
    opt_choice_list("TOTK_ANISO", UI_MENU_ANISO, aniso, aniso_names, 5, UI_MENU_ANISO_DESC);
    row_draw_distance();
    opt_toggle("TOTK_LOD_STEADY", UI_MENU_LOD_STEADY, UI_MENU_LOD_STEADY_DESC);
    row_grass_range();
    opt_toggle("TOTK_GRASS_FADE", UI_MENU_GRASS_FADE, UI_MENU_GRASS_FADE_DESC);
    row_shadow_res();
    row_shadow_scale();
    row_shadow_range();
    opt_toggle("TOTK_SHADOW_CASCADE_BLEND", UI_MENU_SHADOW_CASCADE_BLEND, UI_MENU_SHADOW_CASCADE_BLEND_DESC);
    opt_slider("TOTK_PCSS", UI_MENU_PCSS, 0, 200, UI_MENU_PCSS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_CONTACT_SHADOWS", UI_MENU_CONTACT_SHADOWS, 0, 100, UI_MENU_CONTACT_SHADOWS_DESC, 10, "%.0f %%");

    // 6. Color & HDR
    opt_group(UI_MENU_COLOR);
    rows_color();
    opt_group(UI_MENU_HDR_GROUP);
    opt_toggle("TOTK_HDR", UI_MENU_HDR, UI_MENU_HDR_DESC);
    if (cfg_bool("TOTK_HDR") || opt_filter_active() || opt_count_only()) {
        opt_indent(1);
        opt_slider("TOTK_HDR_PEAK_NITS", UI_MENU_HDR_PEAK, 400, 10000, UI_MENU_HDR_PEAK_DESC, 50, "%.0f");
        opt_slider("TOTK_HDR_GAME_NITS", UI_MENU_HDR_GAME, 80, 500, UI_MENU_HDR_GAME_DESC, 5, "%.0f");
        opt_slider("TOTK_HDR_UI_NITS", UI_MENU_HDR_UI, 80, 500, UI_MENU_HDR_UI_DESC, 5, "%.0f");
        opt_slider("TOTK_HDR_HUE", UI_MENU_HDR_HUE, 0, 100, UI_MENU_HDR_HUE_DESC, 5, "%.0f %%");
        opt_indent(0);
    }
}
