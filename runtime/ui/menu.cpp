// The in-game menu core: Dear ImGui state, the event queue the window adapter fills, gamepad navigation, the Vulkan back
// end on our device and the menu's pages. Free of any window system (menu.h). ImGui runs on the present path only,
// under gfx_present.c's present lock; the event functions only queue.
//
// The Vulkan set-up follows LAS Recomp's runtime/nvn/vulkan/imgui_glue.cpp (https://github.com/peiikai/LASRecomp @
// da35b83a9611d046a9a681aae668d7085954d37f, MIT, Copyright (c) 2026 Peiikai): dynamic rendering into the swapchain
// image, an internal descriptor pool, vertex buffers rotated over more frames than are in flight.
//
// The look (colours, rounding, the tab bar with L / R and Q / E, the window over a dimmed game) follows
// SavageWindRecomp's runtime/ui/menu.mm (https://github.com/Revivedx/SavageWindRecomp @
// 575ad88e02f9a89a9a885d90039d48af33c982f4, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai); the pages are rows of option_rows.cpp.
#include <atomic>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "imgui_internal.h"   // SetFocusID, NavCursorVisible
#include "backends/imgui_impl_vulkan.h"
// A private copy of stb_truetype, the parser Dear ImGui builds its font atlas with, to check a system font before the
// atlas gets it (font_usable). Its asserts only mark the font bad here.
static int g_font_bad;
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_assert(x) ((x) ? (void)0 : (void)(g_font_bad = 1))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "imstb_truetype.h"
#pragma clang diagnostic pop
#include "ui/amiibo_page.h"
#include "ui/binds_page.h"
#include "ui/option_rows.h"
#include "ui/updates.h"

extern "C" {
#include "amiibo.h"
#include "cheats.h"
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#include "input_wsys.h"
#include "mods.h"
#include "perfmon.h"
#include "platform/platform.h"
#include "save_profiles.h"
#include "sysinfo.h"
#include "ui/menu.h"
#include "ui_text.h"
// host.h and vk.h pull in cpu.h, which is C only: the functions the menu needs from them, as declared there.
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vk_queue_lock(void);
void vk_queue_unlock(void);
int vk_exec_replay_workers(void);
void res_sizes(unsigned out[2], unsigned scene[2]);
double frame_step_limit_hz(void);
uint64_t gfx_presents_shown(void);   // gfx_present.c
int gfx_frame_gen_live(void);        // vk_backend.c
extern const int rt_game_version;
extern const char rt_port_version[];
void cheats_frame(uint64_t frame);   // cheats.c
bool tab_cheats(float scale);        // ui/cheats_tab.cpp; true: restart into the rebuild
// audren.h pulls in cpu.h through host.h: the one call the Sound tab needs from it, as declared there.
enum { AUDIO_DEVICE_NAME_MAX = 256 };
int audio_output_devices(char (*names)[AUDIO_DEVICE_NAME_MAX], int max);
int playtime_get(uint64_t *total_s, uint64_t *session_s);   // playtime.c
bool amiibo_check_font_rebuild(void);  // ui/amiibo_page.cpp; check and clear font rebuild request
}
#if defined(_WIN32) || defined(__linux__)
#include "renhdrum_recomp_bridge.h"
#endif

// Roboto Medium (Apache-2.0, ui/fonts/LICENSE-Roboto.txt) with Latin, Vietnamese and Cyrillic glyphs.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"   // #embed in C++
static const unsigned char roboto_ttf[] = {
#embed "fonts/Roboto-Medium.ttf"
};
#pragma clang diagnostic pop

// ---- open state, any thread
static std::atomic<int> g_open;     // the menu is open
static std::atomic<int> g_reset;    // opened or closed since the last laid-out frame: drop stale input
static std::atomic<bool> g_installing;   // keep the game paused until Setup takes over

// g_open, the input block and the log line change together under open_lock, so they cannot disagree when the window thread
// (F1, Esc), the polling thread (combo) and the present path (Continue, B) race.
static PlatMutex open_lock = PLAT_MUTEX_INIT;

// want 0 or 1 sets the state; -1 flips it. Returns the new state.
static int change_open(int want) {
    plat_mutex_lock(&open_lock);
    int open = want < 0 ? !g_open.load() : want;
    if (g_open.load() != open) {
        g_open.store(open);
        g_reset.store(1);
        input_menu(open);
        rt_log("menu: %s", open ? "open" : "closed");
    }
    plat_mutex_unlock(&open_lock);
    return open;
}

static void set_open(int open) { change_open(open); }

static int g_failed_flag();
extern "C" int menu_is_open(void) { return g_open.load(std::memory_order_relaxed); }
extern "C" void menu_toggle(void) {
    if (!g_failed_flag() && !g_installing.load()) change_open(-1);
}

// ---- events from the window adapter, queued while the menu is open; the present path hands them to ImGui
enum { EV_KEY, EV_POS, EV_BUTTON, EV_WHEEL, EV_FOCUS, EV_MAX = 256 };
struct Ev { int type, a, b; float x, y; };
static PlatMutex ev_lock = PLAT_MUTEX_INIT;
static Ev ev_q[EV_MAX];
static int ev_n;

static void push(Ev e) {
    if (!menu_is_open()) return;
    plat_mutex_lock(&ev_lock);
    if (e.type == EV_POS && ev_n && ev_q[ev_n - 1].type == EV_POS) ev_q[ev_n - 1] = e;   // only the newest position
    else if (ev_n < EV_MAX) ev_q[ev_n++] = e;
    plat_mutex_unlock(&ev_lock);
}

extern "C" void menu_event_key(int key, int down) { push({EV_KEY, key, down, 0, 0}); }
extern "C" void menu_event_mouse_pos(float x, float y) { push({EV_POS, 0, 0, x, y}); }
extern "C" void menu_event_mouse_button(int button, int down) { push({EV_BUTTON, button, down, 0, 0}); }
extern "C" void menu_event_wheel(float dx, float dy) { push({EV_WHEEL, 0, 0, dx, dy}); }
extern "C" void menu_event_focus(int focused) { push({EV_FOCUS, focused, 0, 0, 0}); }

static void drain_events(ImGuiIO &io) {
    Ev q[EV_MAX];
    plat_mutex_lock(&ev_lock);
    int n = ev_n;
    for (int i = 0; i < n; i++) q[i] = ev_q[i];
    ev_n = 0;
    plat_mutex_unlock(&ev_lock);
    for (int i = 0; i < n; i++) {
        const Ev &e = q[i];
        switch (e.type) {
        case EV_KEY: io.AddKeyEvent((ImGuiKey)e.a, e.b != 0); break;
        case EV_POS: io.AddMousePosEvent(e.x, e.y); break;
        case EV_BUTTON: io.AddMouseButtonEvent(e.a, e.b != 0); break;
        case EV_WHEEL: io.AddMouseWheelEvent(e.x, e.y); break;
        case EV_FOCUS: io.AddFocusEvent(e.a != 0); break;
        }
    }
}

// ---- gamepad navigation: the Switch buttons of our SDL3 gamepad to ImGui's gamepad keys. Nintendo layout: A (east)
// activates, B (south) cancels.
static const struct { int bit; ImGuiKey key; } pad_keys[] = {
    {B_A, ImGuiKey_GamepadFaceDown}, {B_B, ImGuiKey_GamepadFaceRight}, {B_X, ImGuiKey_GamepadFaceUp},
    {B_Y, ImGuiKey_GamepadFaceLeft}, {B_L, ImGuiKey_GamepadL1}, {B_R, ImGuiKey_GamepadR1},
    {B_ZL, ImGuiKey_GamepadL2}, {B_ZR, ImGuiKey_GamepadR2}, {B_LEFT, ImGuiKey_GamepadDpadLeft},
    {B_UP, ImGuiKey_GamepadDpadUp}, {B_RIGHT, ImGuiKey_GamepadDpadRight}, {B_DOWN, ImGuiKey_GamepadDpadDown},
};
static uint64_t pad_prev;   // buttons at the last frame; a button held when the menu opened counts once released
static int stick_dir = -1;  // the D-pad button the left stick holds, -1 none

// The left stick moves the cursor as the D-pad does (ImGui's own stick handling only scrolls the page): past half way
// it holds the D-pad direction of its larger axis, kept until that axis falls under 0.35; ImGui repeats a held one.
static int stick_to_dpad(int32_t lx, int32_t ly) {
    float x = lx / 32767.0f, y = ly / 32767.0f;   // y up
    float along = stick_dir == B_LEFT ? -x : stick_dir == B_RIGHT ? x : stick_dir == B_UP ? y : stick_dir == B_DOWN ? -y : 0;
    if (stick_dir >= 0 && along > 0.35f) return stick_dir;
    if (fmaxf(fabsf(x), fabsf(y)) < 0.5f) return -1;
    return fabsf(x) > fabsf(y) ? (x < 0 ? B_LEFT : B_RIGHT) : (y > 0 ? B_UP : B_DOWN);
}

static void pad_events(ImGuiIO &io, int reset) {
    uint64_t b;
    int32_t lx, ly;
    int have = input_pad_read(&b, &lx, &ly);
    if (have) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    else io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    stick_dir = stick_to_dpad(lx, ly);
    if (stick_dir >= 0) b |= 1ull << stick_dir;
    if (reset) {
        pad_prev = b;
        return;
    }
    for (const auto &k : pad_keys) {
        uint64_t m = 1ull << k.bit;
        if ((b ^ pad_prev) & m) io.AddKeyEvent(k.key, (b & m) != 0);
    }
    pad_prev = b;
}

// ---- ImGui and its Vulkan back end (present path)
static int g_ctx_ok;              // context made
static std::atomic<int> g_failed; // set-up failed for good (the menu stays closed)
static int g_failed_flag() { return g_failed.load(std::memory_order_relaxed); }
static int g_vk_ok;               // back end initialised for g_vk_fmt
static VkFormat g_vk_fmt;
static float g_font_scale;        // the scale of the uploaded font atlas; 0 when none is uploaded
static char g_font_lang[16];      // the menu language whose system font the atlas merged first (menu_text_lang)
static float g_style_scale;       // the scale the style was last sized for
static ImGuiStyle g_base_style;   // the menu's style at 1080 lines
static uint64_t g_last_ns;
static uint64_t g_cost_ns, g_cost_frames;   // CPU time of layout and recording while open, logged per 600 frames

// Sizes are tuned for 1080 lines and follow the window's height. Under 720 lines at 100% display scale they stay at the
// 720 size; that floor grows with the window's DPI, so a small window on a 150% or 200% display (sizes are physical
// pixels) still gets text as large as the display scale asks for.
static float menu_scale(uint32_t h) {
    float least = 720.0f * (float)gfx_window_dpi() / 96.0f;
    return ((float)h >= least ? (float)h : least) / 1080.0f;
}

// SavageWindRecomp's colours: dark green panels, gold accents.
static void style_init(ImGuiStyle &s) {
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14; s.FrameRounding = 8; s.GrabRounding = 8; s.TabRounding = 8; s.ChildRounding = 10;
    s.WindowPadding = ImVec2(28, 22); s.FramePadding = ImVec2(14, 8); s.ItemSpacing = ImVec2(14, 12);
    s.WindowBorderSize = 0; s.ScrollbarSize = 18;
    ImVec4 *c = s.Colors;
    ImVec4 gold(0.93f, 0.76f, 0.33f, 1), green(0.15f, 0.36f, 0.25f, 1);
    c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.09f, 0.08f, 0.94f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Text] = ImVec4(0.96f, 0.94f, 0.88f, 1);
    c[ImGuiCol_TextDisabled] = ImVec4(0.62f, 0.64f, 0.58f, 1);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.22f, 0.18f, 1);
    c[ImGuiCol_ButtonHovered] = green;
    c[ImGuiCol_ButtonActive] = ImVec4(0.21f, 0.50f, 0.34f, 1);
    c[ImGuiCol_Tab] = ImVec4(0.12f, 0.18f, 0.15f, 1);
    c[ImGuiCol_TabHovered] = green;
    c[ImGuiCol_TabSelected] = ImVec4(0.21f, 0.44f, 0.31f, 1);
    c[ImGuiCol_TabSelectedOverline] = gold;
    c[ImGuiCol_NavCursor] = gold;
    c[ImGuiCol_Separator] = ImVec4(0.30f, 0.36f, 0.30f, 1);
}

static void make_context(void) {
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendPlatformName = "totk_menu";
    style_init(g_base_style);
    ImGui::GetStyle() = g_base_style;
    g_ctx_ok = 1;
}

static void vk_down(void) {
    if (!g_vk_ok) return;
    ImGui_ImplVulkan_Shutdown();
    g_vk_ok = 0;
    g_font_scale = 0;
}

static int vk_up(const MenuTarget *t) {
    if (g_vk_ok && g_vk_fmt == t->format) return 1;
    if (g_vk_ok) {   // the swapchain changed format: pipelines for the new one
        vk_queue_lock();
        vkQueueWaitIdle(t->queue);
        vk_queue_unlock();
        vk_down();
    }
    ImGui_ImplVulkan_InitInfo ii = {};
    ii.ApiVersion = VK_API_VERSION_1_3;
    ii.Instance = t->instance;
    ii.PhysicalDevice = t->phys;
    ii.Device = t->device;
    ii.QueueFamily = t->queue_family;
    ii.Queue = t->queue;
    ii.DescriptorPoolSize = 16;
    ii.MinImageCount = 2;
    ii.ImageCount = 6;   // vertex buffers rotate per recorded frame: more than gfx_present.c's 4 frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    g_vk_fmt = t->format;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk_fmt;
    if (!ImGui_ImplVulkan_Init(&ii)) return 0;
    g_vk_ok = 1;
    return 1;
}

// Roboto Medium (Latin with Latin Extended-A for the French oe and the Vietnamese letters Latin-1 lacks:
// 0x0100-0x01B0, the combining marks 0x0300-0x0323 and 0x1EA0-0x1EF9; Cyrillic, dashes and quotes) at 26 px per
// 1080 lines, with the glyphs of the Japanese, Korean and Chinese language names merged in from a system font when
// there is one (each language is named in its own script). A catalog row also holds menu text (Japanese, Korean,
// Simplified Chinese), so every string of the row goes into the builder: the merged font must cover the whole menu
// of that language, not only its name. Made again when the window height changes; the old texture goes after the
// queue is idle (CreateFontsTexture).
static const ImWchar kRanges[] = {0x0020, 0x01B0, 0x0300, 0x0323, 0x0400, 0x052F, 0x1EA0, 0x1EF9, 0x2010, 0x2027, 0};
static const struct { const char *lang; UiTextId name; } kCjk[] = {
    {"ja", UI_MENU_LANGNAME_JA}, {"ko", UI_MENU_LANGNAME_KO}, {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS},
    {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT},
};

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// 1 when Dear ImGui can take this font file: more than the 100 bytes AddFontFromMemoryTTF asserts on, every table of its
// directory inside the file (stb_truetype reads tables without bounds checks, so a cut-off file faults when the glyphs
// are made), and stb_truetype parses it. ImGui asserts on a font it cannot parse, and an assert ends the process with
// 0xc0000409 and no line in the log.
static int font_usable(const uint8_t *d, uint64_t n) {
    if (!d || n <= 100 || n > INT_MAX) return 0;
    int off = stbtt_GetFontOffsetForIndex(d, 0);
    if (off < 0 || (uint64_t)off + 12 > n) return 0;
    uint32_t tables = (uint32_t)d[off + 4] << 8 | d[off + 5];
    if ((uint64_t)off + 12 + 16ull * tables > n) return 0;
    for (uint32_t i = 0; i < tables; i++) {
        const uint8_t *r = d + off + 12 + 16 * i;
        if ((uint64_t)be32(r + 8) + be32(r + 12) > n) return 0;
    }
    stbtt_fontinfo fi;
    g_font_bad = 0;
    return stbtt_InitFont(&fi, d, off) && !g_font_bad;
}

extern "C" int menu_font_check(void) {
    uint64_t n = sizeof roboto_ttf;
    uint8_t *bad = (uint8_t *)malloc(n);
    if (!bad) return 0;
    memcpy(bad, roboto_ttf, n);
    uint32_t tables = (uint32_t)bad[4] << 8 | bad[5];
    for (uint32_t i = 0; i < tables; i++)
        if (!memcmp(bad + 12 + 16 * i, "cmap", 4)) memset(bad + 12 + 16 * i, 0, 4);   // no character map
    int ok = font_usable(roboto_ttf, n) && !font_usable(roboto_ttf, 4096) && !font_usable(roboto_ttf, 100) &&
             !font_usable(bad, n);
    memset(bad, 0, 4);             // an unknown font tag
    ok = ok && !font_usable(bad, n);
    free(bad);
    return ok;
}

// The glyphs of every string of a catalog row (ui_text_visit), for the font that draws that language.
static void add_row_glyphs(void *ctx, const char *text) {
    static_cast<ImFontGlyphRangesBuilder *>(ctx)->AddText(text);
}

static int fonts_up(float scale) {
    enum { N = sizeof kCjk / sizeof *kCjk };
    ImFontAtlas *fa = ImGui::GetIO().Fonts;
    fa->Clear();
    // A whole pixel size. stb_truetype lays a glyph out at the size it is handed, and 26 * (1440 / 1080) = 34.67 puts
    // every horizontal stem on a 0.67 pixel edge, which draws as a thin, washed-out line: on a 1440-line window with a
    // 125% display (the usual 2K desktop) the whole menu reads light and fuzzy. Rounded, the stems keep their weight
    // and every row gets the same line height. Oversampling stays on automatic (2 across under 36 px, 1 above), as it
    // was.
    const float px = floorf(26.0f * scale + 0.5f);
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    fa->AddFontFromMemoryTTF((void *)roboto_ttf, (int)sizeof roboto_ttf, px, &fc, kRanges);
    uint8_t *data[N] = {};
    ImVector<ImWchar> ranges[N];
    // The menu's own language first: Dear ImGui keeps the glyph that reached the atlas first ("Don't overwrite existing
    // glyphs", imgui_draw.cpp). Japanese merged first drew every code point the Japanese and the Simplified Chinese
    // fonts share (直, 者, 每, 骨 ...) in its Japanese shape in a Simplified Chinese menu.
    const char *lang = menu_text_lang();
    int order[N];
    int n = 0;
    for (int i = 0; i < N; i++)
        if (!strcmp(kCjk[i].lang, lang)) order[n++] = i;
    for (int i = 0; i < N; i++)
        if (strcmp(kCjk[i].lang, lang)) order[n++] = i;
    int merged = 0;
    for (int pos = 0; pos < N; pos++) {
        const int i = order[pos];
        char path[512];
        uint64_t size = 0;
        if (!plat_font_path(kCjk[i].lang, path, sizeof path) || !(data[i] = plat_file_read(path, &size))) continue;
        if (!font_usable(data[i], size)) {
            rt_log("menu: system font %s left out: the font parser cannot read it (%llu bytes)", path,
                   (unsigned long long)size);
            free(data[i]);
            data[i] = NULL;
            continue;
        }
        merged++;
        ImFontGlyphRangesBuilder b;
        b.AddText(ui_text_in("en", kCjk[i].name));
        ui_text_visit(kCjk[i].lang, add_row_glyphs, &b);
        // Text the menu shows that no catalog row holds: a mod's cheat names and its folder name,
        // both read from disk at runtime. Their glyphs would otherwise fall back to the missing-glyph box.
        for (int k = 0; k < cheats_count(); k++)
            if (const CheatInfo *ci = cheats_info(k); ci && ci->name) b.AddText(ci->name);
        for (int k = 0; k < mods_count(); k++)
            if (const ModInfo *mi = mods_at(k); mi) b.AddText(mi->name);
        // Add amiibo filenames so they display correctly in the menu
        amiibo_collect_filenames(add_row_glyphs, &b);
        
        b.BuildRanges(&ranges[i]);
        ImFontConfig mc;
        mc.MergeMode = true;
        mc.FontDataOwnedByAtlas = false;
        fa->AddFontFromMemoryTTF(data[i], (int)size, px, &mc, ranges[i].Data);
    }
    vk_queue_lock();   // the upload submits on the queue and waits for it
    int ok = ImGui_ImplVulkan_CreateFontsTexture();
    vk_queue_unlock();
    const int tex_w = fa->TexWidth, tex_h = fa->TexHeight;
    fa->ClearInputData();   // the glyphs are in the texture: the font files and the pixels are not needed again
    fa->ClearTexData();
    for (uint8_t *d : data) free(d);
    rt_log("menu: font atlas at %.1f px (26 x %.3f), texture %dx%d, menu language %s first, language names from %d of "
           "%d system fonts", px, scale, tex_w, tex_h, lang, merged, (int)N);
    g_font_scale = ok ? scale : 0;
    snprintf(g_font_lang, sizeof g_font_lang, "%s", lang);   // a catalog code, "zh-Hans" the longest
    return ok;
}

extern "C" void menu_vk_release(void) {
    if (g_ctx_ok) vk_down();
}

// ---- test hooks
// TOTK_MENU_TEST=<frame>[:<frames per page>]: at that presented frame the menu opens on its first tab; each tab stays
// <frames per page> frames (default 30) and its last frame's swapchain image goes to TOTK_MENU_TEST_DIR (default: the
// working directory) as menu-test-<frame>-<page>.png; after the last tab the menu closes.
// TOTK_MENU_TEST_SET=<frame>:<key>=<value>[,<key>=<value>...][;<frame>:...]: cfg_set of each key (TOTK_ prefix
// optional) at that presented frame; changes live settings with no input, menu open or not. totk.ini is written only by
// the pseudo-key SAVE=1 (cfg_save, as a row change does; a failed write shows the menu's save note).
enum { TAB_SCREEN, TAB_GAME, TAB_SOUND, TAB_CONTROLS, TAB_AMIIBO, TAB_ADVANCED, TAB_MODS, TAB_CHEATS, TAB_COUNT };
enum { TEST_PAGE_FRAMES = 30, TEST_SETS = 16 };
struct TestSet { uint64_t frame; char key[64], value[64]; };
static struct {
    int parsed;
    uint64_t at;          // TOTK_MENU_TEST frame; 0 none
    uint64_t per_page;
    uint64_t opened;      // the frame the hook opened the menu; 0 not yet
    int page;             // the tab being shot; -1 none
    TestSet sets[TEST_SETS];
    int n_sets, next_set; // TOTK_MENU_TEST_SET, in frame order
} g_test = {0, 0, 0, 0, -1, {}, 0, 0};

static void test_parse(void) {
    g_test.parsed = 1;
    if (const char *e = cfg_get("TOTK_MENU_TEST")) {
        long long at = atoll(e), per = 0;
        if (const char *c = strchr(e, ':')) per = atoll(c + 1);
        g_test.at = at > 0 ? (uint64_t)at : 0;
        g_test.per_page = per > 0 ? (uint64_t)per : TEST_PAGE_FRAMES;
    }
    const char *s = cfg_get("TOTK_MENU_TEST_SET");
    while (s && *s) {   // groups "<frame>:<key>=<value>,..." separated by ';'
        char *end;
        unsigned long long f = strtoull(s, &end, 10);
        if (*end != ':') break;
        s = end + 1;
        while (*s && *s != ';' && g_test.n_sets < TEST_SETS) {
            size_t n = strcspn(s, ",;");
            const char *eq = (const char *)memchr(s, '=', n);
            if (eq) {
                TestSet &t = g_test.sets[g_test.n_sets++];
                t.frame = f;
                int kn = (int)(eq - s), vn = (int)(s + n - eq - 1);
                snprintf(t.key, sizeof t.key, "%s%.*s", strncmp(s, "TOTK_", 5) ? "TOTK_" : "", kn, s);
                snprintf(t.value, sizeof t.value, "%.*s", vn, eq + 1);
            }
            s += n;
            if (*s == ',') s++;
        }
        while (*s && *s != ';') s++;
        if (*s == ';') s++;
    }
    if (g_test.at || g_test.n_sets)
        rt_log("menu: test hook: open at frame %llu, %llu frames per page, %d settings changes",
               (unsigned long long)g_test.at, (unsigned long long)g_test.per_page, g_test.n_sets);
}

static void test_apply_sets(uint64_t frame) {
    for (; g_test.next_set < g_test.n_sets && g_test.sets[g_test.next_set].frame <= frame; g_test.next_set++) {
        const TestSet &t = g_test.sets[g_test.next_set];
        rt_log("menu: test hook: frame %llu: %s=%s", (unsigned long long)frame, t.key, t.value);
        if (!strcmp(t.key, "TOTK_SAVE")) rt_log("menu: test hook: cfg_save %s", cfg_save() ? "wrote" : "failed");
        else cfg_set(t.key, t.value);
    }
}

// ---- the lists the Screen and Game tabs build
enum { MAX_GPUS = 8 };
static char g_gpu_names[MAX_GPUS][VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
static int g_gpu_n = -1;   // -1: not listed yet

// The Vulkan devices in vkEnumeratePhysicalDevices order, which TOTK_GPU_INDEX counts in (vk_device.c pick_device).
static void list_gpus(VkInstance inst) {
    if (g_gpu_n >= 0) return;
    VkPhysicalDevice pd[MAX_GPUS];
    uint32_t n = MAX_GPUS;
    if (vkEnumeratePhysicalDevices(inst, &n, pd) < 0) n = 0;   // VK_INCOMPLETE keeps the first MAX_GPUS
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        snprintf(g_gpu_names[i], sizeof g_gpu_names[i], "%s", p.deviceName);
    }
    g_gpu_n = (int)n;
}

// Window sizes: the common 16:9 sizes that fit the monitor, the 1920x1080 default and the current size.
static const int kSizes[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3200, 1800},
                                {3840, 2160}};
enum { MAX_SIZES = sizeof kSizes / sizeof *kSizes + 1 };

static void row_window_size(void) {
    int sz[MAX_SIZES][2], n = 0, mw = 0, mh = 0, cw = 0, ch = 0;
    int have = gfx_window_monitor_size(&mw, &mh);
    int cur_ok = sscanf(cfg_value("TOTK_WINDOW_SIZE"), "%dx%d", &cw, &ch) == 2;
    bool listed = false;
    for (size_t i = 0; i < sizeof kSizes / sizeof *kSizes; i++) {
        int w = kSizes[i][0], h = kSizes[i][1];
        bool cur = cur_ok && w == cw && h == ch;
        if (have && (w > mw || h > mh) && !cur && !(w == 1920 && h == 1080)) continue;
        listed |= cur;
        sz[n][0] = w, sz[n][1] = h, n++;
    }
    if (cur_ok && !listed) {   // the current size where its area puts it
        int at = n;
        while (at > 0 && (long)sz[at - 1][0] * sz[at - 1][1] > (long)cw * ch) at--;
        memmove(sz[at + 1], sz[at], sizeof sz[0] * (n - at));
        sz[at][0] = cw, sz[at][1] = ch, n++;
    }
    char vals[MAX_SIZES][24], shown[MAX_SIZES][32];
    const char *pv[MAX_SIZES], *pn[MAX_SIZES];
    for (int i = 0; i < n; i++) {
        snprintf(vals[i], sizeof vals[i], "%dx%d", sz[i][0], sz[i][1]);
        snprintf(shown[i], sizeof shown[i], "%d × %d", sz[i][0], sz[i][1]);   // U+00D7, the multiplication sign
        pv[i] = vals[i];
        pn[i] = shown[i];
    }
    opt_choice_list("TOTK_WINDOW_SIZE", UI_MENU_WINDOW_SIZE, pv, pn, n, UI_MENU_WINDOW_SIZE_DESC);
}

// ---- the folders the next start needs (romfs.c romfs_folders_missing): a game resolution of another shape needs its
// layout's folder, and Xbox, PlayStation or PC prompts their folder, at that shape too. The setup writes them for the
// displays it saw and the prompts totk.ini had then (installer/steps.py Prepare, PcPrompts, Shapes). When the
// resolution, the HUD width, the prompts or the pad layout ask for one it lacks, the generator starts for the next
// start (romfs_folders_prepare: child processes, the menu does not wait), once per request: a request stays the same
// for SETTLE_NS first, so stepping through the sizes starts none for the ones passed. The notes under the resolution
// and the prompts say so (row_output_res, prompts_note); when it could not start they say that and offer a retry. The
// file checks run only when the request changes, after a settings change (cfg_version).
enum { SETTLE_NS = 1500000000 };
static struct {
    unsigned seen;            // cfg_version of the last look at the settings
    char request[160];        // output_res|hud_width|prompts folder in the settings
    unsigned w, h;
    const char *want;         // input_prompts_folder of the settings (a string literal), NULL for the game's own
    int missing;              // ROMFS_NEED_* for request
    uint64_t at;              // plat_now_ns from which request starts; 0 none waiting
    char asked[160];          // the request started last
    int started;              // for asked: 1 running, -1 failed to start
} g_folders = {~0u, "", 0, 0, nullptr, 0, 0, "", 0};

static void folders_start(void) {
    g_folders.at = 0;
    snprintf(g_folders.asked, sizeof g_folders.asked, "%s", g_folders.request);
    g_folders.started = romfs_folders_prepare(g_folders.w, g_folders.h, g_folders.want) ? 1 : -1;
}

// On every frame the menu lays out (now: start a waiting request at once, as the menu closes). 1 while a request
// waits.
static int folders_tick(bool now) {
    unsigned v = cfg_version();
    if (v != g_folders.seen) {
        g_folders.seen = v;
        const char *layout = cfg_value("TOTK_PAD_LAYOUT");
        int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout);
        if (pick == PROMPTS_AUTO) pick = romfs_prompts_pick();
        const char *want = input_prompts_folder(pick, layout);
        // Without an output_res the display's shape: the default falls back to 1920x1080 while that shape lacks the
        // prompts' folder, and the folders made for it bring the shape back at the next start (cfg_screen_size).
        unsigned s[2] = {0, 0};
        if (!cfg_screen_size(s) && sscanf(cfg_value("TOTK_OUTPUT_RES"), "%ux%u", &s[0], &s[1]) != 2) s[0] = s[1] = 0;
        char request[sizeof g_folders.request];
        snprintf(request, sizeof request, "%ux%u|%s|%s", s[0], s[1], cfg_value("TOTK_HUD_WIDTH"), want ? want : "");
        if (strcmp(request, g_folders.request)) {
            snprintf(g_folders.request, sizeof g_folders.request, "%s", request);
            unsigned w = s[0], h = s[1];
            g_folders.w = w, g_folders.h = h, g_folders.want = want;
            g_folders.missing = w && h ? romfs_folders_missing(w, h, want) : 0;
            g_folders.at = g_folders.missing && strcmp(request, g_folders.asked) && romfs_folders_can_prepare()
                               ? plat_now_ns() + SETTLE_NS : 0;
        }
    }
    if (!g_folders.at || (!now && plat_now_ns() < g_folders.at)) return g_folders.at != 0;
    folders_start();
    return 0;
}

// What happens to the folders of the request in the settings that need (a mask of ROMFS_NEED_*): 0 none missing or
// no tools to make them, 1 being made (or about to start), -1 the generator did not start.
static int folders_state(int need) {
    if (!(g_folders.missing & need)) return 0;
    if (g_folders.at) return 1;
    return g_folders.started && !strcmp(g_folders.asked, g_folders.request) ? g_folders.started : 0;
}

// The retry under a row whose folders did not start.
static void folders_retry(const char *id, int need) {
    if (folders_state(need) < 0 && opt_button(id, UI_MENU_PREPARE_RETRY, UI_MENU_PREPARE_RETRY_DESC)) folders_start();
}

// The game resolution (resolution.c): 16:9 sizes from its smallest, 1280x720 (for weak GPUs), up, the common 21:9 and
// 32:9 monitor sizes (7680x2160: the 57-inch dual-4K ones), the 16:10 screens of the Steam Deck, handhelds and laptops, the 3:2 screens of laptops and
// tablets (Surface, Framework), the 4:3 screens of CRT monitors and iPads and the 19.5:9 and 20:9 screens of phones a
// game is streamed to (the camera and the HUD follow another shape, resolution.c res_init; the installer lays the HUD
// out for each, installer/screens.py ASPECT_SIZES), and the current value when it is another size: any shape from 4:3
// to 32:9 gets a layout of its own (cfg.c cfg_shape_size).
static void row_output_res(void) {
    static const char *const vals[] = {"1280x720", "1600x900", "1920x1080", "2560x1440", "3200x1800", "3840x2160",
                                       "2560x1080", "3440x1440", "3840x1600", "5120x2160", "3840x1080", "5120x1440", "7680x2160",
                                       "1280x800", "1680x1050", "1920x1200", "2560x1600",
                                       "1920x1280", "2160x1440", "2256x1504", "2880x1920", "3000x2000",
                                       "1440x1080", "1600x1200", "2048x1536", "2732x2048",
                                       "2340x1080", "3120x1440", "2400x1080", "3200x1440"};
    enum { N = sizeof vals / sizeof *vals };
    char shown[N][32];
    const char *names[N];
    for (int i = 0; i < N; i++) {
        int w = 0, h = 0;
        sscanf(vals[i], "%dx%d", &w, &h);
        snprintf(shown[i], sizeof shown[i], "%d × %d", w, h);   // U+00D7, the multiplication sign
        names[i] = shown[i];
    }
    // A size of another shape needs that shape's folders (romfs.c overlay_init): the layout, and with Xbox,
    // PlayStation or PC prompts the prompts' one too. Without them the game draws 16:9 with bars or keeps the Switch
    // prompts; folders_tick starts their generator, and the row says they are being made, or that the setup's tools
    // are missing or did not start.
    const int need = ROMFS_NEED_LAYOUT | ROMFS_NEED_SHAPED_PROMPTS;
    int state = folders_state(need);
    const char *note = !(g_folders.missing & need) ? nullptr
                       : state > 0                 ? menu_text(UI_MENU_OUTPUT_RES_PREPARING)
                       : state < 0                 ? menu_text(UI_MENU_SHAPE_PREPARE_FAILED)
                                                   : menu_text(UI_MENU_OUTPUT_RES_NO_LAYOUT);
    opt_choice_list("TOTK_OUTPUT_RES", UI_MENU_OUTPUT_RES, vals, names, N, UI_MENU_OUTPUT_RES_DESC, -1, note);
    folders_retry("##shape_prepare", need);
}

// Offer only caps narrower than the canonical layout, using the same tolerance as romfs.c hud_suffix and Shapes.
// This also keeps a selected 21:9 cap visible after changing to a slightly wider-than-21:9 game resolution.
static void row_hud_width(void) {
    unsigned w = 0, h = 0, shape[2];
    if (sscanf(cfg_value("TOTK_OUTPUT_RES"), "%ux%u", &w, &h) != 2 || !h) return;
    shape[0] = w, shape[1] = h;
    cfg_shape_size(w, h, shape);
    double aspect = (double)shape[0] / shape[1];
    if (16.0 / 9 >= aspect * 0.99) return;
    const char *vals[3] = {"full", "21:9", "16:9"}, *names[3] = {menu_text(UI_MENU_HUD_WIDTH_FULL), "21:9", "16:9"};
    int n = 21.0 / 9 < aspect * 0.99 ? 3 : 2;
    if (n == 2) vals[1] = vals[2], names[1] = names[2];
    opt_choice_list("TOTK_HUD_WIDTH", UI_MENU_HUD_WIDTH, vals, names, n, UI_MENU_HUD_WIDTH_DESC);
}

// The 3D scene upscaler (vk_dlaa.c): off, NVIDIA DLSS, AMD FSR 3.1 or AMD FSR 4, Intel XeSS. An engine that cannot
// run here is left out of the steps, and the note under the value says why; a totk.ini that names it anyway shows it,
// with the same note. Unselected XeSS hides its missing-library note so players without libxess.dll do not see it under
// other choices, while DLSS and FSR 4 keep theirs. FSR 4 and XeSS are Windows only (AMD and Intel ship no Linux
// libraries): elsewhere they are left out without a note.
// Returns the value the settings name ("off", "dlss", "fsr3", "fsr4", "xess"; without scene_upscaler, dlaa = 1 is "dlss").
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
    opt_choice_list("TOTK_RENDER_SCALE", UI_MENU_RENDER_SCALE, vals, names, N, UI_MENU_RENDER_SCALE_DESC);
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

static void row_gpu(void) {
    const char *vals[MAX_GPUS + 1], *names[MAX_GPUS + 1];
    char idx[MAX_GPUS][4];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GPU_AUTO);
    for (int i = 0; i < g_gpu_n; i++) {
        snprintf(idx[i], sizeof idx[i], "%d", i);
        vals[i + 1] = idx[i];
        names[i + 1] = g_gpu_names[i];
    }
    opt_choice_list("TOTK_GPU_INDEX", UI_MENU_GPU, vals, names, g_gpu_n + 1, UI_MENU_GPU_DESC);
}

// The game language: one entry per Mals language file the running game build ships (ui_text_game_langs), each under
// its own name. A code that names no entry exactly (older "en", "fr-CA" on a build without it) selects the first entry
// of the same catalog language.
static void row_game_lang(void) {
    UiGameLang langs[16];
    int n = ui_text_game_langs(rt_game_version, langs, 16);
    const char *vals[17], *names[17];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GAME_LANG_AUTO);
    const char *now = cfg_value("TOTK_LANG");
    int cur = *now ? -1 : 0;
    for (int i = 1; i <= n; i++) {
        vals[i] = langs[i - 1].code;
        names[i] = menu_text(langs[i - 1].name);
        if (*now && !strcmp(now, vals[i])) cur = i;
    }
    for (int i = 1; i <= n && *now && cur < 0; i++)
        if (!strcmp(ui_text_lang(now), ui_text_lang(vals[i]))) cur = i;
    opt_choice_list("TOTK_LANG", UI_MENU_GAME_LANG, vals, names, n + 1, UI_MENU_GAME_LANG_DESC, cur);
}

// The frame limit (frame_rate.c): unset, the older fps60 = 0 still means 30. The monitor choice shows the rate it gives.
static void row_fps_limit() {
    // 40 and 45: the Steam Deck's screen runs at 40 to 60 Hz (the OLED to 90); 40 divides 40 and 120 Hz evenly
    // 72 divides 144 Hz evenly, 80 divides 240 Hz evenly.
    static const char *const vals[] = {"30", "40", "45", "60", "72", "80", "90", "120", "144", "display"};
    static const UiTextId ids[] = {UI_MENU_FPS_30, UI_MENU_FPS_40, UI_MENU_FPS_45,  UI_MENU_FPS_60,  UI_MENU_FPS_72,
                                   UI_MENU_FPS_80, UI_MENU_FPS_90, UI_MENU_FPS_120, UI_MENU_FPS_144, UI_MENU_FPS_DISPLAY};
    static_assert(sizeof vals / sizeof *vals == sizeof ids / sizeof *ids);
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    for (int i = 0; i < N; i++) names[i] = menu_text(ids[i]);
    static char display[64];
    double hz = gfx_window_refresh_hz();
    if (hz > 0) {
        snprintf(display, sizeof display, menu_text(UI_MENU_FPS_DISPLAY_HZ), hz);
        names[N - 1] = display;
    }
    const char *set = cfg_get("TOTK_FPS_LIMIT"), *old = cfg_get("TOTK_FPS60");
    int cur = (!set || !*set) && old && !strcmp(old, "0") ? 0 : -1;
    opt_choice_list("TOTK_FPS_LIMIT", UI_MENU_FPS_LIMIT, vals, names, N, UI_MENU_FPS_LIMIT_DESC, cur);
}

// The menu's name of a TOTK_VK_PRESENT mode (gfx_window_present_mode); NULL for another.
static const char *present_name(const char *mode) {
    static const struct { const char *mode; UiTextId name; } names[] = {
        {"mailbox", UI_MENU_PRESENT_MAILBOX}, {"fifo", UI_MENU_PRESENT_VSYNC}, {"immediate", UI_MENU_PRESENT_IMMEDIATE},
    };
    for (const auto &n : names)
        if (!strcmp(n.mode, mode)) return menu_text(n.name);
    return nullptr;
}

// "in use: VSync" under the Presentation value when the swapchain got another mode than the setting (a driver without
// mailbox gets fifo); NULL when they agree or before the first swapchain.
static const char *present_note(void) {
    const char *got = gfx_window_present_mode(), *name = present_name(got);
    if (!*got || !strcmp(got, cfg_value("TOTK_VK_PRESENT")) || !name) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), name);
    return note;
}

// ---- the tabs
// Colour adjustment (vk_color.c): a profile writes the four values (STS78721's presets, issue #136); moving one of them
// makes the profile Custom.
static void rows_color(void) {
    static const struct { const char *name, *b, *c, *s, *g; } presets[] = {
        {"default", "0", "100", "100", "1"}, {"vivid", "0", "115", "135", "0.95"}, {"clarity", "2", "110", "115", "1"}};
    static const UiTextId names[] = {UI_MENU_COLOR_DEFAULT, UI_MENU_COLOR_VIVID, UI_MENU_COLOR_CLARITY,
                                     UI_MENU_COLOR_CUSTOM};
    opt_group(UI_MENU_COLOR);
    if (opt_choice("TOTK_COLOR_PRESET", UI_MENU_COLOR_PRESET, names, 4, UI_MENU_COLOR_PRESET_DESC)) {
        const char *p = cfg_value("TOTK_COLOR_PRESET");
        for (const auto &e : presets)
            if (!strcmp(p, e.name)) {
                cfg_set("TOTK_COLOR_BRIGHTNESS", e.b), cfg_set("TOTK_COLOR_CONTRAST", e.c);
                cfg_set("TOTK_COLOR_SATURATION", e.s), cfg_set("TOTK_COLOR_GAMMA", e.g);
                cfg_save();
            }
    }
    bool moved = opt_slider("TOTK_COLOR_BRIGHTNESS", UI_MENU_COLOR_BRIGHTNESS, -30, 30, UI_MENU_COLOR_BRIGHTNESS_DESC, 1,
                            "%+.0f %%");
    moved |= opt_slider("TOTK_COLOR_CONTRAST", UI_MENU_COLOR_CONTRAST, 70, 150, UI_MENU_COLOR_CONTRAST_DESC, 5, "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_SATURATION", UI_MENU_COLOR_SATURATION, 50, 200, UI_MENU_COLOR_SATURATION_DESC, 5,
                        "%.0f %%");
    moved |= opt_slider("TOTK_COLOR_GAMMA", UI_MENU_COLOR_GAMMA, 0.8f, 1.2f, UI_MENU_COLOR_GAMMA_DESC, 0.02f, "%.2f");
    if (moved && strcmp(cfg_value("TOTK_COLOR_PRESET"), "custom")) {
        cfg_set("TOTK_COLOR_PRESET", "custom");
        cfg_save();
    }
}

static void tab_screen(float scale) {
    opt_begin("##screen", scale);
    opt_toggle("TOTK_FULLSCREEN", UI_MENU_FULLSCREEN, UI_MENU_FULLSCREEN_DESC);
    row_window_size();
    static const UiTextId present[] = {UI_MENU_PRESENT_MAILBOX, UI_MENU_PRESENT_VSYNC, UI_MENU_PRESENT_IMMEDIATE};
    opt_choice("TOTK_VK_PRESENT", UI_MENU_PRESENT, present, 3, UI_MENU_PRESENT_DESC, present_note());
    row_gpu();
    static const UiTextId perf[] = {UI_MENU_PERF_OFF, UI_MENU_PERF_FPS, UI_MENU_PERF_FULL};
    opt_choice("TOTK_PERF_OVERLAY", UI_MENU_PERF_OVERLAY, perf, 3, UI_MENU_PERF_OVERLAY_DESC);
    opt_group(UI_MENU_GRAPHICS);
    row_output_res();
    row_hud_width();
    row_render_scale();
    opt_toggle("TOTK_DYNAMIC_RES", UI_MENU_DYNAMIC_RES, UI_MENU_DYNAMIC_RES_DESC);
    row_shadow_res();
    static const UiTextId up[] = {UI_MENU_UPSCALER_FSR, UI_MENU_UPSCALER_BILINEAR};
    opt_choice("TOTK_UPSCALER", UI_MENU_UPSCALER, up, 2, UI_MENU_UPSCALER_DESC);
    opt_slider("TOTK_SHARPNESS", UI_MENU_SHARPNESS, 0, 100, UI_MENU_SHARPNESS_DESC, 5, "%.0f %%");
    static const UiTextId aspect[] = {UI_MENU_ASPECT_FIT, UI_MENU_ASPECT_STRETCH};
    opt_choice("TOTK_ASPECT", UI_MENU_ASPECT, aspect, 2, UI_MENU_ASPECT_DESC);
    static const UiTextId movie_aspect[] = {UI_MENU_MOVIE_ASPECT_KEEP, UI_MENU_MOVIE_ASPECT_STRETCH};
    opt_choice("TOTK_MOVIE_ASPECT", UI_MENU_MOVIE_ASPECT, movie_aspect, 2, UI_MENU_MOVIE_ASPECT_DESC);
    opt_slider("TOTK_FOV", UI_MENU_FOV, 70, 140, UI_MENU_FOV_DESC, 5, "%.0f %%");
    opt_toggle("TOTK_VERT_PLUS", UI_MENU_VERT_PLUS, UI_MENU_VERT_PLUS_DESC);
    static const char *const aniso[] = {"game", "2", "4", "8", "16"};
    const char *aniso_names[] = {menu_text(UI_MENU_ANISO_GAME), "2x", "4x", "8x", "16x"};
    opt_choice_list("TOTK_ANISO", UI_MENU_ANISO, aniso, aniso_names, 5, UI_MENU_ANISO_DESC);
    row_shadow_scale();
    row_shadow_range();
    row_grass_range();
    row_draw_distance();
    opt_toggle("TOTK_LOD_STEADY", UI_MENU_LOD_STEADY, UI_MENU_LOD_STEADY_DESC);
    opt_slider("TOTK_PCSS", UI_MENU_PCSS, 0, 200, UI_MENU_PCSS_DESC, 10, "%.0f %%");
    opt_slider("TOTK_CONTACT_SHADOWS", UI_MENU_CONTACT_SHADOWS, 0, 100, UI_MENU_CONTACT_SHADOWS_DESC, 10, "%.0f %%");
    const char *engine = row_scene_upscaler();
    if (strcmp(engine, "off")) {   // the mode serves both engines
        static const UiTextId dlss[] = {UI_MENU_DLSS_DLAA, UI_MENU_DLSS_QUALITY, UI_MENU_DLSS_BALANCED,
                                        UI_MENU_DLSS_PERFORMANCE, UI_MENU_DLSS_ULTRA};
        opt_choice("TOTK_DLSS", UI_MENU_DLSS, dlss, 5, UI_MENU_DLSS_DESC);
    }
    if (!strcmp(engine, "fsr3") || !strcmp(engine, "fsr4"))   // FSR's own sharpening (vk_dlaa.c fsr_evaluate)
        opt_slider("TOTK_FSR_SHARPNESS", UI_MENU_FSR_SHARPNESS, 0, 100, UI_MENU_FSR_SHARPNESS_DESC, 5, "%.0f %%");
    if (!strcmp(engine, "dlss")) {   // DLSS's model, its characters' mask and its other switches (FSR has none)
        static const UiTextId preset[] = {UI_MENU_DLSS_PRESET_DEFAULT, UI_MENU_DLSS_PRESET_K, UI_MENU_DLSS_PRESET_J};
        opt_choice("TOTK_DLSS_PRESET", UI_MENU_DLSS_PRESET, preset, 3, UI_MENU_DLSS_PRESET_DESC);
        static const UiTextId chars[] = {UI_MENU_DLSS_CHARS_OFF, UI_MENU_DLSS_CHARS_LIGHT, UI_MENU_DLSS_CHARS_MEDIUM,
                                         UI_MENU_DLSS_CHARS_FULL};
        opt_choice("TOTK_DLSS_CHAR_MASK", UI_MENU_DLSS_CHARS, chars, 4, UI_MENU_DLSS_CHARS_DESC);
        opt_toggle("TOTK_DLSS_FIXED_EXPOSURE", UI_MENU_DLSS_FIXED_EXPOSURE, UI_MENU_DLSS_FIXED_EXPOSURE_DESC);
        opt_toggle("TOTK_DLAA_EFFECTS_AFTER", UI_MENU_DLAA_EFFECTS_AFTER, UI_MENU_DLAA_EFFECTS_AFTER_DESC);
    }
    static const UiTextId reflex[] = {UI_MENU_REFLEX_OFF, UI_MENU_REFLEX_AUTO, UI_MENU_REFLEX_ON, UI_MENU_REFLEX_BOOST};
    opt_choice("TOTK_REFLEX", UI_MENU_REFLEX, reflex, 4, UI_MENU_REFLEX_DESC);
    opt_toggle("TOTK_FXAA", UI_MENU_FXAA, UI_MENU_FXAA_DESC);
    rows_color();
    opt_group(UI_MENU_HDR_GROUP);
    opt_toggle("TOTK_HDR", UI_MENU_HDR, UI_MENU_HDR_DESC);
    opt_slider("TOTK_HDR_PEAK_NITS", UI_MENU_HDR_PEAK, 400, 10000, UI_MENU_HDR_PEAK_DESC, 50, "%.0f");
    opt_slider("TOTK_HDR_GAME_NITS", UI_MENU_HDR_GAME, 80, 500, UI_MENU_HDR_GAME_DESC, 5, "%.0f");
    opt_slider("TOTK_HDR_UI_NITS", UI_MENU_HDR_UI, 80, 500, UI_MENU_HDR_UI_DESC, 5, "%.0f");
    opt_slider("TOTK_HDR_HUE", UI_MENU_HDR_HUE, 0, 100, UI_MENU_HDR_HUE_DESC, 5, "%.0f %%");
    opt_end();
}

// Play time across runs (playtime.c), read only. Hidden while it is not counted (no profile directory).
static void row_play_time(void) {
    uint64_t total, session;
    if (!playtime_get(&total, &session)) return;
    char value[64], run[64], note[96];
    snprintf(value, sizeof value, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(total / 3600),
             (unsigned)(total / 60 % 60));
    snprintf(run, sizeof run, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(session / 3600),
             (unsigned)(session / 60 % 60));
    snprintf(note, sizeof note, menu_text(UI_MENU_PLAY_TIME_SESSION), run);
    opt_text_row("##play_time", menu_text(UI_MENU_PLAY_TIME), value, note, menu_text(UI_MENU_PLAY_TIME_DESC), false);
}

static void update_card(const updates::State &u, float scale) {
    if (u.phase == updates::Idle) return;
    bool available = u.phase == updates::Available;
    bool busy = u.phase == updates::Downloading || u.phase == updates::Ready;
    bool saving = available && fs_save_busy();
    char details[5120];
    if (available)
        snprintf(details, sizeof details, "%s\n\n%s%s%s", menu_text(UI_MENU_UPDATE_WARNING),
                 *u.notes ? menu_text(UI_MENU_UPDATE_NOTES) : "", *u.notes ? "\n\n" : "", u.notes);
    else
        snprintf(details, sizeof details, "%s", menu_text(u.phase == updates::Failed ? UI_MENU_UPDATE_FAILED :
                 u.phase == updates::Current ? UI_MENU_UPDATE_CURRENT : UI_MENU_UPDATE_DESC));

    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad = 14 * scale, gap = style.ItemSpacing.x, fs = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x, inner = width - 2 * pad;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    char status[256];
    if (available) snprintf(status, sizeof status, menu_text(UI_MENU_UPDATE_AVAILABLE), u.version);
    else snprintf(status, sizeof status, "%s", menu_text(busy ? UI_MENU_UPDATE_DOWNLOAD :
        u.phase == updates::Checking ? UI_MENU_UPDATE_CHECKING :
        u.phase == updates::Current ? UI_MENU_UPDATE_CURRENT : UI_MENU_UPDATES));
    const float title_h = ImGui::CalcTextSize(status, nullptr, false, inner).y;
    const float height = title_h + ImGui::GetFrameHeight() + 2 * pad;
    const ImVec2 q(p.x + width, p.y + height);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 gold = IM_COL32(236, 194, 84, 255);
    dl->AddRectFilled(p, q, available ? IM_COL32(236, 194, 84, 15) : IM_COL32(0, 0, 0, 40), 9 * scale);
    dl->AddRect(p, q, available ? IM_COL32(236, 194, 84, 150) : IM_COL32(255, 255, 255, 40), 9 * scale);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + pad, p.y + pad * 0.7f),
                available ? gold : ImGui::GetColorU32(ImGuiCol_Text), status, nullptr, inner);
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x + pad, p.y + title_h + 1.3f * pad));
    if (busy) {
        ImGui::ProgressBar(u.percent / 100.f, ImVec2(inner, 0));
    } else {
        const char *action = menu_text(available ? UI_MENU_UPDATE_INSTALL : UI_MENU_UPDATE_CHECK);
        const float button = fminf(inner * 0.55f, fmaxf(fs * 6, ImGui::CalcTextSize(action).x + 2 * pad));
        const char *channels[] = {menu_text(UI_MENU_UPDATE_STABLE), menu_text(UI_MENU_UPDATE_PREVIEW)};
        int channel = u.preview;
        ImGui::BeginDisabled(u.phase == updates::Checking);
        ImGui::SetNextItemWidth(inner - button - gap);
        bool changed = ImGui::Combo("##channel", &channel, channels, 2);
        opt_custom_item("##channel", details);
        ImGui::SameLine();
        ImGui::BeginDisabled(saving);
        if (available) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.43f, 0.28f, 1));
        bool clicked = ImGui::Button(action, ImVec2(button, 0));
        if (available) ImGui::PopStyleColor();
        opt_custom_item("##install", saving ? menu_text(UI_MENU_RESTART_SAVING) : details);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (changed) updates::check(channel != 0);
        else if (clicked && !available) updates::check(u.preview);
        else if (clicked && cfg_save()) {
            g_installing.store(true);
            updates::install();
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, q.y));
    ImGui::Dummy(ImVec2(width, 0));
    ImGui::EndGroup();
    opt_custom_item("##updates", details);
}

static void restart_confirm(bool footer = false, bool profiles = false);

static void tab_game(float scale, const updates::State &u) {
    opt_begin("##game", scale);
    row_fps_limit();
    static const UiTextId frame_gen[] = {UI_MENU_FRAME_GEN_OFF, UI_MENU_FRAME_GEN_FSR3};
    opt_choice("TOTK_FRAME_GEN", UI_MENU_FRAME_GEN, frame_gen, 2, UI_MENU_FRAME_GEN_DESC);
    opt_toggle("TOTK_FRAME_QUEUE", UI_MENU_FRAME_QUEUE, UI_MENU_FRAME_QUEUE_DESC);
    row_game_lang();
    static const UiTextId langs[] = {UI_MENU_MENU_LANG_AUTO, UI_MENU_LANGNAME_EN, UI_MENU_LANGNAME_RU,
                                     UI_MENU_LANGNAME_PT_BR, UI_MENU_LANGNAME_ZH_HANS, UI_MENU_LANGNAME_DE,
                                     UI_MENU_LANGNAME_FR, UI_MENU_LANGNAME_ES, UI_MENU_LANGNAME_IT,
                                     UI_MENU_LANGNAME_NL, UI_MENU_LANGNAME_JA, UI_MENU_LANGNAME_KO,
                                     UI_MENU_LANGNAME_VI};
    opt_choice("TOTK_MENU_LANG", UI_MENU_MENU_LANG, langs, sizeof langs / sizeof *langs, UI_MENU_MENU_LANG_DESC);
    static const UiTextId mode[] = {UI_MENU_MODE_DOCKED, UI_MENU_MODE_HANDHELD};
    opt_choice("TOTK_OPERATION_MODE", UI_MENU_OPERATION_MODE, mode, 2, UI_MENU_OPERATION_MODE_DESC);
    opt_toggle("TOTK_ASSUME_FOCUS", UI_MENU_ASSUME_FOCUS, UI_MENU_ASSUME_FOCUS_DESC);
    opt_toggle("TOTK_DISCORD_RPC", UI_MENU_DISCORD_RPC, UI_MENU_DISCORD_RPC_DESC);
    bool pick = false;
    if (int active = save_profile_active()) {
        char player[64];
        snprintf(player, sizeof player, menu_text(UI_MENU_PLAYER), active);
        pick = opt_button("##profiles", UI_MENU_SAVE_PROFILE, UI_MENU_SAVE_PROFILE_DESC, player);
    }
    row_play_time();
    update_card(u, scale);
    opt_end();
    if (pick) ImGui::OpenPopup("##profiles");
    restart_confirm(false, true);
}

// The output device row: System default (TOTK_AUDIO_DEVICE unset) and the playback devices SDL lists, by name. The list
// is read again when the tab comes into view and once a second while it shows, so a device plugged in or out appears
// without reopening the menu. A chosen device that is unplugged keeps its name as the value; the mixer plays on the
// system default meanwhile (audio_mixer.c output_worker).
enum { MAX_AUDIO_DEVICES = 16 };
static char g_audio_names[MAX_AUDIO_DEVICES][AUDIO_DEVICE_NAME_MAX];
static int g_audio_n;

static void row_audio_device(void) {
    static int last_frame = -2;
    static double next_list;
    int frame = ImGui::GetFrameCount();
    double now = ImGui::GetTime();
    if (frame != last_frame + 1 || now >= next_list) {
        g_audio_n = audio_output_devices(g_audio_names, MAX_AUDIO_DEVICES);
        next_list = now + 1.0;
    }
    last_frame = frame;
    const char *vals[MAX_AUDIO_DEVICES + 1], *names[MAX_AUDIO_DEVICES + 1];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_AUDIO_DEVICE_DEFAULT);
    for (int i = 0; i < g_audio_n; i++) vals[i + 1] = names[i + 1] = g_audio_names[i];
    int cur = strcmp(cfg_value("TOTK_AUDIO_DEVICE"), "default") ? -1 : 0;   // "default" in totk.ini is the first row
    opt_choice_list("TOTK_AUDIO_DEVICE", UI_MENU_AUDIO_DEVICE, vals, names, g_audio_n + 1, UI_MENU_AUDIO_DEVICE_DESC,
                    cur);
}

static void tab_sound(float scale) {
    opt_begin("##sound", scale);
    opt_slider("TOTK_VOLUME", UI_MENU_VOLUME, 0, 100, UI_MENU_VOLUME_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_MUSIC", UI_MENU_VOLUME_MUSIC, 0, 100, UI_MENU_VOLUME_MUSIC_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_SFX", UI_MENU_VOLUME_SFX, 0, 100, UI_MENU_VOLUME_SFX_DESC, 5, "%.0f %%");
    opt_slider("TOTK_VOLUME_VOICE", UI_MENU_VOLUME_VOICE, 0, 100, UI_MENU_VOLUME_VOICE_DESC, 5, "%.0f %%");
    static const UiTextId channels[] = {UI_MENU_CHANNELS_AUTO, UI_MENU_CHANNELS_STEREO, UI_MENU_CHANNELS_51};
    opt_choice("TOTK_AUDIO_CHANNELS", UI_MENU_AUDIO_CHANNELS, channels, 3, UI_MENU_AUDIO_CHANNELS_DESC);
    row_audio_device();
    opt_end();
}

// A confirmation is open (Controls: restart, Advanced: reset): B and Esc close it, not the menu; L / R stay on the page.
static bool g_modal;

// The note under the layout: Automatic with a gamepad connected, the layout it picked ("in use: Xbox"). NULL otherwise.
static const char *pad_layout_note(void) {
    int got = input_pad_layout();
    if (got < 0 || strcmp(cfg_value("TOTK_PAD_LAYOUT"), "auto")) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PAD_LAYOUT_IN_USE),
             menu_text(got == PAD_LAYOUT_XBOX ? UI_MENU_PAD_LAYOUT_XBOX : UI_MENU_PAD_LAYOUT_NINTENDO));
    return note;
}

// The action a key presses, or -1: the walk key is a key of its own, but Shift is B in the default bindings, and a
// walk key that also presses something walks and does that something at the same time. The bindings come from a
// snapshot, and every key of an action is looked at: binds_refresh rebuilds the live table on the polling thread while
// the menu draws, and an action may hold more than the two keys its cells show.
static int key_action(const InputMap *m, int key) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        uint8_t keys[INPUT_BINDING_MAX];
        int n = input_map_keys_of(m, a, keys, INPUT_BINDING_MAX);
        for (int i = 0; i < n; i++)
            if (keys[i] == key) return a;
    }
    return -1;
}

// "also <action>" when the bindings also use the key the setting names, else NULL; note holds the text
static const char *key_taken(const char *setting, char *note, size_t size) {
    const char *cur = cfg_value(setting);
    InputMap m;
    input_map_snapshot(&m);
    for (int k = KEY_A; k < KEY_COUNT; k++) {
        if (!input_key_name(k) || strcasecmp(input_key_name(k), cur)) continue;
        int a = key_action(&m, k);
        if (a < 0 || !input_action_name(a)) return nullptr;
        snprintf(note, size, menu_text(UI_MENU_WALK_KEY_TAKEN), input_action_name(a));
        return note;
    }
    return nullptr;
}

// The walk key as the handful of keys a player is likely to pick. "none" rather than an empty value closes it: an
// unset key falls back to the default in the settings table, the same as a fresh installation. totk.ini takes any name
// input_map.c knows (walks of the keyboard sticks, not of the gamepad). A key the current bindings also use says which
// action it presses.
static void row_walk_key(void) {
    static const char *const keys[] = {"none", "lshift", "lalt", "lctrl", "tab", "capslock"};
    const char *names[sizeof keys / sizeof *keys] = {menu_text(UI_MENU_OFF), "Shift", "Alt", "Ctrl", "Tab", "Caps Lock"};
    static char note[64];
    opt_choice_list("TOTK_WALK_KEY", UI_MENU_WALK_KEY, keys, names, sizeof keys / sizeof *keys, UI_MENU_WALK_KEY_DESC,
                    -1, key_taken("TOTK_WALK_KEY", note, sizeof note));
}

// Quick save's two keys (quicksave.c), F6 and F7 by default as Half-Life has them: any key or mouse button, taken by
// the bindings' capture window (binds_key_row); Delete leaves that one without a key. A key the bindings also use says
// which action it presses: while quick save is on it no longer does.
static void row_quicksave_keys(void) {
    static char note[2][64];
    binds_key_row("TOTK_QUICKSAVE_KEY", UI_MENU_QUICKSAVE_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  key_taken("TOTK_QUICKSAVE_KEY", note[0], sizeof note[0]));
    binds_key_row("TOTK_QUICKLOAD_KEY", UI_MENU_QUICKLOAD_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  key_taken("TOTK_QUICKLOAD_KEY", note[1], sizeof note[1]));
}

// The free camera (freecam.c). Its switch is the patch set of the hook, read at start, so it is off by default and the
// row says "after restart". Then the combo: the trigger and shoulder pairs with a stick click, named as the open pad
// labels its buttons, or none; totk.ini takes any combo of button positions, shown as written. The key is any key or
// mouse button, taken by the bindings' capture window (binds_key_row) as quick save's are; Delete leaves it without
// one. A key the bindings also use says which action it presses. On other game versions the switch and the combo are
// greyed, and while the hook does not run (the switch off, or on but not yet restarted) the combo is greyed; the key
// row, which opt_disable_next does not grey, says why in its note.
static void rows_freecam(void) {
    UiTextId why = rt_game_version != 143 ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    if (rt_game_version != 143) opt_disable_next(UI_MENU_FREECAM_PAD_V143);
    opt_toggle("TOTK_FREECAM_PATCH", UI_MENU_FREECAM, UI_MENU_FREECAM_DESC);
    static const char *const combos[] = {"zl+zr+lstick", "zl+zr+rstick", "l+r+lstick", "l+r+rstick", "none"};
    static const int pads[][3] = {{PAD_ZL, PAD_ZR, PAD_LSTICK}, {PAD_ZL, PAD_ZR, PAD_RSTICK},
                                  {PAD_L, PAD_R, PAD_LSTICK}, {PAD_L, PAD_R, PAD_RSTICK}};
    enum { N = sizeof combos / sizeof *combos };
    static char shown[N - 1][128];
    const char *names[N];
    for (int i = 0; i < N - 1; i++) {
        snprintf(shown[i], sizeof shown[i], "%s + %s + %s", binds_pad_label(pads[i][0]), binds_pad_label(pads[i][1]),
                 binds_pad_label(pads[i][2]));
        names[i] = shown[i];
    }
    names[N - 1] = menu_text(UI_MENU_OFF);
    if (!freecam_available()) opt_disable_next(why);
    opt_choice_list("TOTK_FREECAM_PAD", UI_MENU_FREECAM_PAD, combos, names, N, UI_MENU_FREECAM_PAD_DESC);
    static char note[64];
    binds_key_row("TOTK_FREECAM_KEY", UI_MENU_FREECAM_KEY, UI_MENU_FREECAM_KEY_DESC,
                  freecam_available() ? key_taken("TOTK_FREECAM_KEY", note, sizeof note)
                                      : menu_text(why));
}

// The note under the prompts. The settings name a folder of prompts (input_prompts_folder: the prompts and the pad
// layout, as a layout that puts A on the right button needs the face buttons named the other way round), but the game
// reads its fonts and UI archive once at start (romfs.c overlay_init). While the folder in use differs: when the
// install lacks the one asked for (folders_tick looked), that it is being made in the background, or that it is
// missing (no setup's tools) or could not be made; else why it was left out at start (damaged, a RomFS mod with the
// same files, TOTK_ROMFS_PATCHES), else "prompts change after restart", and only then *restart is set: a restart would
// bring the prompts asked for. NULL when they match.
static const char *prompts_note(bool *restart) {
    *restart = false;
    const char *layout = cfg_value("TOTK_PAD_LAYOUT"), *used = romfs_prompts();
    int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout);
    if (pick == PROMPTS_AUTO) pick = romfs_prompts_pick();
    const char *want = input_prompts_folder(pick, layout);
    if (want == used || (want && used && !strcmp(want, used))) return nullptr;
    // A game resolution of another shape needs a folder of its own for the prompts (<folder>-<w>x<h>, one per shape).
    // The setup writes it for the shapes of the displays it saw and the prompts totk.ini had then; at another shape
    // the shape is the reason, not a damaged install.
    int need = g_folders.missing & (ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS), state = folders_state(need);
    if (state > 0) return menu_text(UI_MENU_PROMPTS_PREPARING);
    if (state < 0) return menu_text(UI_MENU_SHAPE_PREPARE_FAILED);
    if (need & ROMFS_NEED_PROMPTS) return menu_text(UI_MENU_PROMPTS_MISSING);
    if (need) return menu_text(UI_MENU_PROMPTS_OFF_SHAPE);
    // ROMFS_PROMPTS_MISSING and _SHAPE: the folder the start lacked is there now, or the resolution needs another one
    switch (romfs_prompts_off(want)) {
    case ROMFS_PROMPTS_FAILED: return menu_text(UI_MENU_PROMPTS_FAILED);
    case ROMFS_PROMPTS_MODS: return menu_text(UI_MENU_PROMPTS_OFF_MODS);
    case ROMFS_PROMPTS_PATCHES: return menu_text(UI_MENU_PROMPTS_OFF_PATCHES);
    default: *restart = true; return menu_text(UI_MENU_PROMPTS_RESTART);
    }
}

// The confirmation of "Restart now", over the menu; Cancel has the cursor first. Restart writes totk.ini, then closes
// the game as Quit does and starts it again (gfx_window_request_restart). It waits while the game writes a save, and
// the game stays when totk.ini cannot be written, as the new prompts would not come back. From the Cheats tab
// (restart_rebuild) Restart also lets the next start rebuild for cheats whose last rebuild failed (cheats_rebuild_allow).
static bool restart_rebuild;
static void restart_confirm(bool footer, bool profiles) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    const char *id = profiles ? "##profiles" : footer ? "##footer_restart" : "##restart_confirm";
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize))
        return;
    g_modal = true;
    static int player;
    if (profiles) {
        if (ImGui::IsWindowAppearing() || !save_profile_available(player)) player = save_profile_active();
        ImGui::TextColored(ImVec4(0.93f, 0.76f, 0.33f, 1), "%s", menu_text(UI_MENU_SAVE_PROFILE));
        ImGui::Separator();
        char labels[SAVE_PROFILES][128];
        float max_w = 0;
        for (int i = 1; i <= SAVE_PROFILES; i++) {
            if (!save_profile_available(i)) continue;
            char name[64];
            snprintf(name, sizeof name, menu_text(UI_MENU_PLAYER), i);
            if (i == save_profile_active())
                snprintf(labels[i - 1], sizeof labels[i - 1], menu_text(UI_MENU_PRESENT_IN_USE), name);
            else snprintf(labels[i - 1], sizeof labels[i - 1], "%s", name);
            max_w = fmaxf(max_w, ImGui::CalcTextSize(labels[i - 1]).x);
        }
        const ImGuiStyle &style = ImGui::GetStyle();
        float fs = ImGui::GetFontSize();
        float time_x = fmaxf(fs * 14, style.WindowPadding.x + ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                                          max_w + fs * 1.5f);
        for (int i = 1; i <= SAVE_PROFILES; i++) {
            if (!save_profile_available(i)) continue;
            ImGui::RadioButton(labels[i - 1], &player, i);
            uint64_t t;
            ImGui::SameLine(time_x);
            if (save_profile_time(i, &t))
                ImGui::TextDisabled(menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(t / 3600),
                                    (unsigned)(t / 60 % 60));
            else ImGui::TextDisabled("--");
        }
        ImGui::Separator();
        ImGui::PushTextWrapPos(fmaxf(fs * 26, time_x + fs * 7));
    }
    ImGui::TextUnformatted(menu_text(UI_MENU_RESTART_CONFIRM));
    if (profiles) ImGui::PopTextWrapPos();
    bool saving = fs_save_busy() || (profiles && quicksave_saving());
    if (saving || !cfg_last_save_ok())
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s",
                           menu_text(saving ? UI_MENU_RESTART_SAVING : UI_MENU_SAVE_FAILED));
    ImGui::Spacing();
    const char *yes = menu_text(UI_MENU_RESTART_YES), *no = menu_text(UI_MENU_RESET_NO);
    const ImGuiStyle &st = ImGui::GetStyle();
    float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
    bool close = ImGui::Button(no, ImVec2(bw, 0));
    if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    ImGui::BeginDisabled(saving || (profiles && player == save_profile_active()));
    if (ImGui::Button(yes, ImVec2(bw, 0)) && (profiles ? save_profile_select(player) : cfg_save())) {
        if (restart_rebuild) cheats_rebuild_allow();
        gfx_window_request_restart();
    }
    ImGui::EndDisabled();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
        close = true;
    if (close) {
        ImGui::CloseCurrentPopup();
        restart_rebuild = false;
        if (!footer) opt_focus_key(profiles ? "##profiles" : "##restart");   // back on the row it came from
    }
    ImGui::EndPopup();
}

static void rows_gameplay_tweaks(void) {
    opt_group(UI_MENU_GROUP_GAMEPLAY_TWEAKS);
    opt_toggle("TOTK_GAMEPLAY_TWEAKS_ENABLED", UI_MENU_GAMEPLAY_TWEAKS_ENABLED, UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC);
    if (!cfg_bool("TOTK_GAMEPLAY_TWEAKS_ENABLED")) return;

    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_ROTATE", UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE, UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC);
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_C_AXIS", UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS, UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC);
    opt_slider("TOTK_GAMEPLAY_ROTATION_SENSITIVITY", UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_DISTANCE", UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE, UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC);
    opt_slider("TOTK_GAMEPLAY_DISTANCE_SENSITIVITY", UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC, 0.05f, "%.2fx");

    opt_toggle("TOTK_GAMEPLAY_WEAPON_WHEEL", UI_MENU_GAMEPLAY_WEAPON_WHEEL, UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_WEAPON_SENSITIVITY", UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_WHEEL", UI_MENU_GAMEPLAY_ITEM_WHEEL, UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_ITEM_SENSITIVITY", UI_MENU_GAMEPLAY_ITEM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_AD", UI_MENU_GAMEPLAY_ITEM_AD, UI_MENU_GAMEPLAY_ITEM_AD_DESC);

    opt_toggle("TOTK_GAMEPLAY_MAP_ZOOM", UI_MENU_GAMEPLAY_MAP_ZOOM, UI_MENU_GAMEPLAY_MAP_ZOOM_DESC);
    opt_slider("TOTK_GAMEPLAY_MAP_ZOOM_SENSITIVITY", UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC, 0.05f, "%.2fx");
}

static void rows_standard_rumble(void) {
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);
}

#if defined(_WIN32) || defined(__linux__)
static void hd_rumble_opt_text(const char *key, UiTextId *label_id, UiTextId *desc_id, UiTextId *choices_id) {
    *label_id = UI_TEXT_COUNT;
    *desc_id = UI_TEXT_COUNT;
    *choices_id = UI_TEXT_COUNT;
    if (!key) return;
    static const struct { const char *key; UiTextId label, desc, choices; } map[] = {
        {"gain", UI_MENU_HD_OPT_GAIN, UI_MENU_HD_OPT_GAIN_DESC, UI_TEXT_COUNT},
        {"low_boost", UI_MENU_HD_OPT_LOW_BOOST, UI_MENU_HD_OPT_LOW_BOOST_DESC, UI_TEXT_COUNT},
        {"switch_bt_mode", UI_MENU_HD_OPT_SWITCH_BT_MODE, UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC,
         UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES},
        {"dualsense_volume", UI_MENU_HD_OPT_DS_VOLUME, UI_MENU_HD_OPT_DS_VOLUME_DESC, UI_TEXT_COUNT},
        {"xbox_enabled", UI_MENU_HD_OPT_XBOX_ENABLED, UI_MENU_HD_OPT_XBOX_ENABLED_DESC, UI_TEXT_COUNT},
        {"ds4_enabled", UI_MENU_HD_OPT_DS4_ENABLED, UI_MENU_HD_OPT_DS4_ENABLED_DESC, UI_TEXT_COUNT},
        {"usb_no_queue", UI_MENU_HD_OPT_USB_NO_QUEUE, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"envelope_5ms", UI_MENU_HD_OPT_ENVELOPE_5MS, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"frequency_in_packet", UI_MENU_HD_OPT_FREQ_LOW, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"frequency_both_bands", UI_MENU_HD_OPT_FREQ_BOTH, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"bt_crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"dualsense_crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"usb_interval_ms", UI_MENU_HD_OPT_USB_INTERVAL, UI_MENU_HD_OPT_USB_INTERVAL_DESC, UI_TEXT_COUNT},
        {"usb_auto_slow", UI_MENU_HD_OPT_USB_AUTO_SLOW, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"bt_after_input", UI_MENU_HD_OPT_BT_AFTER_INPUT, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_mode", UI_MENU_HD_OPT_XBOX_MODE, UI_TEXT_COUNT, UI_MENU_HD_OPT_XBOX_MODE_CHOICES},
        {"xbox_strength", UI_MENU_HD_OPT_MOTOR_STRENGTH, UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC, UI_TEXT_COUNT},
        {"ds4_strength", UI_MENU_HD_OPT_MOTOR_STRENGTH, UI_MENU_HD_OPT_MOTOR_STRENGTH_DESC, UI_TEXT_COUNT},
        {"xbox_detail", UI_MENU_HD_OPT_XBOX_DETAIL, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_accents", UI_MENU_HD_OPT_XBOX_ACCENTS, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_trigger_mix", UI_MENU_HD_OPT_XBOX_TRIGGER_MIX, UI_TEXT_COUNT, UI_TEXT_COUNT},
    };
    for (const auto &m : map) {
        if (!strcmp(key, m.key)) {
            *label_id = m.label;
            *desc_id = m.desc;
            *choices_id = m.choices;
            return;
        }
    }
}

static const char *hd_rumble_localize_status(const char *raw, char *buf, size_t cap) {
    if (!raw || !*raw) return "";
    if (!strcmp(raw, "HD Rumble is off: using normal rumble")) return menu_text(UI_MENU_HD_STATUS_OFF);
    if (!strcmp(raw, "No controller HD Rumble supports: normal rumble")) return menu_text(UI_MENU_HD_STATUS_NO_PAD);
    if (!strcmp(raw, "renhdrum.dll not found beside exe: normal rumble") ||
        !strcmp(raw, "librenhdrum-linux-x64.so not found beside exe: normal rumble"))
        return menu_text(UI_MENU_HD_STATUS_MISSING_LIB);
    if (!strcmp(raw, "Connected: Pro Controller (Bluetooth), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "Pro Controller", menu_text(UI_MENU_HD_LINK_BT));
        return buf;
    }
    if (!strcmp(raw, "Connected: Pro Controller (USB), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "Pro Controller", menu_text(UI_MENU_HD_LINK_USB));
        return buf;
    }
    if (!strcmp(raw, "Connected: Switch 2 Pro Controller (USB, experimental), HD Rumble"))
        return menu_text(UI_MENU_HD_STATUS_SWITCH2_USB);
    if (!strcmp(raw, "Connected: DualSense (Bluetooth), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "DualSense", menu_text(UI_MENU_HD_LINK_BT));
        return buf;
    }
    if (!strcmp(raw, "Connected: DualSense (USB), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "DualSense", menu_text(UI_MENU_HD_LINK_USB));
        return buf;
    }
    if (!strcmp(raw, "Connected: DualShock 4, HD Rumble (2 motors)")) return menu_text(UI_MENU_HD_STATUS_DS4);
    if (!strcmp(raw, "Connected: Xbox controller, HD Rumble (2 motors)")) return menu_text(UI_MENU_HD_STATUS_XBOX_2M);
    if (!strcmp(raw, "Connected: Xbox One S, HD Rumble (4 motors)")) return menu_text(UI_MENU_HD_STATUS_XBOX_4M);
    if (!strcmp(raw, "Steam Controller: HD Rumble (experimental)")) return menu_text(UI_MENU_HD_STATUS_STEAM);
    return raw;
}

static void hd_rumble_option_row(int idx, int scope_id, uint32_t active_dev, int active_link,
                                 bool master_off, const char *master_note) {
    const RenHdcOption *opt = rh_option_at(idx);
    if (!opt || !opt->key) return;
    int val = opt->def;
    rh_option_get(opt->key, &val);

    UiTextId label_id = UI_TEXT_COUNT, desc_id = UI_TEXT_COUNT, choices_id = UI_TEXT_COUNT;
    hd_rumble_opt_text(opt->key, &label_id, &desc_id, &choices_id);

    bool disabled = master_off;
    const char *dnote = master_off ? master_note : nullptr;
    if (!disabled && active_dev != 0 && (opt->devices & active_dev) != 0 &&
        opt->link != 0 && opt->link != active_link) {
        disabled = true;
        dnote = menu_text(active_link == INPUT_HD_LINK_USB ? UI_MENU_HD_WRONG_LINK_USB : UI_MENU_HD_WRONG_LINK_BT);
    }
    if (!disabled && opt->requires_row >= 0) {
        const RenHdcOption *req = rh_option_at(opt->requires_row);
        int rval = 1;
        if (req && req->key) rh_option_get(req->key, &rval);
        if (rval == 0) {
            disabled = true;
            dnote = menu_text(UI_MENU_HD_REQUIRES_PARENT);
        }
    }

    char vbuf[96] = "";
    const char *choice_ptrs[16] = {};
    int n_choices = 0;
    char choice_buf[256] = "";
    if (opt->kind == 0) {
        snprintf(vbuf, sizeof vbuf, "%s", menu_text(val ? UI_MENU_ON : UI_MENU_OFF));
    } else if (opt->kind == 2 && opt->choices && *opt->choices) {
        const char *choices_src = choices_id < UI_TEXT_COUNT ? menu_text(choices_id) : opt->choices;
        snprintf(choice_buf, sizeof choice_buf, "%s", choices_src);
        for (char *p = choice_buf; *p && n_choices < 16;) {
            choice_ptrs[n_choices++] = p;
            char *bar = strchr(p, '|');
            if (!bar) break;
            *bar = 0;
            p = bar + 1;
        }
        int ci = (val >= 0 && val < n_choices) ? val : 0;
        snprintf(vbuf, sizeof vbuf, "%s", n_choices > 0 ? choice_ptrs[ci] : "");
    } else {
        snprintf(vbuf, sizeof vbuf, "%d %%", val);
    }

    char id[96];
    snprintf(id, sizeof id, "##rh_%d_%s", scope_id, opt->key);
    if (disabled) opt_disable_next_text(dnote ? dnote : menu_text(UI_MENU_OFF));
    bool arrows = (opt->kind != 0);
    bool is_def = (val == opt->def);
    bool held = false;
    const char *label = label_id < UI_TEXT_COUNT ? menu_text(label_id)
                                                 : ((opt->label && *opt->label) ? opt->label : opt->key);
    const char *desc = desc_id < UI_TEXT_COUNT ? menu_text(desc_id)
                                               : ((opt->help && *opt->help) ? opt->help : label);
    int step = opt_value_row(id, label, vbuf, nullptr, desc, arrows, is_def, &held);
    if (step == 0 || disabled) return;

    int nv = val;
    if (opt->kind == 0) {
        nv = val ? 0 : 1;
    } else if (opt->kind == 2 && n_choices > 0) {
        if (step == 2) nv = (val + 1) % n_choices;
        else if (step < 0) nv = val > 0 ? val - 1 : 0;
        else nv = val + 1 < n_choices ? val + 1 : n_choices - 1;
    } else {
        int inc = opt->step > 0 ? opt->step : 1;
        int mult = (held && (opt->max - opt->min) > 40 * inc) ? 10 : 1;
        if (step == 2) nv = val + inc > opt->max ? opt->min : val + inc;
        else nv = val + step * inc * mult;
        if (nv < opt->min) nv = opt->min;
        if (nv > opt->max) nv = opt->max;
    }
    if (nv != val) rh_option_set(opt->key, nv);
}

static bool hd_rumble_opt_supported(const RenHdcOption *o) {
    if (!o || !o->key) return false;
    if (o->flags & (RENHDRUM_OPT_NEEDS_GAME_LAYER | RENHDRUM_OPT_NEEDS_GAME_AUDIO)) return false;
    return true;
}

static void hd_rumble_draw_dualsense_basic(int count, int scope_id, uint32_t active_dev, int active_link,
                                           bool master_off, const char *master_note) {
    int ds_haptics = 1, ds_hd = 1;
    rh_option_get("dualsense_haptics", &ds_haptics);
    rh_option_get("dualsense_hd_haptics", &ds_hd);
    int ds_type = !ds_haptics ? 0 : (!ds_hd ? 1 : 2);
    static const UiTextId type_ids[3] = {
        UI_MENU_HD_TYPE_STANDARD,
        UI_MENU_HD_TYPE_HD,
        UI_MENU_HD_TYPE_HD_PLUS,
    };
    char id[96];
    snprintf(id, sizeof id, "##rh_%d_rumble_type", scope_id);
    if (master_off) opt_disable_next_text(master_note);
    bool held = false;
    int step = opt_value_row(id, menu_text(UI_MENU_HD_RUMBLE_TYPE), menu_text(type_ids[ds_type]), nullptr,
                             menu_text(UI_MENU_HD_RUMBLE_TYPE_DESC), true, ds_type == 2, &held);
    if (step != 0 && !master_off) {
        int nt = ds_type;
        if (step == 2) nt = (ds_type + 1) % 3;
        else if (step < 0) nt = ds_type > 0 ? ds_type - 1 : 0;
        else nt = ds_type < 2 ? ds_type + 1 : 2;
        if (nt != ds_type) {
            if (nt == 0) {
                rh_option_set("dualsense_hd_haptics", 0);
                rh_option_set("dualsense_haptics", 0);
            } else if (nt == 1) {
                rh_option_set("dualsense_hd_haptics", 0);
                rh_option_set("dualsense_haptics", 1);
            } else {
                rh_option_set("dualsense_hd_haptics", 1);
                rh_option_set("dualsense_haptics", 1);
            }
            ds_type = nt;
        }
    }

    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o)) continue;
        if (!strcmp(o->key, "enable_hd_rumble") || !strcmp(o->key, "dualsense_haptics") ||
            !strcmp(o->key, "dualsense_hd_haptics") || !strcmp(o->key, "dualsense_volume"))
            continue;
        if (o->tier != 0 || (o->devices & INPUT_HD_DEV_DUALSENSE) == 0) continue;
        if (active_dev == INPUT_HD_DEV_DUALSENSE && o->link != 0 && o->link != active_link) continue;
        hd_rumble_option_row(i, scope_id, active_dev, active_link, master_off, master_note);
    }
}

static void hd_rumble_draw_dev_basic(int opt_n, uint32_t dev, int scope_id, uint32_t active_dev, int active_link,
                                     bool master_off, const char *master_note) {
    if (dev == INPUT_HD_DEV_STEAM) {
        opt_text(UI_MENU_HD_STEAM_GRIPS, false);
        opt_text(UI_MENU_HD_STEAM_GRIPS_DESC, false);
    } else if (dev == INPUT_HD_DEV_DUALSENSE) {
        hd_rumble_draw_dualsense_basic(opt_n, scope_id, active_dev, active_link, master_off, master_note);
    } else {
        for (int i = 0; i < opt_n; i++) {
            const RenHdcOption *o = rh_option_at(i);
            if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
            if (o->tier != 0 || (o->devices & dev) == 0) continue;
            if (dev == active_dev && o->link != 0 && o->link != active_link) continue;
            hd_rumble_option_row(i, scope_id, active_dev, active_link, master_off, master_note);
        }
    }
}

static bool hd_rumble_has_rows(int count, int tier, uint32_t dev_mask, int link_filter, int exact_dev) {
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
        if (o->tier != tier) continue;
        if (exact_dev ? (o->devices != dev_mask) : ((o->devices & dev_mask) == 0)) continue;
        if (link_filter > 0 && o->link != link_filter) continue;
        return true;
    }
    return false;
}

static void hd_rumble_draw_group(int count, int tier, int scope_id, uint32_t dev_mask, int link_filter,
                                 bool exact_dev, uint32_t active_dev, int active_link,
                                 bool master_off, const char *master_note) {
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
        if (o->tier != tier) continue;
        if (exact_dev ? (o->devices != dev_mask) : ((o->devices & dev_mask) == 0)) continue;
        if (link_filter >= 0 && o->link != link_filter && !(link_filter == 0 && o->link == 0)) continue;
        if (link_filter > 0 && o->link != link_filter) continue;
        if (link_filter == 0 && active_dev != 0 && o->link != 0 && o->link != active_link) continue;
        hd_rumble_option_row(i, scope_id, active_dev, active_link, master_off, master_note);
    }
}

static bool hd_rumble_is_recommended(int count, bool master_on) {
    if (!master_on) return false;
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!o || !o->key) continue;
        int val = o->def;
        rh_option_get(o->key, &val);
        if (val != o->def) return false;
    }
    return true;
}

static void hd_rumble_draw_dev_advanced(int opt_n, uint32_t dev, uint32_t active_dev, int active_link,
                                        bool master_off, const char *master_note) {
    if (dev == INPUT_HD_DEV_SWITCH) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_SWITCH, INPUT_HD_LINK_USB, 1)) {
            opt_group(UI_MENU_HD_FAM_SWITCH_USB);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_SWITCH, INPUT_HD_LINK_USB, true, active_dev, active_link,
                                 master_off, master_note);
        }
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_SWITCH, INPUT_HD_LINK_BT, 1)) {
            opt_group(UI_MENU_HD_FAM_SWITCH_BT);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_SWITCH, INPUT_HD_LINK_BT, true, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_DUALSENSE) {
        int ds_haptics = 1;
        rh_option_get("dualsense_haptics", &ds_haptics);
        int vol_idx = -1;
        for (int i = 0; i < opt_n; i++) {
            const RenHdcOption *o = rh_option_at(i);
            if (o && o->key && !strcmp(o->key, "dualsense_volume") && hd_rumble_opt_supported(o)) {
                vol_idx = i;
                break;
            }
        }
        bool has_vol = (vol_idx >= 0 && ds_haptics != 0);
        if (has_vol || hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_DUALSENSE, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_DUALSENSE);
            if (has_vol) {
                hd_rumble_option_row(vol_idx, 3, active_dev, active_link, master_off, master_note);
            }
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_DUALSENSE, -1, true, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_XBOX) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_XBOX, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_XBOX);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_XBOX, -1, true, active_dev, active_link,
                                 master_off, master_note);
        }
    }
}

static void rows_hd_rumble(float scale) {
    bool dll_ok = input_hd_available() != 0;
    int opt_n = dll_ok ? rh_option_count() : 0;
    dll_ok = (dll_ok && opt_n > 0);
    const char *hd_status_raw = input_hd_status();
    char hd_status_loc[192];
    const char *hd_status = hd_rumble_localize_status(hd_status_raw, hd_status_loc, sizeof hd_status_loc);
    bool master_on = dll_ok && cfg_bool("TOTK_HD_RUMBLE") != 0;
    const char *master_note = menu_text(UI_MENU_OFF);

    if (!dll_ok) opt_disable_next_text(hd_status);
    if (opt_toggle("TOTK_HD_RUMBLE", UI_MENU_HD_RUMBLE, UI_MENU_HD_RUMBLE_DESC)) {
        input_hd_set_enabled(cfg_bool("TOTK_HD_RUMBLE"));
        opt_focus_key("TOTK_HD_RUMBLE");
    }
    if (opt_button("##hd_test_rumble", UI_MENU_HD_TEST, UI_MENU_HD_TEST_DESC)) {
        input_hd_test_rumble();
    }

    if (!master_on) {
        rows_standard_rumble();
        opt_text_str(hd_status, false);
        return;
    }

    uint32_t active_dev = 0;
    int active_link = INPUT_HD_LINK_NONE;
    char pad_name[128] = "";
    input_hd_pad_info(&active_dev, &active_link, pad_name, sizeof pad_name);
    uint32_t connected_devs = input_hd_connected_devs() | active_dev;

    // RenHDrum's global Intensity & Lift weak rumble sliders act as the primary strength/lift controls at the top.
    if (hd_rumble_has_rows(opt_n, 1, 15, -1, 1)) {
        hd_rumble_draw_group(opt_n, 1, 0, 15, -1, true, active_dev, active_link, false, master_note);
    }

    char status_buf[192];
    if (active_dev != 0 && !input_hd_active() &&
        !strcmp(hd_status_raw, "No controller HD Rumble supports: normal rumble")) {
        snprintf(status_buf, sizeof status_buf, menu_text(UI_MENU_HD_STATUS_CONNECTED_STD),
                 pad_name[0] ? pad_name : "Controller",
                 menu_text(active_link == INPUT_HD_LINK_BT ? UI_MENU_HD_LINK_BT : UI_MENU_HD_LINK_USB));
        hd_status = status_buf;
    }
    opt_text_str(hd_status, false);
    opt_text(UI_MENU_HD_CREDIT, false);

    if (active_dev != 0) {
        char card_hdr[192];
        snprintf(card_hdr, sizeof card_hdr, "%s (%s)", pad_name[0] ? pad_name : "Controller",
                 menu_text(active_link == INPUT_HD_LINK_BT ? UI_MENU_HD_LINK_BT : UI_MENU_HD_LINK_USB));
        opt_group_text(card_hdr);
        hd_rumble_draw_dev_basic(opt_n, active_dev, 1, active_dev, active_link, false, master_note);
    } else {
        opt_text(UI_MENU_HD_NO_CONTROLLER, false);
    }

    ImGui::Dummy(ImVec2(0, 4 * scale));
    const ImGuiStyle &st = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_Header, st.Colors[ImGuiCol_Button]);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, st.Colors[ImGuiCol_ButtonHovered]);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, st.Colors[ImGuiCol_ButtonActive]);

    if (ImGui::CollapsingHeader(menu_text(UI_MENU_HD_ADVANCED))) {
        bool rec = hd_rumble_is_recommended(opt_n, true);
        if (opt_button("##hd_reset", UI_MENU_HD_RESET, UI_MENU_HD_RESET_DESC,
                       menu_text(rec ? UI_MENU_HD_RECOMMENDED : UI_MENU_HD_CUSTOM))) {
            rh_option_reset();
            cfg_set("TOTK_HD_RUMBLE", "1");
            opt_save_soon();
        }
        static const uint32_t adv_devs[] = {INPUT_HD_DEV_SWITCH, INPUT_HD_DEV_DUALSENSE, INPUT_HD_DEV_XBOX};
        if (active_dev != 0 && active_dev != INPUT_HD_DEV_STEAM) {
            hd_rumble_draw_dev_advanced(opt_n, active_dev, active_dev, active_link, false, master_note);
        }
        for (uint32_t d : adv_devs) {
            if (d == active_dev || (connected_devs & d) == 0) continue;
            hd_rumble_draw_dev_advanced(opt_n, d, 0, INPUT_HD_LINK_NONE, false, master_note);
        }
    }

    if (ImGui::CollapsingHeader(menu_text(UI_MENU_HD_OTHER))) {
        static const struct { uint32_t dev; UiTextId title; } families[] = {
            {INPUT_HD_DEV_SWITCH, UI_MENU_HD_FAM_SWITCH},
            {INPUT_HD_DEV_DUALSENSE, UI_MENU_HD_FAM_DUALSENSE},
            {INPUT_HD_DEV_XBOX, UI_MENU_HD_FAM_XBOX},
            {INPUT_HD_DEV_STEAM, UI_MENU_HD_FAM_STEAM},
        };
        for (int pass = 0; pass < 2; pass++) {
            for (const auto &f : families) {
                if (f.dev == active_dev) continue;
                bool is_conn = (connected_devs & f.dev) != 0;
                if ((pass == 0) != is_conn) continue;
                if (f.dev != INPUT_HD_DEV_STEAM && !hd_rumble_has_rows(opt_n, 0, f.dev, -1, 0)) continue;
                opt_group(f.title);
                hd_rumble_draw_dev_basic(opt_n, f.dev, 2, 0, INPUT_HD_LINK_NONE, false, master_note);
            }
        }
    }

    ImGui::PopStyleColor(3);
}
#else
static void rows_hd_rumble(float) { rows_standard_rumble(); }
#endif

static void row_overlay_pad() {
    static const char *const values[] = {"default", "none"};
    const char *names[] = {menu_text(UI_MENU_PERF_OVERLAY_PAD_DEFAULT), menu_text(UI_MENU_OFF)};
    // Use the runtime setting interpretation; mixed case and unknown values still have an effective choice.
    int cur = cfg_perf_overlay_pad_enabled() ? 0 : 1;
    opt_choice_list("TOTK_PERF_OVERLAY_PAD", UI_MENU_PERF_OVERLAY_PAD, values, names, 2,
                    UI_MENU_PERF_OVERLAY_PAD_DESC, cur);
}
static void tab_controls(float scale) {
    opt_begin("##controls", scale);
    static const UiTextId layout[] = {UI_MENU_PAD_LAYOUT_AUTO, UI_MENU_PAD_LAYOUT_NINTENDO, UI_MENU_PAD_LAYOUT_XBOX};
    opt_choice("TOTK_PAD_LAYOUT", UI_MENU_PAD_LAYOUT, layout, 3, UI_MENU_PAD_LAYOUT_DESC, pad_layout_note());
    row_overlay_pad();
    static const UiTextId prompts[] = {UI_MENU_PROMPTS_NINTENDO, UI_MENU_PROMPTS_XBOX, UI_MENU_PROMPTS_PLAYSTATION,
                                       UI_MENU_PROMPTS_PC, UI_MENU_PROMPTS_AUTO, UI_MENU_PROMPTS_LIVE};
    bool restart;
    const char *note = prompts_note(&restart);
    opt_choice("TOTK_PROMPTS", UI_MENU_PROMPTS, prompts, input_prompts_live_ok() ? 6 : 5, UI_MENU_PROMPTS_DESC, note);
    folders_retry("##prompts_prepare", ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS);
    bool ask = restart && opt_button("##restart", UI_MENU_RESTART, UI_MENU_RESTART_DESC);
    opt_toggle("TOTK_MOTION", UI_MENU_MOTION, UI_MENU_MOTION_DESC);
    opt_toggle("TOTK_GYRO_CALIBRATION", UI_MENU_GYRO_CALIBRATION, UI_MENU_GYRO_CALIBRATION_DESC);
    if (input_gyro_calibration_enabled()) {
        // The row exists only while the switch is on: with the bias not applied there is nothing to calibrate and no
        // state to show.
        char pad[128] = "";
        int st = input_motion_calib_state(pad, sizeof pad);
        char status[192] = "";
        if (st == MOTION_CALIB_COLLECTING)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_WAIT));
        else if (st == MOTION_CALIB_DONE)
            snprintf(status, sizeof status, menu_text(UI_MENU_GYRO_CALIBRATED), pad);
        else if (st == MOTION_CALIB_FAILED)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_FAILED));
        else if (st == MOTION_CALIB_MOVED)
            snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_MOVED));
        if (opt_button("##gyro_calib", UI_MENU_GYRO_CALIBRATE, UI_MENU_GYRO_CALIBRATE_DESC, status))
            input_motion_calibrate();
    }
    opt_toggle("TOTK_GYRO_AUTO_BIAS", UI_MENU_GYRO_AUTO_BIAS, UI_MENU_GYRO_AUTO_BIAS_DESC);
    static const UiTextId mouse_modes[] = {UI_MENU_MOUSE_STICK, UI_MENU_MOUSE_DIRECT};
    opt_choice("TOTK_MOUSE_MODE", UI_MENU_MOUSE_MODE, mouse_modes, 2, UI_MENU_MOUSE_MODE_DESC);
    opt_slider("TOTK_MOUSE_SENS", UI_MENU_MOUSE_SENS, 0, 10, UI_MENU_MOUSE_SENS_DESC, 0.1f, "%.1f");
    opt_toggle("TOTK_MENU_CURSOR", UI_MENU_MENU_CURSOR, UI_MENU_MENU_CURSOR_DESC);
    opt_toggle("TOTK_MAP_CLICK", UI_MENU_MAP_CLICK, UI_MENU_MAP_CLICK_DESC);
    opt_toggle("TOTK_DIALOGUE_CLICK", UI_MENU_DIALOGUE_CLICK, UI_MENU_DIALOGUE_CLICK_DESC);
    opt_toggle("TOTK_POINTER_IMAGE", UI_MENU_POINTER_IMAGE, UI_MENU_POINTER_IMAGE_DESC);
    opt_toggle("TOTK_QUICKSAVE", UI_MENU_QUICKSAVE, UI_MENU_QUICKSAVE_DESC);
    row_quicksave_keys();
    if (rt_game_version != 143) opt_disable_next(UI_MENU_FREECAM_PAD_V143);   // the patch set is 1.4.3's only
    opt_toggle("TOTK_EXIT_BUTTONS", UI_MENU_EXIT_BUTTONS, UI_MENU_EXIT_BUTTONS_DESC);
    opt_toggle("TOTK_TOGGLE_ZL", UI_MENU_TOGGLE_ZL, UI_MENU_TOGGLE_ZL_DESC);
    row_walk_key();
    opt_slider("TOTK_WALK_SCALE", UI_MENU_WALK_SCALE, 0.2f, 0.9f, UI_MENU_WALK_SCALE_DESC, 0.01f, "%.2f");
    rows_freecam();
    opt_group(UI_MENU_GROUP_HD_RUMBLE);
    rows_hd_rumble(scale);
    rows_gameplay_tweaks();
    // Analog sticks: one dead zone row per stick, falling back to TOTK_STICK_DEADZONE (both sticks) while unset. With
    // a gamepad connected each row shows its stick's deflection now, before the dead zone: a drifting stick's resting
    // value, to set it above.
    opt_group(UI_MENU_GROUP_STICKS);
    double now[2];
    bool pad = input_pad_stick_percent(now) != 0;
    char stick_note[2][64];
    for (int s = 0; s < 2; s++)
        snprintf(stick_note[s], sizeof stick_note[s], menu_text(UI_MENU_STICK_DEADZONE_NOW), now[s]);
    opt_slider("TOTK_LSTICK_DEADZONE", UI_MENU_LSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[0] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_RSTICK_DEADZONE", UI_MENU_RSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[1] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_STICK_SENS", UI_MENU_STICK_SENS, 0.1f, 3, UI_MENU_STICK_SENS_DESC, 0.05f, "%.2f");
    binds_rows(scale);
    opt_end();
    binds_after_page();
    if (ask) ImGui::OpenPopup("##restart_confirm");   // at the level BeginPopupModal looks it up
    restart_confirm();
}

// ---- Advanced: the testing and troubleshooting keys, the bug report helpers and the reset of every setting

// A thread count with no fixed default: Automatic (unset), then the common counts.
static void row_threads(const char *key, UiTextId label, UiTextId desc) {
    static const char *const vals[] = {"", "1", "2", "4", "6", "8", "12", "16", "24", "32", "48", "64"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_AUTO);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    opt_choice_list(key, label, vals, names, N, desc);
}

// The chunked replay's recording threads: Off, then the counts; the note under the value is what this run uses, which
// a change replaces only after a restart.
static void row_replay_workers(void) {
    static const char *const vals[] = {"0", "2", "3", "4", "6", "8", "12", "16"};
    enum { N = sizeof vals / sizeof *vals };
    const char *names[N];
    names[0] = menu_text(UI_MENU_OFF);
    for (int i = 1; i < N; i++) names[i] = vals[i];
    static char now[64];
    char n[16];
    int w = vk_exec_replay_workers();
    snprintf(n, sizeof n, "%d", w);
    if (w >= 0) snprintf(now, sizeof now, menu_text(UI_MENU_REPLAY_WORKERS_NOW), w ? n : menu_text(UI_MENU_OFF));
    opt_choice_list("TOTK_REPLAY_WORKERS", UI_MENU_REPLAY_WORKERS, vals, names, N, UI_MENU_REPLAY_WORKERS_DESC, -1,
                    w >= 0 ? now : nullptr);
}

// A free-text key shown as Off (unset) / On (value set): On writes on_value, any set value reads as On.
static void row_set_or_not(const char *key, UiTextId label, UiTextId desc, const char *on_value) {
    const char *vals[] = {"", on_value}, *names[] = {menu_text(UI_MENU_OFF), menu_text(UI_MENU_ON)};
    opt_choice_list(key, label, vals, names, 2, desc, *cfg_value(key) ? 1 : 0);
}

static bool validation_layer_present(void) {
    static int have = -1;
    if (have < 0) {
        uint32_t n = 0;
        vkEnumerateInstanceLayerProperties(&n, nullptr);
        VkLayerProperties *l = (VkLayerProperties *)calloc(n ? n : 1, sizeof *l);
        if (l && vkEnumerateInstanceLayerProperties(&n, l) >= 0)
            for (uint32_t i = 0; i < n && have <= 0; i++) have = !strcmp(l[i].layerName, "VK_LAYER_KHRONOS_validation");
        free(l);
        if (have < 0) have = 0;
    }
    return have != 0;
}

// Every setting the menu shows back to its default (the environment's keys stay), written to totk.ini.
static void reset_all(void) {
    const char *keys[256 + ACTION_COUNT];   // room for cfg.c metas and the Controls tab's bindings
    char bindings[ACTION_COUNT][BINDS_KEY_LEN];
    const char *bind_keys[ACTION_COUNT];
    int n = 0;
    for (const CfgMeta *m; n < 256 && (m = cfg_meta_at(n)); n++) keys[n] = m->key;
    if (cfg_meta_at(n)) rt_log("menu: reset covers the first %d settings only; raise keys[] in reset_all", n);
    binds_setting_keys(bindings, bind_keys);
    for (int a = 0; a < ACTION_COUNT; a++) keys[n++] = bind_keys[a];
    int done = cfg_reset(keys, n);
    opt_save_soon();
    rt_log("menu: reset %d settings to their defaults", done);
}

// A button's result shown in its value for a few seconds: 1 done (done_text), -1 failed.
struct ActionNote { uint64_t until; int result; };

static const char *action_value(const ActionNote &a, UiTextId done_text) {
    if (!a.result || plat_now_ns() > a.until) return "";
    return menu_text(a.result > 0 ? done_text : UI_MENU_ACTION_FAILED);
}

static void action_done(ActionNote &a, bool ok) { a = {plat_now_ns() + 3000000000ull, ok ? 1 : -1}; }

static void tab_advanced(float scale) {
    static ActionNote copy_note, log_note;
    opt_begin("##advanced", scale);
    opt_text(UI_MENU_ADV_WARNING, true);

    opt_group(UI_MENU_GROUP_SCHED);
    static const UiTextId preempt[] = {UI_MENU_PREEMPT_OFF, UI_MENU_PREEMPT_ON, UI_MENU_PREEMPT_INHERIT};   // 0|1|2
    opt_choice("TOTK_ASYNC_PREEMPT", UI_MENU_ASYNC_PREEMPT, preempt, 3, UI_MENU_ASYNC_PREEMPT_DESC);
    opt_toggle("TOTK_HOST_CHECKPOINT", UI_MENU_HOST_CHECKPOINT, UI_MENU_HOST_CHECKPOINT_DESC);
    opt_toggle("TOTK_SYNC_AHEAD", UI_MENU_SYNC_AHEAD, UI_MENU_SYNC_AHEAD_DESC);
    opt_toggle("TOTK_REPLAY_ASYNC", UI_MENU_REPLAY_ASYNC, UI_MENU_REPLAY_ASYNC_DESC);
    row_replay_workers();
    opt_toggle("TOTK_TIMER_1MS", UI_MENU_TIMER_1MS, UI_MENU_TIMER_1MS_DESC);

    opt_group(UI_MENU_GROUP_SHADERS);
    static const UiTextId wait[] = {UI_MENU_PIPE_WAIT_DEFAULT, UI_MENU_PIPE_WAIT_DRAW};
    opt_choice("TOTK_PIPE_WAIT", UI_MENU_PIPE_WAIT, wait, 2, UI_MENU_PIPE_WAIT_DESC);
    static const UiTextId skip[] = {UI_MENU_PIPE_SKIP_STRICT, UI_MENU_PIPE_SKIP_ANY, UI_MENU_PIPE_SKIP_FULLSCREEN};
    opt_choice("TOTK_PIPE_SKIP", UI_MENU_PIPE_SKIP, skip, 3, UI_MENU_PIPE_SKIP_DESC);
    opt_toggle("TOTK_LIB_PREBUILD", UI_MENU_LIB_PREBUILD, UI_MENU_LIB_PREBUILD_DESC);
    row_threads("TOTK_LIB_PREBUILD_THREADS", UI_MENU_LIB_PREBUILD_THREADS, UI_MENU_LIB_PREBUILD_THREADS_DESC);
    opt_toggle("TOTK_PIPE_PREBUILD", UI_MENU_PIPE_PREBUILD, UI_MENU_PIPE_PREBUILD_DESC);
    row_threads("TOTK_PREWARM_XLATE", UI_MENU_PREWARM_XLATE, UI_MENU_PREWARM_XLATE_DESC);
    opt_toggle("TOTK_GPL", UI_MENU_GPL, UI_MENU_GPL_DESC);

    opt_group(UI_MENU_GROUP_TEXMEM);
    static const UiTextId astc[] = {UI_MENU_ASTC_AUTO, UI_MENU_ASTC_GPU, UI_MENU_ASTC_NATIVE, UI_MENU_ASTC_CPU};
    opt_choice("TOTK_ASTC", UI_MENU_ASTC, astc, 4, UI_MENU_ASTC_DESC);
    static const UiTextId mem[] = {UI_MENU_MEMORY_AUTO, UI_MENU_MEMORY_IMPORT, UI_MENU_MEMORY_MIRROR,
                                   UI_MENU_MEMORY_VERIFY};
    opt_choice("TOTK_MEMORY", UI_MENU_MEMORY, mem, 4, UI_MENU_MEMORY_DESC);
    opt_toggle("TOTK_TEX_ALIAS", UI_MENU_TEX_ALIAS, UI_MENU_TEX_ALIAS_DESC);
    opt_slider("TOTK_TEX_VRAM_PRESSURE", UI_MENU_TEX_VRAM_PRESSURE, 0, 100, UI_MENU_TEX_VRAM_PRESSURE_DESC, 1, "%.0f%%");
    static const UiTextId astc_bc[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_ASTC_BC", UI_MENU_ASTC_BC, astc_bc, 3, UI_MENU_ASTC_BC_DESC);

    opt_group(UI_MENU_GROUP_FIXES);
    opt_toggle("TOTK_LOD_GUARD", UI_MENU_LOD_GUARD, UI_MENU_LOD_GUARD_DESC);
    opt_toggle("TOTK_FIX_C0", UI_MENU_FIX_C0, UI_MENU_FIX_C0_DESC);
    opt_toggle("TOTK_FIX_ZERO", UI_MENU_FIX_ZERO, UI_MENU_FIX_ZERO_DESC);
    opt_toggle("TOTK_BIND_SKIP", UI_MENU_BIND_SKIP, UI_MENU_BIND_SKIP_DESC);
    opt_toggle("TOTK_SHADER_MEMO", UI_MENU_SHADER_MEMO, UI_MENU_SHADER_MEMO_DESC);
    opt_toggle("TOTK_PIPE_MEMO", UI_MENU_PIPE_MEMO, UI_MENU_PIPE_MEMO_DESC);
    opt_toggle("TOTK_TEX_MEMO", UI_MENU_TEX_MEMO, UI_MENU_TEX_MEMO_DESC);
    opt_toggle("TOTK_DESC_TEMPLATE", UI_MENU_DESC_TEMPLATE, UI_MENU_DESC_TEMPLATE_DESC);
    opt_toggle("TOTK_PUSH_SKIP", UI_MENU_PUSH_SKIP, UI_MENU_PUSH_SKIP_DESC);
    opt_slider("TOTK_SPLIT_DRAWS", UI_MENU_SPLIT_DRAWS, 0, 1000, UI_MENU_SPLIT_DRAWS_DESC, 8, "%.0f");

    opt_group(UI_MENU_GROUP_VULKAN);
    if (!validation_layer_present() && !cfg_bool("TOTK_VK_VALIDATION")) opt_disable_next(UI_MENU_VK_VALIDATION_MISSING);
    opt_toggle("TOTK_VK_VALIDATION", UI_MENU_VK_VALIDATION, UI_MENU_VK_VALIDATION_DESC);
    static const UiTextId dyn[] = {UI_MENU_AUTO, UI_MENU_OFF, UI_MENU_ON};   // unset, 0, 1
    opt_choice("TOTK_VK_DYN_VERTEX", UI_MENU_VK_DYN_VERTEX, dyn, 3, UI_MENU_VK_DYN_VERTEX_DESC);
    opt_choice("TOTK_VK_DYN_A2C", UI_MENU_VK_DYN_A2C, dyn, 3, UI_MENU_VK_DYN_A2C_DESC);
    opt_toggle("TOTK_VK_SUBGROUP_PIN", UI_MENU_VK_SUBGROUP_PIN, UI_MENU_VK_SUBGROUP_PIN_DESC);

    opt_group(UI_MENU_GROUP_DIAG);
    row_set_or_not("TOTK_TRACE", UI_MENU_TRACE, UI_MENU_TRACE_DESC, "perf");
    opt_toggle("TOTK_FLIGHT", UI_MENU_FLIGHT, UI_MENU_FLIGHT_DESC);
    opt_slider("TOTK_FLIGHT_SPIKE_MS", UI_MENU_FLIGHT_SPIKE_MS, 20, 1000, UI_MENU_FLIGHT_SPIKE_MS_DESC, 10, "%.0f");
    opt_choice("TOTK_PASS_CRUMBS", UI_MENU_PASS_CRUMBS, dyn, 3, UI_MENU_PASS_CRUMBS_DESC);   // vk_crumbs.c pass marks
    static char rec_path[600];   // the recording goes beside the log
    if (!rec_path[0]) {
        char dir[512];
        snprintf(rec_path, sizeof rec_path, "%s/input-record.txt", sysinfo_log_folder(dir, sizeof dir) ? dir : ".");
    }
    row_set_or_not("TOTK_INPUT_RECORD", UI_MENU_INPUT_RECORD, UI_MENU_INPUT_RECORD_DESC, rec_path);
    if (opt_button("##open_log", UI_MENU_OPEN_LOG, UI_MENU_OPEN_LOG_DESC, action_value(log_note, UI_MENU_OPEN_LOG))) {
        char dir[512];
        bool ok = sysinfo_log_folder(dir, sizeof dir) && plat_open_folder(dir);
        if (!ok) action_done(log_note, false);   // success shows as the opened folder
    }
    if (opt_button("##copy_info", UI_MENU_COPY_INFO, UI_MENU_COPY_INFO_DESC,
                   action_value(copy_note, UI_MENU_COPY_INFO_DONE))) {
        static char text[16384];
        action_done(copy_note, sysinfo_text(text, sizeof text) > 0 && plat_clipboard_set(text));
    }
    bool ask = opt_button("##reset", UI_MENU_RESET, UI_MENU_RESET_DESC);
    opt_end();
    if (ask) ImGui::OpenPopup("##reset_confirm");   // at the level BeginPopupModal looks it up

    // the confirmation, over the menu; Cancel has the cursor first
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##reset_confirm", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        g_modal = true;
        ImGui::TextUnformatted(menu_text(UI_MENU_RESET_CONFIRM));
        ImGui::Spacing();
        const char *yes = menu_text(UI_MENU_RESET_YES), *no = menu_text(UI_MENU_RESET_NO);
        const ImGuiStyle &st = ImGui::GetStyle();
        float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
        bool close = false;
        if (ImGui::Button(no, ImVec2(bw, 0))) close = true;
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(yes, ImVec2(bw, 0))) {
            reset_all();
            close = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) {
            ImGui::CloseCurrentPopup();
            opt_focus_key("##reset");   // back on the row it came from
        }
        ImGui::EndPopup();
    }
}

static const UiTextId kTabNames[TAB_COUNT] = {UI_MENU_TAB_SCREEN,   UI_MENU_TAB_GAME,   UI_MENU_TAB_SOUND,
                                              UI_MENU_TAB_CONTROLS, UI_MENU_TAB_AMIIBO, UI_MENU_TAB_ADVANCED,
                                              UI_MENU_TAB_MODS,     UI_MENU_TAB_CHEATS};
static int g_tab;               // the tab shown
static int g_tab_request = -1;  // select this tab at the next layout; -1 none
static int g_focus_page = -1;   // this tab's first row takes the cursor once it is shown; -1 none

// A row of another tab: that tab opens with the row under the cursor.
static void go_to(int tab, const char *key) {
    g_tab_request = tab;
    opt_focus_key(key);
}

// ---- Mods: the mods folder (mods.c) with switches and the load order, then the port's own patches. The folder was
// read at start; the rows change the order and switches for the next start.
static void mods_builtin_rows(void) {
    opt_group(UI_MENU_MODS_BUILTIN);
    char fps[64], res[64];
    const char *lim = cfg_value("TOTK_FPS_LIMIT");
    if (!strcmp(lim, "display")) snprintf(fps, sizeof fps, "%s", menu_text(UI_MENU_FPS_DISPLAY));
    else snprintf(fps, sizeof fps, "%s FPS", lim);
    if (opt_button("##mods_fps60", UI_MENU_MODS_FPS60, UI_MENU_MODS_FPS60_DESC, fps)) go_to(TAB_GAME, "TOTK_FPS_LIMIT");
    int w = 0, h = 0;
    sscanf(cfg_value("TOTK_OUTPUT_RES"), "%dx%d", &w, &h);
    snprintf(res, sizeof res, "%d × %d", w, h);   // U+00D7, as row_output_res shows it
    if (opt_button("##mods_res", UI_MENU_MODS_RES, UI_MENU_MODS_RES_DESC, res)) go_to(TAB_SCREEN, "TOTK_OUTPUT_RES");
    opt_toggle("TOTK_REALTIME", UI_MENU_REALTIME, UI_MENU_REALTIME_DESC);
    opt_toggle("TOTK_CLOTH_REALTIME", UI_MENU_CLOTH_REALTIME, UI_MENU_CLOTH_REALTIME_DESC);
    opt_toggle("TOTK_HIGHFPS_FIX", UI_MENU_HIGHFPS_FIX, UI_MENU_HIGHFPS_FIX_DESC);
    opt_toggle("TOTK_CLIMB_FIX", UI_MENU_CLIMB_FIX, UI_MENU_CLIMB_FIX_DESC);
    opt_button("##mods_quickmenu", UI_MENU_MODS_QUICKMENU, UI_MENU_MODS_QUICKMENU_DESC,
               menu_text(romfs_patches_loaded() ? UI_MENU_ON : UI_MENU_OFF));
}

static void tab_mods(float scale) {
    opt_begin("##mods", scale);
    opt_group(UI_MENU_MODS_INSTALLED);
    int n = mods_count();
    if (!n) opt_text(UI_MENU_MODS_NONE);
    const char *after = mods_changed() ? menu_text(UI_MENU_AFTER_RESTART) : nullptr;
    for (int i = 0; i < n; i++) {
        const ModInfo *m = mods_at(i);
        char id[32], desc[4096];
        snprintf(id, sizeof id, "##mod%d", i);
        char over[2048] = "", other[512] = "";
        // what it won or lost to another mod, files, data and code alike (the conflict table, as at start)
        static const UiTextId lost[MOD_PARTS] = {UI_MENU_MODS_OVERRIDDEN, UI_MENU_MODS_DATA_OVERRIDDEN,
                                                 UI_MENU_MODS_CODE_OVERRIDDEN},
                              won[MOD_PARTS] = {UI_MENU_MODS_OVERRIDES_FILES, UI_MENU_MODS_OVERRIDES_DATA,
                                                UI_MENU_MODS_OVERRIDES_CODE};
        for (int c = 0; c < mods_conflict_count(); c++) {
            const ModConflict *e = mods_conflict_at(c);
            bool lose = e->loser == m->id;
            if (!lose && e->winner != m->id) continue;
            const ModInfo *them = mods_by_id(lose ? e->winner : e->loser);
            if (!them) continue;
            size_t at = strlen(over);
            if (at) at += (size_t)snprintf(over + at, sizeof over - at, "\n\n");
            if (at < sizeof over)
                snprintf(over + at, sizeof over - at, menu_text(lose ? lost[e->part] : won[e->part]), e->count,
                         them->name);
        }
        if (m->other_version) snprintf(other, sizeof other, menu_text(UI_MENU_MODS_OTHER_VERSION), m->other_version);
        char cheat[256] = "";
        if (m->kind & MOD_CHEATS) {   // its cheats as read at start, or the file they come from
            int count = 0;
            for (int j = 0; j < cheats_count(); j++)
                count += !strcmp(cheats_info(j)->mod, m->name) && cheats_info(j)->kind != CHEAT_HEADING;
            if (count) snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS), count);
            else snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS_FILE), cheats_file());
        }
        char code[512] = "", problem[768] = "", skipped[512] = "", left[512] = "", plugin[512] = "";
        if (m->plugin_off[0])   // its plugin's start differed from the build (plugin_init.c)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_OFF), m->plugin_off);
        else if (m->plugin_hooks && m->problem == MOD_OK)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_ON), m->plugin_hooks);
        else if (m->plugin_note[0] && m->problem != MOD_PLUGIN)   // used without its code: the refusal stays visible
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file, m->plugin_note);
        if (m->code[0] && m->problem != MOD_PLUGIN)   // used without its code
            snprintf(skipped, sizeof skipped, menu_text(UI_MENU_MODS_CODE_SKIPPED), m->code);
        if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
            snprintf(left, sizeof left, menu_text(UI_MENU_MODS_EXEFS_SKIPPED), m->unsupported, m->note);
        if (m->nsets && m->overrides[0])
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_REPLACES_BUILTIN), m->nsets, m->overrides);
        else if (m->nsets || m->ndata)
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_EXEFS_ON), m->nsets + m->ndata);
        switch (m->problem) {
        case MOD_EMPTY: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EMPTY)); break;
        case MOD_PLUGIN:
            if (m->plugin_note[0]) {   // the build refused its plugin, and says why
                int n = snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file,
                                 m->plugin_note);
                if (n >= 0 && n < (int)sizeof problem)
                    snprintf(problem + n, sizeof problem - n, " %s", menu_text(UI_MENU_MODS_PLUGIN_STAYS_OFF));
            } else {
                snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_SUBSDK));
            }
            break;
        case MOD_EXEFS_LATER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_LATER)); break;
        case MOD_EXEFS_UNSUPPORTED:
            snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_EXEFS_UNSUPPORTED), m->note);
            break;
        case MOD_EXEFS_OTHER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_OTHER)); break;
        case MOD_BAD_NAME: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_BAD_NAME)); break;
        default: break;
        }
        int k = snprintf(desc, sizeof desc, menu_text(UI_MENU_MODS_ROW_DESC), m->replaced, m->added);
        const char *parts[] = {over, other, cheat, code, plugin, skipped, left, problem,
                               menu_text(UI_MENU_MODS_MOVE_HINT)};
        for (const char *part : parts)
            if (*part && k >= 0 && k < (int)sizeof desc) k += snprintf(desc + k, sizeof desc - k, "\n\n%s", part);
        const char *note = m->enabled && m->problem != MOD_OK ? menu_text(UI_MENU_MODS_UNUSED) : after;
        int s = opt_text_row(id, m->name, menu_text(m->enabled ? UI_MENU_ON : UI_MENU_OFF), note, desc, true);
        if (s == 2 || s == -1 || s == 1) {
            mods_set_enabled(i, !m->enabled);
            opt_save_soon();
        } else if ((s == 3 && i > 0) || (s == 4 && i + 1 < n)) {
            int to = s == 3 ? i - 1 : i + 1;
            mods_move(i, to - i);
            snprintf(id, sizeof id, "##mod%d", to);
            opt_focus_key(id);   // the cursor follows the mod
            opt_save_soon();
            continue;   // m is the moved mod's neighbour now; its switch row comes next frame
        }
        // under a mod with code the port cannot run (a code module, an ExeFS patch file it cannot apply): its switch
        // "use without its code"; mods_without_code = 1 holds it on for every mod
        if (m->code[0] || m->unsupported) {
            char nid[32], label[320];
            snprintf(nid, sizeof nid, "##modnc%d", i);
            snprintf(label, sizeof label, menu_text(UI_MENU_MODS_WITHOUT_CODE), m->name);
            bool all = cfg_bool("TOTK_MODS_WITHOUT_CODE") != 0;
            if (all) opt_disable_next(UI_MENU_MODS_WITHOUT_CODE_ALL);
            if (opt_toggle_text(nid, label, menu_text(UI_MENU_MODS_WITHOUT_CODE_DESC), all || m->no_code) && !all) {
                mods_set_no_code(i, !m->no_code);
                opt_save_soon();
            }
        }
    }
    bool rebuild =
        cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
    static uint64_t open_failed;   // plat_now_ns until which the button says it failed
    if (opt_button("##mods_open", UI_MENU_MODS_OPEN, UI_MENU_MODS_OPEN_DESC,
                   plat_now_ns() < open_failed ? menu_text(UI_MENU_ACTION_FAILED) : "")) {
        bool ok = mods_dir()[0] != 0;
        if (ok) plat_file_mkdir_p(mods_dir());
        if (!ok || !plat_open_folder(mods_dir())) open_failed = plat_now_ns() + 3000000000ull;
    }
    mods_builtin_rows();
    opt_end();
    if (rebuild) {
        restart_rebuild = true;
        ImGui::OpenPopup("##restart_confirm");
    }
    restart_confirm();
}

// ---- the window: title, tabs (L / R or Q / E switch), the page, and the bottom row with Continue, Restart and Quit.
// B on the gamepad and Esc close it.
static void layout_menu(uint32_t w, uint32_t h, float scale, const updates::State &u) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(0, 0, 0, 120));
    float ww = fminf(w * 0.88f, 1400 * scale), wh = fminf(h * 0.86f, 820 * scale);
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ww, wh), ImGuiCond_Always);
    ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextColored(ImVec4(0.93f, 0.76f, 0.33f, 1), "%s", menu_text(UI_MENU_TITLE));
    // the port version and the game update, right-aligned on the title line: what a bug report needs first
    char game[16], version[96];
    snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    snprintf(version, sizeof version, menu_text(UI_MENU_VERSION), rt_port_version, game);
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - ImGui::CalcTextSize(version).x);
    ImGui::TextDisabled("%s", version);

    bool installing = g_installing.load();
    ImGui::BeginDisabled(installing);
    int step = installing || g_modal || binds_modal()                                                                  ? 0
             : ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1
             : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) ? -1
                                                                                                         : 0;
    g_modal = false;   // each open confirmation sets it again, including the footer on any tab
    if (step) g_tab_request = (g_tab + step + TAB_COUNT) % TAB_COUNT;
    if (g_tab_request >= 0) g_focus_page = g_tab_request;   // the new page's first row takes the cursor

    const ImGuiStyle &st = ImGui::GetStyle();
    float bottom = ImGui::GetFrameHeight() + st.ItemSpacing.y * 2;
    bool save_failed = !cfg_last_save_ok();
    if (save_failed) bottom += ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_NoTabListScrollingButtons)) {
        for (int k = 0; k < TAB_COUNT; k++) {
            char label[128];
            bool badge = k == TAB_GAME && u.phase == updates::Available;
            snprintf(label, sizeof label, "  %s%s  ###tab%d", menu_text(kTabNames[k]), badge ? "   " : "", k);
            bool selected = ImGui::BeginTabItem(label, nullptr, g_tab_request == k ? ImGuiTabItemFlags_SetSelected : 0);
            if (badge && ImGui::IsItemVisible()) {
                // Match the inset before the label, including its two leading spaces.
                ImVec2 end = ImGui::GetItemRectMax();
                float radius = 0.22f * ImGui::GetFontSize();
                float inset = st.FramePadding.x + ImGui::CalcTextSize("  ").x;
                ImVec2 dot(end.x - inset - radius, (ImGui::GetItemRectMin().y + end.y) * 0.5f);
                ImGui::GetWindowDrawList()->AddCircleFilled(dot, radius, IM_COL32(236, 194, 84, 255));
            }
            if (!selected) continue;
            g_tab = k;
            if (g_focus_page == k) {
                opt_focus_first();
                g_focus_page = -1;
            }
            ImGui::Spacing();
            // the page's rows are a NavFlattened child of this window itself: ImGui clips the items of a direct child
            // only, so behind a second child level the rows scrolled out above the tabs won D-pad moves from the
            // buttons and the tabs (up from "Continue" went to the tabs, down from the tabs to "Continue")
            opt_reserve_bottom(bottom);
            switch (k) {
            case TAB_SCREEN: tab_screen(scale); break;
            case TAB_GAME: tab_game(scale, u); break;
            case TAB_MODS: tab_mods(scale); break;
            case TAB_SOUND: tab_sound(scale); break;
            case TAB_CONTROLS: tab_controls(scale); break;
            case TAB_AMIIBO: tab_amiibo(scale); break;
            case TAB_CHEATS:
                if (tab_cheats(scale)) {
                    restart_rebuild = true;
                    ImGui::OpenPopup("##restart_confirm");
                }
                restart_confirm();
                break;
            case TAB_ADVANCED: tab_advanced(scale); break;
            }
            ImGui::EndTabItem();
        }
        g_tab_request = -1;
        ImGui::EndTabBar();
    }

    // Keep the error on its own line so long translations cannot overlap the buttons.
    ImGui::Spacing();
    if (save_failed)
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s", menu_text(UI_MENU_SAVE_FAILED));
    const char *cont = menu_text(UI_MENU_CONTINUE), *restart = menu_text(UI_MENU_RESTART_YES), *quit = menu_text(UI_MENU_QUIT);
    float labels = ImGui::CalcTextSize(cont).x + ImGui::CalcTextSize(restart).x + ImGui::CalcTextSize(quit).x;
    float avail = ImGui::GetContentRegionAvail().x - st.ItemSpacing.x * 2;
    float pad = fminf(st.FramePadding.x * 4, fmaxf(0, (avail - labels) / 3));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + fmaxf(0, avail - labels - pad * 3));
    if (ImGui::Button(cont, ImVec2(ImGui::CalcTextSize(cont).x + pad, 0))) set_open(0);
    ImGui::SameLine();
    if (ImGui::Button(restart, ImVec2(ImGui::CalcTextSize(restart).x + pad, 0))) {
        restart_rebuild = false;
        ImGui::OpenPopup("##footer_restart");
    }
    ImGui::SameLine();
    if (ImGui::Button(quit, ImVec2(ImGui::CalcTextSize(quit).x + pad, 0))) gfx_window_request_close();
    restart_confirm(true);
    ImGui::EndDisabled();
    bool was_modal = g_modal || binds_modal() || g_installing.load();
    if (!was_modal && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))
        set_open(0);
    ImGui::End();
}

// a changed setting still waits for its write to totk.ini (opt_save_tick) or for its folders to start (folders_tick)
static int g_save_pending;

// ---- the performance overlay (TOTK_PERF_OVERLAY), in the top right corner. "fps": the frame rate over the presents of
// the last half second. "full": a panel of perfmon.c's numbers, in the style of SavageWindRecomp's perf_overlay_draw
// (menu.mm): the machine's load and temperatures, the frame rate and frame times with a graph, the render thread's waits.
// Off, it costs a cfg_version load per present.
static unsigned g_perf_ver = ~0u;
static int g_perf_mode;                  // 0 off, 1 fps, 2 full
static std::atomic<int> g_perf_save;     // F10 changed the mode: totk.ini is written on the present thread
static uint64_t g_perf_last_ns, g_perf_win_ns, g_perf_max_ns;
static int g_perf_frames;
static char g_perf_text[96];

// Frame generation shows more pictures than the game draws (vk_backend.c present_pair): the presents a second over the
// last half second while it runs, else 0. The overlay's frame counts stay the frames the game drew. (PR #1089's
// shown_tick, by xellow78-lgtm.)
static double g_shown_fps;

static void shown_tick(uint64_t now) {
    static uint64_t t0, n0;
    uint64_t n = gfx_presents_shown();
    int live = gfx_frame_gen_live();
    if (!live || !t0 || now - t0 > 2000000000ull) {
        t0 = now, n0 = n;
        if (!live) g_shown_fps = 0;
    } else if (now - t0 >= 500000000ull) {
        g_shown_fps = (double)(n - n0) * 1e9 / (double)(now - t0);
        t0 = now, n0 = n;
    }
}

static int perf_mode_of(const char *s) { return !strcmp(s, "full") ? 2 : !strcmp(s, "fps") ? 1 : 0; }

extern "C" void menu_perf_cycle(void) {
    static const char *const modes[] = {"off", "fps", "full"};
    cfg_set("TOTK_PERF_OVERLAY", modes[(perf_mode_of(cfg_value("TOTK_PERF_OVERLAY")) + 1) % 3]);
    g_perf_save.store(1);
}

// The device the game renders on, for perfmon's GPU counters (by LUID), NVML (by name) and ADL (by PCI bus, else
// name); once, before full mode.
static void perf_gpu_once(const MenuTarget *t) {
    static bool done;
    if (done) return;
    done = true;
    uint32_t ne = 0;
    vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, NULL);
    VkExtensionProperties *ep = (VkExtensionProperties *)calloc(ne ? ne : 1, sizeof *ep);
    bool has_bus = false;
    if (ep && vkEnumerateDeviceExtensionProperties(t->phys, NULL, &ne, ep) >= 0)
        for (uint32_t i = 0; i < ne && !has_bus; i++) has_bus = !strcmp(ep[i].extensionName, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME);
    free(ep);
    VkPhysicalDevicePCIBusInfoPropertiesEXT bus = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
    VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, has_bus ? &bus : nullptr};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
    vkGetPhysicalDeviceProperties2(t->phys, &p2);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(t->phys, &mp);
    uint64_t vram = 0;
    for (uint32_t h = 0; h < mp.memoryHeapCount; h++)
        if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) vram += mp.memoryHeaps[h].size;
    perfmon_set_gpu(p2.properties.deviceName, id.deviceLUIDValid ? id.deviceLUID : NULL, has_bus ? (int)bus.pciBus : -1,
                    (float)(vram >> 20));
}

static void perf_tick(uint64_t now, const MenuTarget *t) {
    if (cfg_version() != g_perf_ver) {
        g_perf_ver = cfg_version();
        int m = perf_mode_of(cfg_value("TOTK_PERF_OVERLAY"));
        if (m != g_perf_mode) {
            g_perf_last_ns = 0, g_perf_text[0] = 0;
            if (m == 2) perf_gpu_once(t);
            perfmon_mode(m);
        }
        g_perf_mode = m;
    }
    if (g_perf_mode) shown_tick(now);
    if (g_perf_mode != 1) return;
    uint64_t d = now - g_perf_last_ns;
    if (!g_perf_last_ns || d > 2000000000ull) {   // first frame, or a stall the window should not average in
        g_perf_win_ns = g_perf_max_ns = 0;
        g_perf_frames = 0;
    } else {
        g_perf_win_ns += d;
        g_perf_frames++;
        if (d > g_perf_max_ns) g_perf_max_ns = d;
        if (g_perf_win_ns >= 500000000ull) {
            double drawn = g_perf_frames * 1e9 / g_perf_win_ns;
            if (g_shown_fps > 0) snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS_GEN), drawn, g_shown_fps);
            else snprintf(g_perf_text, sizeof g_perf_text, menu_text(UI_PERF_LINE_FPS), drawn);
            g_perf_win_ns = g_perf_max_ns = 0;
            g_perf_frames = 0;
        }
    }
    g_perf_last_ns = now;
}

// The panel keeps its width while the numbers change: every column is as wide as the widest text it can show, measured
// on samples of 8s (Roboto's digits share one width), and the numbers are right-aligned in it.
struct PerfCol { UiTextId fmt; float sample; };

static float perf_text_w(UiTextId fmt, float v) {
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    return ImGui::CalcTextSize(b).x;
}

// A fixed column as wide as the widest of the formats (with their samples) and labels given.
static void perf_column(const char *id, const PerfCol *cols, int n, const UiTextId *labels = nullptr, int nl = 0) {
    float w = ImGui::CalcTextSize(menu_text(UI_MENU_OV_NONE)).x;
    for (int i = 0; i < n; i++) w = fmaxf(w, perf_text_w(cols[i].fmt, cols[i].sample));
    for (int i = 0; i < nl; i++) w = fmaxf(w, ImGui::CalcTextSize(menu_text(labels[i])).x);
    ImGui::TableSetupColumn(id, ImGuiTableColumnFlags_WidthFixed, w);
}

static void perf_right(const char *s, bool dim) {
    float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(s).x;
    if (pad > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    if (dim) ImGui::TextDisabled("%s", s);
    else ImGui::TextUnformatted(s);
}

// One cell of the full panel's table: fmt (a catalog format, one number) with v, or "-" when the machine gives none.
static void perf_cell(UiTextId fmt, float v) {
    ImGui::TableNextColumn();
    if (v < 0) return perf_right(menu_text(UI_MENU_OV_NONE), true);
    char b[64];
    snprintf(b, sizeof b, menu_text(fmt), v);
    perf_right(b, false);
}

static void perf_label(UiTextId label, const ImVec4 &c) {
    ImGui::TableNextColumn();
    ImGui::TextColored(c, "%s", menu_text(label));
}

static float perf_gb(float mb) { return mb < 0 ? -1 : mb / 1024; }

// The picture lines: the window, the game image the present shows and the 3D scene it holds (resolution.c), the
// temporal upscaler that scales the scene (vk_dlaa.c) with its mode, how the present scales the image to the window
// (gfx_present.c, the last present), the frame limit, the presentation mode in use and, with frame generation, the
// pictures shown a second.
static void perf_picture(const MenuTarget *t, const ImVec4 &c) {
    unsigned out[2], scene[2];
    res_sizes(out, scene);
    char v[8][64];
    snprintf(v[0], sizeof v[0], menu_text(UI_MENU_OV_FMT_SIZE), t->width, t->height);
    snprintf(v[1], sizeof v[1], menu_text(UI_MENU_OV_FMT_SIZE), (unsigned)t->image_w, (unsigned)t->image_h);
    snprintf(v[2], sizeof v[2], menu_text(UI_MENU_OV_FMT_SCENE), scene[0], scene[1], scene[0] * 100.0 / out[0]);
    if (t->scaler == 2) {
        int s = cfg_int("TOTK_SHARPNESS");
        snprintf(v[3], sizeof v[3], menu_text(UI_MENU_OV_FMT_FSR), s < 0 ? 0 : s > 100 ? 100 : s);
    } else {
        // FSR enlarges only (vk_fsr_record): an image larger than the window is shrunk by the blit even with FSR selected
        int down = t->scaler == 1 && !strcmp(cfg_value("TOTK_UPSCALER"), "fsr") &&
                   (t->image_w > (int)t->width || t->image_h > (int)t->height);
        snprintf(v[3], sizeof v[3], "%s",
                 menu_text(down ? UI_MENU_OV_SCALE_DOWN : t->scaler ? UI_MENU_OV_SCALE_BILINEAR : UI_MENU_OV_SCALE_NONE));
    }
    double hz = frame_step_limit_hz();
    snprintf(v[4], sizeof v[4], "%s", menu_text(UI_MENU_OV_NONE));
    if (hz > 0) snprintf(v[4], sizeof v[4], menu_text(UI_MENU_OV_FPS), hz);
    const char *pm = present_name(gfx_window_present_mode());
    snprintf(v[5], sizeof v[5], "%s", pm ? pm : menu_text(UI_MENU_OV_NONE));
    // the temporal upscaler that ran (vk_dlaa.c: it ran and has not failed) and its mode, after the scene it scales; the
    // line is left out while none runs, so the overlay without one has the same lines as before the setting existed
    int up = vk_upscaler_running();
    if (up) {
        const char *m = cfg_value("TOTK_DLSS");
        UiTextId mt = !strcmp(m, "quality")             ? UI_MENU_DLSS_QUALITY
                    : !strcmp(m, "balanced")            ? UI_MENU_DLSS_BALANCED
                    : !strcmp(m, "performance")         ? UI_MENU_DLSS_PERFORMANCE
                    : !strcmp(m, "ultra_performance") ? UI_MENU_DLSS_ULTRA
                                                        : UI_MENU_DLSS_DLAA;
        snprintf(v[6], sizeof v[6], "%s, %s",
                 menu_text(up == UPSCALER_FSR4   ? UI_MENU_SCENE_UPSCALER_FSR4
                           : up == UPSCALER_FSR3 ? UI_MENU_SCENE_UPSCALER_FSR3
                           : up == UPSCALER_XESS ? UI_MENU_SCENE_UPSCALER_XESS
                                                 : UI_MENU_SCENE_UPSCALER_DLSS),
                 menu_text(mt));
    }
    // with frame generation: the pictures shown a second, of which the FPS row above counts the ones the game drew
    if (g_shown_fps > 0) snprintf(v[7], sizeof v[7], menu_text(UI_MENU_OV_FPS), g_shown_fps);
    static const UiTextId labels[8] = {UI_MENU_OV_WINDOW, UI_MENU_OV_OUTPUT,  UI_MENU_OV_SCENE,    UI_MENU_OV_SCALING,
                                       UI_MENU_OV_LIMIT,  UI_MENU_OV_PRESENT, UI_MENU_OV_UPSCALER, UI_MENU_OV_SHOWN};
    int order[8], n = 0;
    order[n++] = 0, order[n++] = 1, order[n++] = 2;
    if (up) order[n++] = 6;
    order[n++] = 3, order[n++] = 4, order[n++] = 5;
    if (g_shown_fps > 0) order[n++] = 7;
    if (!ImGui::BeginTable("##perfp", 2, ImGuiTableFlags_SizingFixedFit)) return;
    float vw = 0;
    for (int i = 0; i < n; i++) vw = fmaxf(vw, ImGui::CalcTextSize(v[order[i]]).x);
    ImGui::TableSetupColumn("##p0", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("##p1", ImGuiTableColumnFlags_WidthFixed, vw);
    for (int i = 0; i < n; i++) {
        perf_label(labels[order[i]], c);
        ImGui::TableNextColumn();
        perf_right(v[order[i]], false);
    }
    ImGui::EndTable();
}

static void perf_full_draw(const MenuTarget *t, float scale) {
    float w = (float)t->width;
    PerfStats s;
    perfmon_snapshot(&s);
    ImGui::SetNextWindowPos(ImVec2(w - 12 * scale, 12 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##perf", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    // under the menu while it is open (the settings stay readable), else over everything
    if (g_open.load(std::memory_order_relaxed)) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(0.72f);
    const ImVec4 gpu_c(0.55f, 0.83f, 0.31f, 1), cpu_c(0.18f, 0.59f, 0.80f, 1), ram_c(0.80f, 0.45f, 0.70f, 1),
        fps_c(0.95f, 0.95f, 0.95f, 1), wait_c(0.93f, 0.76f, 0.33f, 1), pic_c(0.62f, 0.70f, 0.95f, 1);
    // the port version and the game update first, so a screenshot in a bug report carries both; formatted once per
    // menu language
    static char ver[96];
    static const char *ver_fmt;
    if (ver_fmt != menu_text(UI_MENU_VERSION)) {
        ver_fmt = menu_text(UI_MENU_VERSION);
        char game[16];
        snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
        snprintf(ver, sizeof ver, ver_fmt, rt_port_version, game);
    }
    ImGui::TextDisabled("%s", ver);
    if (ImGui::BeginTable("##perft", 4, ImGuiTableFlags_SizingFixedFit)) {
        static const UiTextId labels[] = {UI_MENU_OV_GPU, UI_MENU_OV_VRAM, UI_MENU_OV_CPU, UI_MENU_OV_RAM,
                                          UI_MENU_OV_FPS_LABEL, UI_MENU_OV_FRAME_LABEL};
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_PCT, 100}, {UI_MENU_OV_FMT_GB, 888.8f}, {UI_MENU_OV_FMT_FPS, 888},
                                     {UI_MENU_OV_FRAME_MS, 888.8f}};
        static const PerfCol c2[] = {{UI_MENU_OV_FMT_TEMP, 188}, {UI_MENU_OV_FMT_GB_OF, 888.8f}, {UI_MENU_OV_LOW1, 888},
                                     {UI_MENU_OV_MAX_MS, 8888.8f}};
        static const PerfCol c3[] = {{UI_MENU_OV_FMT_POWER, 888}, {UI_MENU_OV_FMT_MHZ, 8888}, {UI_MENU_OV_GAME_PCT, 100},
                                     {UI_MENU_OV_GAME_GB, 888.8f}, {UI_MENU_OV_LOW01, 888}};
        perf_column("##c0", nullptr, 0, labels, 6);
        perf_column("##c1", c1, 4);
        perf_column("##c2", c2, 4);
        perf_column("##c3", c3, 5);
        perf_label(UI_MENU_OV_GPU, gpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.gpu_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.gpu_temp_c);
        perf_cell(UI_MENU_OV_FMT_POWER, s.gpu_power_w);
        perf_label(UI_MENU_OV_VRAM, gpu_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.vram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.vram_total_mb));
        perf_cell(UI_MENU_OV_FMT_MHZ, s.gpu_clock_mhz);
        perf_label(UI_MENU_OV_CPU, cpu_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.cpu_total_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.cpu_temp_c);
        perf_cell(UI_MENU_OV_GAME_PCT, s.cpu_game_pct);
        perf_label(UI_MENU_OV_RAM, ram_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.ram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.ram_total_mb));
        perf_cell(UI_MENU_OV_GAME_GB, perf_gb(s.ram_game_mb));
        ImGui::TableNextRow(ImGuiTableRowFlags_None, 6 * scale);   // a gap between the machine and the frames
        // the frames: the rate over the last second with the lows over the last ten seconds, then the frame times
        perf_label(UI_MENU_OV_FPS_LABEL, fps_c);
        perf_cell(UI_MENU_OV_FMT_FPS, s.fps);
        perf_cell(UI_MENU_OV_LOW1, s.low1_fps);
        perf_cell(UI_MENU_OV_LOW01, s.low01_fps);
        perf_label(UI_MENU_OV_FRAME_LABEL, fps_c);
        perf_cell(UI_MENU_OV_FRAME_MS, s.frame_ms_avg);
        perf_cell(UI_MENU_OV_MAX_MS, s.frame_ms_max);
        ImGui::TableNextColumn();
        ImGui::EndTable();
    }
    float top = s.frame_ms_max > 50 ? s.frame_ms_max : 50;
    // as wide as the panel the tables size; the plot does not count toward that width, so the panel can still shrink
    ImGuiWindow *win = ImGui::GetCurrentWindow();
    float max_x = win->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, PERF_HISTORY, 0, nullptr, 0, top, ImVec2(-FLT_MIN, 48 * scale));
    win->DC.CursorMaxPos.x = max_x;
    // per frame, averaged over the last half second; the labels' column stretches, so the numbers end at the panel's
    // right edge, and the table still asks for no more than its widest label and number
    if (ImGui::BeginTable("##perfw", 2, ImGuiTableFlags_SizingFixedFit)) {
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_MS, 888.88f}, {UI_MENU_OV_PER_FRAME, 888.8f}};
        ImGui::TableSetupColumn("##w0", ImGuiTableColumnFlags_WidthStretch);
        perf_column("##w1", c1, 2);
        perf_label(UI_MENU_OV_REPLAY, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.replay_ms);
        perf_label(UI_MENU_OV_GPU_TIME, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.gpu_ms);
        perf_label(UI_MENU_OV_PIPE_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.pipe_wait_ms);
        perf_label(UI_MENU_OV_SHADER_WAIT, wait_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.xlate_ms);
        perf_label(UI_MENU_OV_TEX_UPLOADS, wait_c);
        perf_cell(UI_MENU_OV_PER_FRAME, s.tex_uploads);
        ImGui::EndTable();
    }
    perf_picture(t, pic_c);
    if (s.gpu_name[0]) ImGui::TextDisabled("%s", s.gpu_name);
    if (s.cpu_name[0]) ImGui::TextDisabled("%s", s.cpu_name);
    ImGui::End();
}

static void perf_draw(const MenuTarget *t, float scale) {
    if (g_perf_mode == 2) return perf_full_draw(t, scale);
    float w = (float)t->width;
    if (!g_perf_mode || !g_perf_text[0]) return;
    // with the menu open: under its window, over the dimming layout_menu drew before
    ImDrawList *dl = g_open.load(std::memory_order_relaxed) ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    ImVec2 sz = ImGui::CalcTextSize(g_perf_text);
    float pad = 6 * scale;
    ImVec2 p(w - 12 * scale - sz.x - pad * 2, 12 * scale);   // the top right corner: the game's HUD leaves it empty
    dl->AddRectFilled(p, ImVec2(p.x + sz.x + pad * 2, p.y + sz.y + pad * 2), IM_COL32(0, 0, 0, 150), 4 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, 235), g_perf_text);
}

// ---- a toast: one short line of ui_text at the top centre of the picture, over the game, for a few seconds and fading
// out in its last half second (quick save's "Game saved", quicksave.c). Any thread sets it; the overlay draws it.
static std::atomic<int> g_toast_text{-1};
static std::atomic<uint64_t> g_toast_until{0};
extern "C" void menu_toast(int text, int ms) {
    g_toast_until.store(plat_now_ns() + (uint64_t)(ms > 0 ? ms : 1) * 1000000ull, std::memory_order_relaxed);
    g_toast_text.store(text, std::memory_order_release);
}

static bool toast_live(void) {
    return g_toast_text.load(std::memory_order_acquire) >= 0 &&
           plat_now_ns() < g_toast_until.load(std::memory_order_relaxed);
}

static void toast_draw(const MenuTarget *t, float scale) {
    int id = g_toast_text.load(std::memory_order_acquire);
    uint64_t now = plat_now_ns(), until = g_toast_until.load(std::memory_order_relaxed);
    if (id < 0 || id >= UI_TEXT_COUNT || now >= until) return;
    double left_ms = (until - now) / 1e6;
    float a = left_ms < 500 ? (float)(left_ms / 500) : 1.0f;
    const char *text = ui_text((UiTextId)id);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float size = ImGui::GetFontSize() * 1.25f, pad = 10 * scale;
    ImVec2 sz = font->CalcTextSizeA(size, FLT_MAX, 0, text);
    ImVec2 p((t->width - sz.x) / 2 - pad, 48 * scale);   // under the top edge, between the hearts and the corner
    ImVec2 q(p.x + sz.x + 2 * pad, p.y + sz.y + 2 * pad);
    dl->AddRectFilled(p, q, IM_COL32(0, 0, 0, (int)(160 * a)), 6 * scale);
    dl->AddText(font, size, ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, (int)(240 * a)), text);
}

// Only the first check can raise a notification. Read the free pointer without taking focus from the game.
static float notice_left;
static void update_notice(const MenuTarget *t, float scale, const char *version) {
    char text[256];
    snprintf(text, sizeof text, menu_text(UI_MENU_UPDATE_AVAILABLE), version);
    float pad = 14 * scale;
    ImVec2 size = ImGui::CalcTextSize(text);
    ImVec2 p(t->width - size.x - 3 * pad, pad);
    ImVec2 q(t->width - pad, p.y + size.y + 2 * pad);
    float x, y;
    bool hover = !ikb_captured() && ikb_pointer(&x, &y) && ImRect(p, q).Contains(ImVec2(x * t->width, y * t->height));
    float alpha = fminf(1, fminf((7 - notice_left) / 0.25f, notice_left / 0.5f));
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(p, q, IM_COL32(18, 24, 28, (int)(225 * alpha)), 6 * scale);
    dl->AddRect(p, q, IM_COL32(237, 194, 84, (int)((hover ? 255 : 140) * alpha)), 6 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, (int)(255 * alpha)), text);
    static bool held;
    bool down = ikb_down(KEY_MOUSE_L);
    if (hover && down && !held) {
        go_to(TAB_GAME, "##channel");
        set_open(1);
        notice_left = 0;
    }
    held = down;
    if (!hover || notice_left > 6.75f) notice_left -= ImGui::GetIO().DeltaTime;
}

extern "C" int menu_overlay_frame(uint64_t frame, const MenuTarget *t, const char **shot) {
    *shot = NULL;
    cheats_frame(frame);   // the data cheats and the buttons of the cheats that need them held
    if (!g_test.parsed) test_parse();
    if (g_test.next_set < g_test.n_sets && frame >= g_test.sets[g_test.next_set].frame) test_apply_sets(frame);
    if (g_perf_save.exchange(0)) cfg_save();
    perf_tick(plat_now_ns(), t);
    amiibo_tick();
    bool open = g_open.load(std::memory_order_relaxed);
    const updates::State &u = updates::poll();
    static bool first_check = true;
    if (first_check && u.phase != updates::Checking && u.phase != updates::Idle) {
        first_check = false;
        if (u.phase == updates::Available) notice_left = 7;
    }
    if (open || u.phase != updates::Available) notice_left = 0;
    if (g_installing.load()) {
        if (u.phase == updates::Failed) g_installing.store(false);
        if (u.phase == updates::Ready && !fs_save_busy()) gfx_window_request_close();
    }
    if (!open) {
        // closed: the last change goes to totk.ini now, and the folders it needs start being made
        if (g_save_pending) g_save_pending = opt_save_tick(1) | folders_tick(true);
        if (g_test.at && !g_test.opened && frame >= g_test.at) {
            g_test.opened = frame;
            g_test.page = 0;
            g_tab_request = 0;
            set_open(1);
            open = true;
        } else if (!g_perf_mode && !toast_live() && notice_left <= 0) {
            return 0;
        }
    }
    if (g_failed_flag()) {
        set_open(0);
        return 0;
    }
    uint64_t t0 = plat_now_ns();
    if (!g_ctx_ok) make_context();
    float scale = menu_scale(t->height);
    // Check if amiibo page requested font rebuild (e.g., after refreshing directory with new files)
    bool amiibo_rebuild = amiibo_check_font_rebuild();
    // The atlas also follows the menu language: fonts_up merges that language's system font first, so its glyphs win
    // on the code points two fonts share. A string compare per menu frame; the game's frame path never gets here.
    bool font_stale = g_font_scale != scale || strcmp(g_font_lang, menu_text_lang()) != 0;
    if (!vk_up(t) || ((font_stale || amiibo_rebuild) && !fonts_up(scale))) {
        rt_log("menu: Dear ImGui Vulkan back end set-up failed; the menu stays closed");
        g_failed.store(1);
        set_open(0);
        return 0;
    }
    if (g_style_scale != scale) {
        ImGui::GetStyle() = g_base_style;
        ImGui::GetStyle().ScaleAllSizes(scale);
        g_style_scale = scale;
    }
    list_gpus(t->instance);
    ImGuiIO &io = ImGui::GetIO();
    int reset = g_reset.exchange(0);
    if (reset) {
        io.ClearInputKeys();
        io.ClearInputMouse();
        g_last_ns = 0;
        if (g_tab_request >= 0) g_focus_page = g_tab_request;   // opening on a given tab: its first row has the cursor
        else if (g_tab != TAB_AMIIBO) opt_focus_restore();   // amiibo has its own panes
        if (GImGui->OpenPopupStack.Size) ImGui::ClosePopupToLevel(0, false);   // a confirmation left open on closing
        g_modal = false;
    }
    io.DisplaySize = ImVec2((float)t->width, (float)t->height);
    double dt = g_last_ns ? (t0 - g_last_ns) / 1e9 : 1 / 60.0;
    io.DeltaTime = (float)(dt < 1e-4 ? 1e-4 : dt > 0.1 ? 0.1 : dt);
    g_last_ns = t0;
    if (!open) {   // the overlay alone: no input reaches ImGui
    } else if (g_test.page < 0) {
        drain_events(io);
        pad_events(io, reset);
    } else {   // the test hook's pages: the user's input in a background test window must not change settings
        plat_mutex_lock(&ev_lock);
        ev_n = 0;
        plat_mutex_unlock(&ev_lock);
    }
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    int folders_wait = open ? folders_tick(false) : 0;   // before the rows, whose notes it sets
    if (open) layout_menu(t->width, t->height, scale, u);
    perf_draw(t, scale);
    if (notice_left > 0) update_notice(t, scale, u.version);
    toast_draw(t, scale);
    ImGui::Render();
    if (open) g_save_pending = opt_save_tick(0) | folders_wait;
    g_cost_ns += plat_now_ns() - t0;
    if (g_test.page >= 0 && frame >= g_test.opened + g_test.per_page * (uint64_t)(g_test.page + 1)) {
        static char path[512];   // this frame's image goes to a file; then the next tab, or the menu closes
        const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
        snprintf(path, sizeof path, "%s/menu-test-%llu-%d.png", dir ? dir : ".", (unsigned long long)frame, g_test.page);
        *shot = path;
        if (++g_test.page == TAB_COUNT) {
            g_test.page = -1;
            set_open(0);   // the next frame lays out nothing
        } else {
            g_tab_request = g_test.page;
        }
    }
    return ImGui::GetDrawData()->TotalVtxCount > 0;
}

extern "C" void menu_overlay_draw(VkCommandBuffer cb) {
    uint64_t t0 = plat_now_ns();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cb);
    g_cost_ns += plat_now_ns() - t0;
    if (++g_cost_frames == 600) {
        rt_log("menu: %.3f ms CPU per open frame (layout and recording, mean of 600)", g_cost_ns / 600 / 1e6);
        g_cost_ns = g_cost_frames = 0;
    }
}
