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
#include <strings.h>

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
#include "ui/ach_icon.h"
#include "ui/amiibo_page.h"
#include "ui/binds_page.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"
#include "ui/osk.h"
#include "ui/updates.h"

extern "C" {
#include "ach_sound.h"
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
#include "ui/menu.h"
#include "ui_text.h"
// host.h and vk.h pull in cpu.h, which is C only: the functions the menu needs from them, as declared there.
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void vk_queue_lock(void);
void vk_queue_unlock(void);
void res_sizes(unsigned out[2], unsigned scene[2]);
double frame_step_limit_hz(void);
uint64_t gfx_presents_shown(void);   // gfx_present.c
int gfx_frame_gen_live(void);        // vk_backend.c
extern const int rt_game_version;
extern const char rt_port_version[];
void cheats_frame(uint64_t frame);   // cheats.c
bool amiibo_check_font_rebuild(void);  // ui/amiibo_page.cpp; check and clear font rebuild request
}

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
static MenuMode g_mode = MENU_IN_GAME;
static int g_tab;               // active tab shown
static int g_tab_request = -1;  // tab requested for the next frame; -1 none
static int g_focus_page = -1;   // tab whose first row takes cursor when shown; -1 none
static char g_search[128];
static bool g_search_all = true;
static bool g_focus_search;
static bool g_open_reset_tab;
static bool g_open_reset_all;
static bool g_open_restart;
static bool g_open_restart_footer;
static bool g_open_restart_profiles;

extern "C" void menu_set_mode(MenuMode mode) { g_mode = mode; }
extern "C" MenuMode menu_mode(void) { return g_mode; }
// The quick save copy can outlive the game's commit. Check both before a restart or an update closes the game.
bool menu_save_busy(void) { return fs_save_busy() || quicksave_saving(); }

bool menu_installing(void) { return g_installing.load(); }
void menu_set_installing(bool on) { g_installing.store(on); }

static bool tab_visible(int tab) {
    if (tab < 0 || tab >= TAB_COUNT) return false;
    if (g_mode == MENU_CONFIG && (tab == TAB_CHEATS || tab == TAB_AMIIBO || tab == TAB_ACHIEVEMENTS)) return false;
    return true;
}

static int first_visible_tab(void) {
    for (int k = 0; k < TAB_COUNT; k++)
        if (tab_visible(k)) return k;
    return TAB_GAME;
}

static int next_visible_tab(int cur, int step) {
    int k = cur;
    for (int tries = 0; tries < TAB_COUNT; tries++) {
        k = (k + step + TAB_COUNT) % TAB_COUNT;
        if (tab_visible(k)) return k;
    }
    return cur;
}

extern "C" void menu_request_tab_name(const char *name) {
    if (!name || !name[0]) return;
    static const struct { const char *name; int tab; } map[] = {
        {"screen", TAB_SCREEN}, {"display", TAB_SCREEN}, {"graphics", TAB_SCREEN},
        {"sound", TAB_SOUND}, {"audio", TAB_SOUND},
        {"controls", TAB_CONTROLS}, {"input", TAB_CONTROLS},
        {"game", TAB_GAME}, {"gameplay", TAB_GAME},
        {"mods", TAB_MODS}, {"cheats", TAB_CHEATS}, {"amiibo", TAB_AMIIBO},
        {"achievements", TAB_ACHIEVEMENTS}, {"stats", TAB_ACHIEVEMENTS},
        {"advanced", TAB_ADVANCED},
    };
    for (const auto &e : map) {
        if (!strcasecmp(name, e.name) && tab_visible(e.tab)) {
            g_tab_request = e.tab;
            return;
        }
    }
}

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
enum { EV_KEY, EV_POS, EV_BUTTON, EV_WHEEL, EV_FOCUS, EV_TEXT, EV_MAX = 256 };
struct Ev { int type, a, b; float x, y; char text[32]; };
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

extern "C" void menu_event_key(int key, int down) { push({EV_KEY, key, down, 0, 0, {}}); }
extern "C" void menu_event_text(const char *utf8) {
    if (!utf8 || !utf8[0]) return;
    Ev e = {EV_TEXT, 0, 0, 0, 0, {}};
    snprintf(e.text, sizeof e.text, "%s", utf8);
    push(e);
}
extern "C" void menu_event_mouse_pos(float x, float y) { push({EV_POS, 0, 0, x, y, {}}); }
extern "C" void menu_event_mouse_button(int button, int down) { push({EV_BUTTON, button, down, 0, 0, {}}); }
extern "C" void menu_event_wheel(float dx, float dy) { push({EV_WHEEL, 0, 0, dx, dy, {}}); }
extern "C" void menu_event_focus(int focused) { push({EV_FOCUS, focused, 0, 0, 0, {}}); }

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
        case EV_TEXT: io.AddInputCharactersUTF8(e.text); break;
        }
    }
}

// ---- gamepad navigation: the Switch buttons of our SDL3 gamepad to ImGui's gamepad keys. Nintendo layout: A (east)
// activates, B (south) cancels.
static const struct { int bit; ImGuiKey key; } pad_keys[] = {
    {B_A, ImGuiKey_GamepadFaceDown}, {B_B, ImGuiKey_GamepadFaceRight}, {B_X, ImGuiKey_GamepadFaceUp},
    {B_Y, ImGuiKey_GamepadFaceLeft}, {B_L, ImGuiKey_GamepadL1}, {B_R, ImGuiKey_GamepadR1},
    {B_ZL, ImGuiKey_GamepadL2}, {B_ZR, ImGuiKey_GamepadR2}, {B_PLUS, ImGuiKey_GamepadStart},
    {B_MINUS, ImGuiKey_GamepadBack}, {B_LEFT, ImGuiKey_GamepadDpadLeft}, {B_UP, ImGuiKey_GamepadDpadUp},
    {B_RIGHT, ImGuiKey_GamepadDpadRight}, {B_DOWN, ImGuiKey_GamepadDpadDown},
};

static const char *pad_short_label(int pad) {
    if (input_pad_label(PAD_SOUTH) == PAD_LABEL_CROSS) {
        switch (pad) {
        case PAD_L: return "L1";
        case PAD_R: return "R1";
        case PAD_ZL: return "L2";
        case PAD_ZR: return "R2";
        case PAD_START: return "Options";
        case PAD_SOUTH: return "Cross";
        case PAD_EAST: return "Circle";
        default: return "";
        }
    }
    int layout = input_pad_layout();
    if (layout < 0) layout = input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0);
    if (layout == PAD_LAYOUT_NINTENDO) {
        switch (pad) {
        case PAD_L: return "L";
        case PAD_R: return "R";
        case PAD_ZL: return "ZL";
        case PAD_ZR: return "ZR";
        case PAD_START: return "+";
        case PAD_SOUTH: return "A";
        case PAD_EAST: return "B";
        default: return "";
        }
    }
    switch (pad) {
    case PAD_L: return "LB";
    case PAD_R: return "RB";
    case PAD_ZL: return "LT";
    case PAD_ZR: return "RT";
    case PAD_START: return "Start";
    case PAD_SOUTH: return "A";
    case PAD_EAST: return "B";
    default: return "";
    }
}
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
static ImFont *g_title_font;      // native-size font for the header title (UI_MENU_TITLE)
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

// Neutral dark charcoal palette with sparse gold accents.
static void style_init(ImGuiStyle &s) {
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 14; s.FrameRounding = 8; s.GrabRounding = 8; s.TabRounding = 8; s.ChildRounding = 10;
    s.WindowPadding = ImVec2(28, 22); s.FramePadding = ImVec2(14, 8); s.ItemSpacing = ImVec2(14, 12);
    s.WindowBorderSize = 0; s.FrameBorderSize = 1.0f; s.ScrollbarSize = 18;
    ImVec4 *c = s.Colors;
    ImVec4 gold(0.86f, 0.72f, 0.42f, 1.0f);
    ImVec4 gold_soft(0.75f, 0.62f, 0.36f, 1.0f);
    ImVec4 border(0.24f, 0.24f, 0.23f, 0.70f);
    ImVec4 sep(0.26f, 0.26f, 0.25f, 0.60f);
    ImVec4 accent(0.20f, 0.20f, 0.19f, 1.0f);
    ImVec4 accent_hov(0.26f, 0.26f, 0.25f, 1.0f);
    ImVec4 accent_act(0.31f, 0.31f, 0.29f, 1.0f);
    c[ImGuiCol_WindowBg] = ImVec4(0.071f, 0.067f, 0.063f, 0.96f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImVec4(0.071f, 0.067f, 0.063f, 0.98f);
    c[ImGuiCol_Border] = border;
    c[ImGuiCol_Text] = ImVec4(0.95f, 0.94f, 0.91f, 1.0f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.60f, 0.60f, 0.58f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.047f, 0.047f, 0.045f, 0.95f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.14f, 0.14f, 0.135f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.19f, 0.19f, 0.18f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.118f, 0.118f, 0.114f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.173f, 0.173f, 0.165f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.220f, 0.220f, 0.208f, 1.0f);
    c[ImGuiCol_Header] = accent;
    c[ImGuiCol_HeaderHovered] = accent_hov;
    c[ImGuiCol_HeaderActive] = accent_act;
    c[ImGuiCol_Tab] = ImVec4(0.10f, 0.10f, 0.096f, 1.0f);
    c[ImGuiCol_TabHovered] = accent_hov;
    c[ImGuiCol_TabSelected] = accent;
    c[ImGuiCol_TabSelectedOverline] = gold;
    c[ImGuiCol_NavCursor] = gold;
    c[ImGuiCol_Separator] = sep;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.047f, 0.047f, 0.045f, 0.65f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.24f, 0.24f, 0.23f, 0.85f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.34f, 0.34f, 0.32f, 0.95f);
    c[ImGuiCol_ScrollbarGrabActive] = gold_soft;
    c[ImGuiCol_CheckMark] = gold;
    c[ImGuiCol_SliderGrab] = gold_soft;
    c[ImGuiCol_SliderGrabActive] = gold;
    c[ImGuiCol_TextSelectedBg] = ImVec4(0.86f, 0.72f, 0.42f, 0.30f);
    c[ImGuiCol_PlotLines] = gold;
    c[ImGuiCol_PlotLinesHovered] = ImVec4(0.95f, 0.84f, 0.56f, 1.0f);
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
    ach_icons_vk_down();
    ImGui_ImplVulkan_Shutdown();
    g_vk_ok = 0;
    g_font_scale = 0;
    g_title_font = nullptr;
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
    ii.DescriptorPoolSize = 128;
    ii.MinImageCount = 2;
    ii.ImageCount = 6;   // vertex buffers rotate per recorded frame: more than gfx_present.c's 4 frames in flight
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.UseDynamicRendering = true;
    g_vk_fmt = t->format;
    ii.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_vk_fmt;
    if (!ImGui_ImplVulkan_Init(&ii)) return 0;
    ach_icons_vk_up(t->phys, t->device, t->queue_family, t->queue);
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
    g_title_font = nullptr;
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
    uint64_t sizes[N] = {};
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
        sizes[i] = size;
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
    // Native-size header title font so UI_MENU_TITLE is not upscaled from the 26 px body font.
    const float title_px = floorf(26.0f * 1.45f * scale + 0.5f);
    ImVector<ImWchar> title_ranges;
    {
        ImFontGlyphRangesBuilder tb;
        tb.AddText(menu_text(UI_MENU_TITLE));
        tb.BuildRanges(&title_ranges);
    }
    ImFontConfig tfc;
    tfc.FontDataOwnedByAtlas = false;
    g_title_font = fa->AddFontFromMemoryTTF((void *)roboto_ttf, (int)sizeof roboto_ttf, title_px, &tfc,
                                            title_ranges.Data);
    for (int i = 0; i < N; i++) {
        if (!strcmp(kCjk[i].lang, lang) && data[i]) {
            ImFontConfig tmc;
            tmc.MergeMode = true;
            tmc.FontDataOwnedByAtlas = false;
            fa->AddFontFromMemoryTTF(data[i], (int)sizes[i], title_px, &tmc, title_ranges.Data);
        }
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
    ach_sound_shutdown();
    if (g_ctx_ok) vk_down();
}

// ---- test hooks
// TOTK_MENU_TEST=<frame>[:<frames per page>]: at that presented frame the menu opens on its first tab; each tab stays
// <frames per page> frames (default 30) and its last frame's swapchain image goes to TOTK_MENU_TEST_DIR (default: the
// working directory) as menu-test-<frame>-<page>.png; after the last tab the menu closes.
// TOTK_MENU_TEST_SET=<frame>:<key>=<value>[,<key>=<value>...][;<frame>:...]: cfg_set of each key (TOTK_ prefix
// optional) at that presented frame; changes live settings with no input, menu open or not. totk.ini is written only by
// the pseudo-key SAVE=1 (cfg_save, as a row change does; a failed write shows the menu's save note).
enum { TEST_PAGE_FRAMES = 30, TEST_SETS = 16 };
struct TestSet { uint64_t frame; char key[64], value[64]; };
static struct {
    int parsed;
    uint64_t at;
    uint64_t per_page;
    uint64_t opened;
    int page;
    TestSet sets[TEST_SETS];
    int n_sets, next_set;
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
    while (s && *s) {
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

// ---- GPU list
enum { MAX_GPUS = 8 };
static char g_gpu_names[MAX_GPUS][VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
static int g_gpu_n = -1;

static void list_gpus(VkInstance inst) {
    if (g_gpu_n >= 0) return;
    VkPhysicalDevice pd[MAX_GPUS];
    uint32_t n = MAX_GPUS;
    if (vkEnumeratePhysicalDevices(inst, &n, pd) < 0) n = 0;
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd[i], &p);
        snprintf(g_gpu_names[i], sizeof g_gpu_names[i], "%s", p.deviceName);
    }
    g_gpu_n = (int)n;
}

int menu_gpu_count(void) { return g_gpu_n > 0 ? g_gpu_n : 0; }
const char *menu_gpu_name(int i) { return i >= 0 && i < g_gpu_n ? g_gpu_names[i] : ""; }

// ---- RomFS folder completion worker (aspect layouts & prompts)
enum { SETTLE_NS = 1500000000 };
static struct {
    PlatMutex lock;
    PlatCond wake;
    bool started, active;
    unsigned serial, result_serial, w, h;
    const char *want;
    int missing;
} g_folder_check = {PLAT_MUTEX_INIT, PLAT_COND_INIT, false, false, 0, 0, 0, 0, nullptr, 0};

static void folders_check_worker(void *) {
    plat_mutex_lock(&g_folder_check.lock);
    for (;;) {
        while (!g_folder_check.active) plat_cond_wait(&g_folder_check.wake, &g_folder_check.lock);
        unsigned serial = g_folder_check.serial, w = g_folder_check.w, h = g_folder_check.h;
        const char *want = g_folder_check.want;
        plat_mutex_unlock(&g_folder_check.lock);
        int missing = romfs_folders_missing(w, h, want);
        plat_mutex_lock(&g_folder_check.lock);
        if (serial != g_folder_check.serial) continue;
        g_folder_check.missing = missing;
        g_folder_check.result_serial = serial;
        if (!missing) g_folder_check.active = false;
        uint64_t next = plat_now_ns() + 1000000000ull;
        while (g_folder_check.active && serial == g_folder_check.serial) {
            uint64_t at = plat_now_ns();
            if (at >= next) break;
            plat_cond_wait_ns(&g_folder_check.wake, &g_folder_check.lock, next - at);
        }
    }
}

static void folders_check_cancel(void) {
    plat_mutex_lock(&g_folder_check.lock);
    g_folder_check.serial++;
    g_folder_check.active = false;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
}

static bool folders_check_begin(unsigned w, unsigned h, const char *want) {
    plat_mutex_lock(&g_folder_check.lock);
    if (!g_folder_check.started) {
        if (!plat_thread_spawn(folders_check_worker, nullptr, "folder-check", 0)) {
            plat_mutex_unlock(&g_folder_check.lock);
            rt_log("menu: could not start the folder completion worker");
            return false;
        }
        g_folder_check.started = true;
    }
    g_folder_check.serial++;
    g_folder_check.w = w, g_folder_check.h = h, g_folder_check.want = want;
    g_folder_check.active = true;
    plat_cond_signal(&g_folder_check.wake);
    plat_mutex_unlock(&g_folder_check.lock);
    return true;
}

static struct {
    unsigned seen;
    char request[160];
    unsigned w, h;
    const char *want;
    int missing;
    uint64_t at;
    char asked[160];
    int started;
    uint64_t check_at;
} g_folders = {~0u, "", 0, 0, nullptr, 0, 0, "", 0, 0};

static void folders_start(void) {
    g_folders.at = 0;
    snprintf(g_folders.asked, sizeof g_folders.asked, "%s", g_folders.request);
    g_folders.started = romfs_folders_prepare(g_folders.w, g_folders.h, g_folders.want) ? 1 : -1;
    if (g_folders.started > 0 && !folders_check_begin(g_folders.w, g_folders.h, g_folders.want))
        g_folders.started = -1;
    g_folders.check_at = plat_now_ns() + 1000000000ull;
}

static int folders_tick(bool now) {
    if (g_mode == MENU_CONFIG) return 0;
    unsigned v = cfg_version();
    if (v != g_folders.seen) {
        g_folders.seen = v;
        const char *layout = cfg_value("TOTK_PAD_LAYOUT");
        int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout);
        if (pick == PROMPTS_AUTO) pick = romfs_prompts_pick();
        const char *want = input_prompts_folder(pick, layout);
        unsigned s[2] = {0, 0};
        if (!cfg_screen_size(s)) cfg_display_size("TOTK_OUTPUT_RES", s);
        char request[sizeof g_folders.request];
        snprintf(request, sizeof request, "%ux%u|%s|%s", s[0], s[1], cfg_value("TOTK_HUD_WIDTH"), want ? want : "");
        if (strcmp(request, g_folders.request)) {
            folders_check_cancel();
            snprintf(g_folders.request, sizeof g_folders.request, "%s", request);
            unsigned w = s[0], h = s[1];
            g_folders.w = w, g_folders.h = h, g_folders.want = want;
            g_folders.missing = w && h ? romfs_folders_missing(w, h, want) : 0;
            g_folders.at = g_folders.missing && strcmp(request, g_folders.asked) && romfs_folders_can_prepare()
                               ? plat_now_ns() + SETTLE_NS : 0;
            if (g_folders.missing && !strcmp(request, g_folders.asked) && g_folders.started > 0 &&
                !folders_check_begin(w, h, want))
                g_folders.started = -1;
        }
    }
    if (!now && g_folders.missing && g_folders.started > 0 &&
        !strcmp(g_folders.asked, g_folders.request) && plat_now_ns() >= g_folders.check_at) {
        if (plat_mutex_trylock(&g_folder_check.lock)) {
            if (g_folder_check.result_serial == g_folder_check.serial) g_folders.missing = g_folder_check.missing;
            plat_mutex_unlock(&g_folder_check.lock);
            g_folders.check_at = plat_now_ns() + 1000000000ull;
        }
    }
    if (!g_folders.at || (!now && plat_now_ns() < g_folders.at)) return g_folders.at != 0;
    folders_start();
    return 0;
}

int menu_folders_missing(void) { return g_folders.missing; }

int menu_folders_state(int need) {
    if (!(g_folders.missing & need)) return 0;
    if (g_folders.at) return 1;
    return g_folders.started && !strcmp(g_folders.asked, g_folders.request) ? g_folders.started : 0;
}

void menu_folders_retry(const char *id, int need) {
    if (menu_folders_state(need) < 0 && opt_button(id, UI_MENU_PREPARE_RETRY, UI_MENU_PREPARE_RETRY_DESC))
        folders_start();
}

extern "C" int menu_config_flush(void) {
    folders_tick(true);
    opt_save_tick(1);
    return cfg_save();
}

// ---- shared helpers for tabs
const char *menu_present_name(const char *mode) {
    static const struct { const char *mode; UiTextId name; } names[] = {
        {"mailbox", UI_MENU_PRESENT_MAILBOX}, {"fifo", UI_MENU_PRESENT_VSYNC}, {"immediate", UI_MENU_PRESENT_IMMEDIATE},
    };
    for (const auto &n : names)
        if (!strcmp(n.mode, mode)) return menu_text(n.name);
    return nullptr;
}

const char *menu_present_note(void) {
    const char *got = gfx_window_present_mode(), *name = menu_present_name(got);
    if (!*got || !strcmp(got, cfg_value("TOTK_VK_PRESENT")) || !name) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PRESENT_IN_USE), name);
    return note;
}

void menu_action_done(uint64_t &until, int &result, bool ok) {
    until = plat_now_ns() + 3000000000ull;
    result = ok ? 1 : -1;
}

const char *menu_action_value(uint64_t until, int result, UiTextId done_text) {
    if (!result || plat_now_ns() > until) return "";
    return menu_text(result > 0 ? done_text : UI_MENU_ACTION_FAILED);
}

static int key_action(const InputMap *m, int key) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        uint8_t keys[INPUT_BINDING_MAX];
        int n = input_map_keys_of(m, a, keys, INPUT_BINDING_MAX);
        for (int i = 0; i < n; i++)
            if (keys[i] == key) return a;
    }
    return -1;
}

int menu_key_taken_note(const char *setting, char *note, size_t size) {
    const char *cur = cfg_value(setting);
    if (!cur || !*cur) return 0;
    InputMap m;
    input_map_snapshot(&m);
    char buf[256];
    snprintf(buf, sizeof buf, "%s", cur);
    for (char *save = NULL, *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        char *e = tok + strlen(tok);
        while (e > tok && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
        if (!*tok || !strcasecmp(tok, "none")) continue;
        int k = input_key_id(tok);
        if (k == KEY_NONE) continue;
        int a = key_action(&m, k);
        if (a >= 0 && input_action_name(a)) {
            snprintf(note, size, menu_text(UI_MENU_WALK_KEY_TAKEN), input_action_name(a));
            return 1;
        }
    }
    return 0;
}

bool g_modal;
static bool g_restart_rebuild;

void menu_go_to(int tab, const char *key) {
    if (!tab_visible(tab)) return;
    g_tab_request = tab;
    if (key && key[0]) opt_focus_key(key);
}

void menu_open_restart_popup(bool rebuild, bool footer, bool profiles) {
    g_restart_rebuild = rebuild;
    if (profiles) g_open_restart_profiles = true;
    else if (footer) g_open_restart_footer = true;
    else g_open_restart = true;
}

void menu_request_reset_all(void) { g_open_reset_all = true; }

static void reset_all(void) {
    const char *keys[256 + ACTION_COUNT];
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

static bool tab_has_reset(int tab) {
    return tab == TAB_SCREEN || tab == TAB_SOUND || tab == TAB_CONTROLS || tab == TAB_GAME || tab == TAB_ADVANCED;
}

static void reset_tab(int tab) {
    const char *const *ptr = nullptr;
    const char *buf[128];
    int n = 0;
    switch (tab) {
    case TAB_SCREEN: n = tab_screen_keys(&ptr); break;
    case TAB_SOUND: n = tab_sound_keys(&ptr); break;
    case TAB_CONTROLS:
        n = tab_controls_keys(buf, 128);
        ptr = buf;
        break;
    case TAB_GAME: n = tab_game_keys(&ptr); break;
    case TAB_ADVANCED: n = tab_advanced_keys(&ptr); break;
    default: return;
    }
    int done = n > 0 && ptr ? cfg_reset(ptr, n) : 0;
    opt_save_soon();
    rt_log("menu: reset %d settings in tab %d to their defaults", done, tab);
}

static void restart_confirm(bool footer = false, bool profiles = false) {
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
    bool saving = menu_save_busy();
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
        if (g_restart_rebuild) cheats_rebuild_allow();
        gfx_window_request_restart();
    }
    ImGui::EndDisabled();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
        close = true;
    if (close) {
        ImGui::CloseCurrentPopup();
        g_restart_rebuild = false;
        if (!footer) opt_focus_key(profiles ? "##profiles" : "##restart");
    }
    ImGui::EndPopup();
}

static void reset_modal(const char *popup_id, UiTextId prompt_id, bool all) {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(popup_id, nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize))
        return;
    g_modal = true;
    ImGui::TextUnformatted(menu_text(prompt_id));
    ImGui::Spacing();
    const char *yes = menu_text(UI_MENU_RESET_YES), *no = menu_text(UI_MENU_RESET_NO);
    const ImGuiStyle &st = ImGui::GetStyle();
    float bw = fmaxf(ImGui::CalcTextSize(yes).x, ImGui::CalcTextSize(no).x) + st.FramePadding.x * 4;
    bool close = false;
    if (ImGui::Button(no, ImVec2(bw, 0))) close = true;
    if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    if (ImGui::Button(yes, ImVec2(bw, 0))) {
        if (all) reset_all();
        else reset_tab(g_tab);
        close = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
        close = true;
    if (close) {
        ImGui::CloseCurrentPopup();
        if (all) opt_focus_key("##reset");
    }
    ImGui::EndPopup();
}

static const UiTextId kTabNames[TAB_COUNT] = {
    UI_MENU_TAB_GAME,     UI_MENU_TAB_ACHIEVEMENTS, UI_MENU_TAB_SCREEN, UI_MENU_TAB_SOUND,
    UI_MENU_TAB_CONTROLS, UI_MENU_TAB_MODS,         UI_MENU_TAB_CHEATS, UI_MENU_TAB_AMIIBO,
    UI_MENU_TAB_ADVANCED,
};
static const char *const kTabIds[TAB_COUNT] = {
    "##game", "##achievements", "##screen", "##sound", "##controls", "##mods", "##cheats", "##amiibo", "##advanced",
};

static bool run_tab_rows(int tab, float scale, const updates::State &u) {
    bool rebuild = false;
    switch (tab) {
    case TAB_SCREEN: tab_screen_rows(scale); break;
    case TAB_SOUND: tab_sound_rows(scale); break;
    case TAB_CONTROLS: tab_controls_rows(scale); break;
    case TAB_GAME: tab_game_rows(scale, u); break;
    case TAB_MODS: tab_mods_rows(scale); break;
    case TAB_CHEATS:
        tab_cheats_toolbar(scale);
        rebuild = tab_cheats_rows(scale);
        break;
    case TAB_ADVANCED: tab_advanced_rows(scale); break;
    default: break;
    }
    return rebuild;
}

static void layout_menu(uint32_t w, uint32_t h, float scale, const updates::State &u) {
    if (!tab_visible(g_tab)) g_tab = first_visible_tab();
    bool is_cfg = g_mode == MENU_CONFIG;
    if (!is_cfg) {
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(0, 0, 0, 120));
        float ww = fminf(w * 0.90f, 1460 * scale), wh = fminf(h * 0.88f, 860 * scale);
        ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(ww, wh), ImGuiCond_Always);
    } else {
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2((float)w, (float)h), ImGuiCond_Always);
    }
    ImGuiWindowFlags wflags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                              ImGuiWindowFlags_NoScrollWithMouse;
    if (is_cfg) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.071f, 0.067f, 0.063f, 1.0f));
    }
    ImGui::Begin("##menu", nullptr, wflags);
    if (is_cfg) {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    ImGuiIO &io = ImGui::GetIO();
    const ImGuiStyle &st = ImGui::GetStyle();
    bool has_pad = (io.BackendFlags & ImGuiBackendFlags_HasGamepad) != 0;
    bool installing = g_installing.load();
    bool modal_now = g_modal || binds_modal() || installing || osk_is_open();
    g_modal = false;

    // Ctrl+F focuses the global search bar
    if (!modal_now && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) g_focus_search = true;

    // ---- Header: Title | Search bar (aligned to middlebar left edge) + [All | Section] | Version
    char game[16], version[96];
    snprintf(game, sizeof game, "%d.%d.%d", rt_game_version / 100, rt_game_version / 10 % 10, rt_game_version % 10);
    snprintf(version, sizeof version, menu_text(UI_MENU_VERSION), rt_port_version, game);
    float ver_w = ImGui::CalcTextSize(version).x;
    const char *title = menu_text(UI_MENU_TITLE);
    float win_inner = ImGui::GetContentRegionAvail().x;

    // Compute sidebar width before header and footer so search aligns with middlebar and Reset matches sidebar
    float sidebar_w = 220 * scale;
    float badge_w = ImGui::CalcTextSize("999").x;
    for (int k = 0; k < TAB_COUNT; k++) {
        if (!tab_visible(k)) continue;
        float tw = ImGui::CalcTextSize(menu_text(kTabNames[k])).x + badge_w + 68 * scale;
        if (tw > sidebar_w) sidebar_w = tw;
    }
    float reset_w = ImGui::CalcTextSize(menu_text(UI_MENU_RESET_TAB)).x + st.FramePadding.x * 2 + 8 * scale;
    if (reset_w > sidebar_w) sidebar_w = reset_w;
    sidebar_w = fminf(sidebar_w, win_inner * 0.30f);

    ImVec2 hdr_p = ImGui::GetCursorScreenPos();
    float hdr_h = ImGui::GetFrameHeight();
    float fs = ImGui::GetFontSize();
    ImFont *tf = g_title_font ? g_title_font : ImGui::GetFont();
    float tf_w = tf->CalcTextSizeA(tf->FontSize, FLT_MAX, 0, title).x;
    float title_fs = fmaxf(fs, fminf(tf->FontSize, tf->FontSize * (sidebar_w - 6 * scale) / fmaxf(1.0f, tf_w)));
    ImGui::GetWindowDrawList()->AddText(tf, title_fs,
                                        ImVec2(floorf(hdr_p.x + 0.5f), floorf(hdr_p.y + (hdr_h - title_fs) * 0.5f + 0.5f)),
                                        IM_COL32(220, 184, 108, 255), title);
    ImGui::Dummy(ImVec2(sidebar_w, hdr_h));

    char search_hint[192];
    snprintf(search_hint, sizeof search_hint, "%s (%s)", menu_text(UI_MENU_SEARCH_HINT),
             has_pad ? pad_short_label(PAD_ZL) : "Ctrl+F");
    float search_x = st.WindowPadding.x + sidebar_w + 12 * scale;
    float middle_w = (win_inner - sidebar_w - 12 * scale) * 0.60f;
    const char *lbl_all = menu_text(UI_MENU_SEARCH_ALL);
    const char *lbl_tab = menu_text(UI_MENU_SEARCH_TAB);
    float half_w = fmaxf(ImGui::CalcTextSize(lbl_all).x, ImGui::CalcTextSize(lbl_tab).x) + 22 * scale;
    float seg_w = floorf(half_w * 2 + 6 * scale);
    float clear_w = g_search[0] ? (hdr_h + 4 * scale) : 0.0f;
    float gap = 8 * scale;
    float input_w = fmaxf(100 * scale, middle_w - clear_w - gap - seg_w);

    ImGui::SameLine(search_x);
    if (g_focus_search) {
        ImGui::SetKeyboardFocusHere();
        g_focus_search = false;
    }
    ImGui::SetNextItemWidth(input_w);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.047f, 0.047f, 0.045f, 0.95f));
    osk_input_text("##search", search_hint, g_search, sizeof g_search, menu_text(UI_MENU_SEARCH_TITLE));
    ImGui::PopStyleColor();
    bool search_active = ImGui::IsItemActive();
    bool search_focused = search_active || ImGui::IsItemFocused();
    if (g_search[0]) {
        ImGui::SameLine(0, 4 * scale);
        if (ImGui::Button("x##clear_search", ImVec2(hdr_h, hdr_h))) g_search[0] = 0;
    }
    ImGui::SameLine(0, gap);
    ImVec2 seg_p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    bool seg_clicked = ImGui::InvisibleButton("##scope_toggle", ImVec2(seg_w, hdr_h), ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    bool seg_hov = ImGui::IsItemHovered();
    bool seg_foc = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
    if (seg_clicked) {
        if (GImGui->ActiveIdSource == ImGuiInputSource_Mouse) {
            g_search_all = io.MousePos.x < seg_p.x + seg_w * 0.5f;
        } else {
            g_search_all = !g_search_all;
        }
    } else if (seg_foc) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false))
            g_search_all = true;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false))
            g_search_all = false;
    }
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        float tr = st.FrameRounding;
        dl->AddRectFilled(seg_p, ImVec2(seg_p.x + seg_w, seg_p.y + hdr_h), IM_COL32(12, 12, 11, 240), tr);
        dl->AddRect(seg_p, ImVec2(seg_p.x + seg_w, seg_p.y + hdr_h),
                    seg_foc ? IM_COL32(220, 184, 108, 220) : IM_COL32(255, 255, 255, seg_hov ? 64 : 36), tr, 0,
                    seg_foc ? 1.5f : 1.0f);
        float inset = 3 * scale;
        float tw = (seg_w - inset * 2) * 0.5f;
        float tx = g_search_all ? seg_p.x + inset : seg_p.x + inset + tw;
        float hr = fmaxf(2.0f, tr - 2 * scale);
        dl->AddRectFilled(ImVec2(tx, seg_p.y + inset), ImVec2(tx + tw, seg_p.y + hdr_h - inset),
                          IM_COL32(51, 51, 48, 240), hr);
        dl->AddRect(ImVec2(tx, seg_p.y + inset), ImVec2(tx + tw, seg_p.y + hdr_h - inset),
                    IM_COL32(220, 184, 108, 190), hr, 0, 1.0f);
        ImVec2 all_sz = ImGui::CalcTextSize(lbl_all);
        ImVec2 tab_sz = ImGui::CalcTextSize(lbl_tab);
        float ty = seg_p.y + (hdr_h - fs) * 0.5f;
        ImU32 c_on = IM_COL32(243, 240, 232, 255), c_off = IM_COL32(153, 153, 148, 255);
        dl->AddText(ImVec2(seg_p.x + inset + (tw - all_sz.x) * 0.5f, ty), g_search_all ? c_on : c_off, lbl_all);
        dl->AddText(ImVec2(seg_p.x + inset + tw + (tw - tab_sz.x) * 0.5f, ty), g_search_all ? c_off : c_on, lbl_tab);
    }

    if (ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - st.WindowPadding.x - ver_w >
        ImGui::GetItemRectMax().x + 16 * scale) {
        ImGui::SameLine(ImGui::GetWindowWidth() - st.WindowPadding.x - ver_w);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", version);
    }
    ImGui::Separator();

    bool typing = io.WantTextInput || search_active || osk_is_open();
    ImGui::BeginDisabled(installing);

    if (!modal_now && !typing) {
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2, false))
            osk_open(g_search, sizeof g_search, menu_text(UI_MENU_SEARCH_TITLE));
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2, false))
            g_search_all = !g_search_all;
    }

    int step = installing || modal_now || typing                                                        ? 0
             : ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) ? 1
             : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) ? -1
                                                                                                         : 0;
    if (step) {
        g_tab_request = next_visible_tab(g_tab, step);
        if (g_search[0] && g_search_all) g_search_all = false;
    }
    if (g_tab_request >= 0 && tab_visible(g_tab_request)) {
        g_tab = g_tab_request;
        g_focus_page = g_tab_request;
        g_tab_request = -1;
    }
    if (g_focus_page == g_tab) {
        opt_focus_first();
        g_focus_page = -1;
    }

    // Compute per-tab search match counts for sidebar badges when searching
    int match_counts[TAB_COUNT] = {};
    bool searching = g_search[0] != 0;
    if (searching) {
        opt_set_filter(g_search);
        for (int k = 0; k < TAB_COUNT; k++) {
            if (!tab_visible(k)) continue;
            if (k == TAB_AMIIBO) {
                match_counts[k] = opt_text_matches_filter("Amiibo", "NFC", nullptr);
                continue;
            }
            if (k == TAB_ACHIEVEMENTS) {
                match_counts[k] = opt_text_matches_filter(menu_text(UI_MENU_TAB_ACHIEVEMENTS),
                                                          menu_text(UI_ACH_ENABLE), "Achievements");
                continue;
            }
            opt_set_count_only(1);
            run_tab_rows(k, scale, u);
            opt_set_count_only(0);
            match_counts[k] = opt_take_match_count();
        }
    } else {
        opt_set_filter(nullptr);
    }

    bool save_failed = !cfg_last_save_ok();
    float bottom = ImGui::GetFrameHeight() + st.ItemSpacing.y * 2 +
                   (save_failed ? ImGui::GetTextLineHeightWithSpacing() : 0);
    float body_h = fmaxf(120 * scale, ImGui::GetContentRegionAvail().y - bottom);

    // ---- Body: Left vertical sidebar + Right content area
    bool global_search = searching && g_search_all;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.047f, 0.047f, 0.045f, 0.95f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * scale, 10 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, 6 * scale));
    ImGui::BeginChild("##sidebar", ImVec2(sidebar_w, body_h), ImGuiChildFlags_Borders);
    ImGui::PopStyleColor();
    for (int k = 0; k < TAB_COUNT; k++) {
        if (!tab_visible(k)) continue;
        if (k == TAB_SCREEN || k == TAB_MODS) {
            ImVec2 sp = ImGui::GetCursorScreenPos();
            float sw = ImGui::GetContentRegionAvail().x;
            float sy = sp.y + 4 * scale;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(sp.x + 8 * scale, sy), ImVec2(sp.x + sw - 8 * scale, sy),
                                                IM_COL32(255, 255, 255, 28), 1.0f);
            ImGui::Dummy(ImVec2(sw, 9 * scale));
        }
        bool active = !global_search && g_tab == k;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float bw = ImGui::GetContentRegionAvail().x;
        float bh = floorf(ImGui::GetFontSize() * 1.95f);
        ImGui::PushID(k);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
        bool clicked = ImGui::InvisibleButton("##nav", ImVec2(bw, bh), ImGuiButtonFlags_EnableNav);
        ImGui::PopStyleColor();
        bool hov = ImGui::IsItemHovered(), foc = ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        ImU32 bg = active ? IM_COL32(51, 51, 48, 220) : (hov || foc) ? IM_COL32(255, 255, 255, 16) : IM_COL32(0, 0, 0, 0);
        if (bg) dl->AddRectFilled(p, ImVec2(p.x + bw, p.y + bh), bg, 7 * scale);
        if (active || foc)
            dl->AddRect(p, ImVec2(p.x + bw, p.y + bh), IM_COL32(220, 184, 108, active ? 190 : 120), 7 * scale, 0,
                        active ? 1.5f : 1.0f);
        ImU32 tc = active || hov || foc ? IM_COL32(243, 240, 232, 255) : IM_COL32(198, 196, 190, 255);
        float ty = p.y + (bh - ImGui::GetFontSize()) * 0.5f;
        char cnt[16];
        float cw = 0;
        bool has_dot = !searching && k == TAB_GAME && u.phase == updates::Available;
        if (searching) {
            snprintf(cnt, sizeof cnt, "%d", match_counts[k]);
            cw = ImGui::CalcTextSize(cnt).x;
        }
        float right_reserve = searching ? (cw + 22 * scale) : (has_dot ? 24 * scale : 12 * scale);
        ImVec4 clip(p.x + 12 * scale, p.y, p.x + bw - right_reserve, p.y + bh);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + 12 * scale, ty), tc, menu_text(kTabNames[k]),
                    nullptr, 0, &clip);
        if (searching) {
            dl->AddText(ImVec2(p.x + bw - 12 * scale - cw, ty),
                        match_counts[k] > 0 ? IM_COL32(220, 184, 108, 255) : IM_COL32(130, 130, 126, 140), cnt);
        } else if (has_dot) {
            float rad = 0.22f * ImGui::GetFontSize();
            dl->AddCircleFilled(ImVec2(p.x + bw - 14 * scale, p.y + bh * 0.5f), rad, IM_COL32(220, 184, 108, 255));
        }
        if (clicked) {
            g_tab = k;
            if (searching && g_search_all) g_search_all = false;
            else opt_focus_first();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);

    ImGui::SameLine(0, 12 * scale);
    ImGui::BeginGroup();
    opt_reserve_bottom(bottom);
    if (global_search) {
        opt_begin("##search_all", scale);
        opt_set_filter(g_search);
        int total_drawn = 0;
        for (int k = 0; k < TAB_COUNT; k++) {
            if (!tab_visible(k)) continue;
            if (k == TAB_AMIIBO) {
                if (match_counts[k] > 0) {
                    opt_search_section(menu_text(kTabNames[k]));
                    if (opt_button("##jump_amiibo", UI_MENU_SEARCH_AMIIBO_JUMP, UI_MENU_TAB_AMIIBO)) {
                        g_tab = TAB_AMIIBO;
                        g_search_all = false;
                    }
                    total_drawn++;
                }
                continue;
            }
            if (k == TAB_ACHIEVEMENTS) {
                if (match_counts[k] > 0) {
                    opt_search_section(menu_text(kTabNames[k]));
                    if (opt_button("##jump_ach", UI_ACH_ENABLE, UI_ACH_ENABLE_DESC)) {
                        g_tab = TAB_ACHIEVEMENTS;
                        g_search_all = false;
                    }
                    total_drawn++;
                }
                continue;
            }
            opt_search_section(menu_text(kTabNames[k]));
            ImGui::PushID(k);
            if (run_tab_rows(k, scale, u)) menu_open_restart_popup(true);
            ImGui::PopID();
        }
        total_drawn += opt_drawn_count();
        if (!total_drawn) {
            opt_set_filter(nullptr);
            opt_text(UI_MENU_SEARCH_NONE);
        }
        opt_set_filter(nullptr);
        opt_end();
    } else if (g_tab == TAB_AMIIBO) {
        tab_amiibo(scale);
    } else if (g_tab == TAB_ACHIEVEMENTS) {
        tab_achievements(scale);
    } else {
        opt_begin(kTabIds[g_tab], scale);
        opt_set_filter(g_search);
        if (run_tab_rows(g_tab, scale, u)) menu_open_restart_popup(true);
        if (searching && !opt_drawn_count()) {
            opt_set_filter(nullptr);
            opt_text(UI_MENU_SEARCH_NONE);
        }
        opt_set_filter(nullptr);
        opt_end();
    }
    ImGui::EndGroup();

    // Shared popups & after-page handlers
    binds_after_page();
    tab_mods_after_page();
    if (g_open_restart) { g_open_restart = false; ImGui::OpenPopup("##restart_confirm"); }
    if (g_open_restart_footer) { g_open_restart_footer = false; ImGui::OpenPopup("##footer_restart"); }
    if (g_open_restart_profiles) { g_open_restart_profiles = false; ImGui::OpenPopup("##profiles"); }
    if (g_open_reset_tab) { g_open_reset_tab = false; ImGui::OpenPopup("##reset_tab_confirm"); }
    if (g_open_reset_all) { g_open_reset_all = false; ImGui::OpenPopup("##reset_confirm"); }
    restart_confirm(false, false);
    restart_confirm(true, false);
    restart_confirm(false, true);
    reset_modal("##reset_tab_confirm", UI_MENU_RESET_TAB_CONFIRM, false);
    reset_modal("##reset_confirm", UI_MENU_RESET_CONFIRM, true);

    // ---- Footer
    ImGui::Spacing();
    if (save_failed)
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s", menu_text(UI_MENU_SAVE_FAILED));
    bool can_reset = !global_search && tab_has_reset(g_tab);
    ImGui::BeginDisabled(!can_reset);
    if (ImGui::Button(menu_text(UI_MENU_RESET_TAB), ImVec2(sidebar_w, 0))) g_open_reset_tab = true;
    ImGui::EndDisabled();
    float footer_left_end = ImGui::GetItemRectMax().x;
    float footer_y = ImGui::GetItemRectMin().y;

    float right_buttons_x = 0.0f;
    if (is_cfg) {
        const char *play = menu_text(UI_CONFIG_PLAY), *close = menu_text(UI_CONFIG_CLOSE);
        float labels = ImGui::CalcTextSize(play).x + ImGui::CalcTextSize(close).x;
        float avail = ImGui::GetContentRegionAvail().x - st.ItemSpacing.x;
        float pad = fminf(st.FramePadding.x * 4, fmaxf(0, avail * 0.25f));
        right_buttons_x = ImGui::GetWindowWidth() - st.WindowPadding.x - labels - pad * 2 - st.ItemSpacing.x;
        ImGui::SameLine(right_buttons_x);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.20f, 0.19f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.26f, 0.25f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.31f, 0.31f, 0.29f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.86f, 0.72f, 0.42f, 0.75f));
        if (ImGui::Button(play, ImVec2(ImGui::CalcTextSize(play).x + pad, 0))) {
            if (menu_config_flush()) gfx_window_request_restart();
        }
        ImGui::PopStyleColor(4);
        ImGui::SameLine();
        if (ImGui::Button(close, ImVec2(ImGui::CalcTextSize(close).x + pad, 0))) gfx_window_request_close();
    } else {
        const char *cont = menu_text(UI_MENU_CONTINUE), *restart = menu_text(UI_MENU_RESTART_YES),
                   *quit = menu_text(UI_MENU_QUIT);
        float labels = ImGui::CalcTextSize(cont).x + ImGui::CalcTextSize(restart).x + ImGui::CalcTextSize(quit).x;
        float avail = ImGui::GetContentRegionAvail().x - st.ItemSpacing.x * 2;
        float pad = fminf(st.FramePadding.x * 4, fmaxf(0, (avail - labels) / 3));
        right_buttons_x = ImGui::GetWindowWidth() - st.WindowPadding.x - labels - pad * 3 - st.ItemSpacing.x * 2;
        ImGui::SameLine(right_buttons_x);
        if (ImGui::Button(cont, ImVec2(ImGui::CalcTextSize(cont).x + pad, 0))) set_open(0);
        ImGui::SameLine();
        if (ImGui::Button(restart, ImVec2(ImGui::CalcTextSize(restart).x + pad, 0)))
            menu_open_restart_popup(false, true, false);
        ImGui::SameLine();
        if (ImGui::Button(quit, ImVec2(ImGui::CalcTextSize(quit).x + pad, 0))) gfx_window_request_close();
    }
    if (has_pad) {
        char legend[192];
        snprintf(legend, sizeof legend, menu_text(UI_MENU_PAD_HINT), pad_short_label(PAD_L), pad_short_label(PAD_R),
                 pad_short_label(PAD_ZL), pad_short_label(PAD_ZR));
        float lw = ImGui::CalcTextSize(legend).x;
        float right_edge = ImGui::GetWindowPos().x + right_buttons_x;
        float room = right_edge - footer_left_end;
        if (room > lw + 32 * scale) {
            float lx = footer_left_end + (room - lw) * 0.5f;
            float ly = footer_y + (ImGui::GetFrameHeight() - ImGui::GetFontSize()) * 0.5f;
            ImGui::GetWindowDrawList()->AddText(ImVec2(lx, ly), ImGui::GetColorU32(ImGuiCol_TextDisabled), legend);
        }
    }
    ImGui::EndDisabled();

    bool was_modal = g_modal || binds_modal() || g_installing.load() || osk_is_open();
    if (!was_modal && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (search_active || search_focused) {
            if (g_search[0]) g_search[0] = 0;
            else ImGui::SetWindowFocus(nullptr);
        } else if (g_search[0]) {
            g_search[0] = 0;
        } else {
            set_open(0);
        }
    } else if (!was_modal && !typing && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        if (g_search[0]) g_search[0] = 0;
        else set_open(0);
    }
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
    const char *pm = menu_present_name(gfx_window_present_mode());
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

static void perf_divider(float scale) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float avail = ImGui::GetContentRegionAvail().x;
    float h = 14 * scale;
    ImGui::Dummy(ImVec2(0, h));
    float x0 = p.x, x1 = p.x + avail, cx = (x0 + x1) * 0.5f, cy = p.y + h * 0.5f;
    float r = 3.0f * scale, gap = r + 6 * scale;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddQuadFilled(ImVec2(cx, cy - r), ImVec2(cx + r, cy), ImVec2(cx, cy + r), ImVec2(cx - r, cy),
                      IM_COL32(220, 184, 108, 220));
    if (cx - gap > x0) {
        dl->AddLine(ImVec2(x0, cy), ImVec2(cx - gap, cy), IM_COL32(220, 184, 108, 95), 1.0f);
        dl->AddLine(ImVec2(cx + gap, cy), ImVec2(x1, cy), IM_COL32(220, 184, 108, 95), 1.0f);
    }
}

static void perf_full_draw(const MenuTarget *t, float scale) {
    float w = (float)t->width;
    PerfStats s;
    perfmon_snapshot(&s);
    ImGui::SetNextWindowPos(ImVec2(w - 12 * scale, 12 * scale), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * scale, 16 * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10 * scale, 6 * scale));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.24f, 0.24f, 0.23f, 0.85f));
    ImGui::Begin("##perf", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings);
    // under the menu while it is open (the settings stay readable), else over everything
    if (g_open.load(std::memory_order_relaxed)) ImGui::BringWindowToDisplayBack(ImGui::GetCurrentWindow());
    else ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImGui::SetWindowFontScale(0.80f);
    const ImVec4 label_c(0.68f, 0.67f, 0.64f, 1.0f), gold_c(0.86f, 0.72f, 0.42f, 1.0f);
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
    ImGui::TextColored(ImVec4(0.88f, 0.87f, 0.83f, 1.0f), "%s", ver);
    ImGui::SetWindowFontScale(0.72f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * scale);
    perf_divider(scale);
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
        perf_label(UI_MENU_OV_GPU, label_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.gpu_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.gpu_temp_c);
        perf_cell(UI_MENU_OV_FMT_POWER, s.gpu_power_w);
        perf_label(UI_MENU_OV_VRAM, label_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.vram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.vram_total_mb));
        perf_cell(UI_MENU_OV_FMT_MHZ, s.gpu_clock_mhz);
        perf_label(UI_MENU_OV_CPU, label_c);
        perf_cell(UI_MENU_OV_FMT_PCT, s.cpu_total_pct);
        perf_cell(UI_MENU_OV_FMT_TEMP, s.cpu_temp_c);
        perf_cell(UI_MENU_OV_GAME_PCT, s.cpu_game_pct);
        perf_label(UI_MENU_OV_RAM, label_c);
        perf_cell(UI_MENU_OV_FMT_GB, perf_gb(s.ram_used_mb));
        perf_cell(UI_MENU_OV_FMT_GB_OF, perf_gb(s.ram_total_mb));
        perf_cell(UI_MENU_OV_GAME_GB, perf_gb(s.ram_game_mb));
        ImGui::TableNextRow(ImGuiTableRowFlags_None, 6 * scale);   // a gap between the machine and the frames
        // the frames: the rate over the last second with the lows over the last ten seconds, then the frame times
        perf_label(UI_MENU_OV_FPS_LABEL, gold_c);
        perf_cell(UI_MENU_OV_FMT_FPS, s.fps);
        perf_cell(UI_MENU_OV_LOW1, s.low1_fps);
        perf_cell(UI_MENU_OV_LOW01, s.low01_fps);
        perf_label(UI_MENU_OV_FRAME_LABEL, gold_c);
        perf_cell(UI_MENU_OV_FRAME_MS, s.frame_ms_avg);
        perf_cell(UI_MENU_OV_MAX_MS, s.frame_ms_max);
        ImGui::TableNextColumn();
        ImGui::EndTable();
    }
    float top = s.frame_ms_max > 50 ? s.frame_ms_max : 50;
    ImGui::Dummy(ImVec2(0, 2 * scale));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.12f, 0.115f, 0.105f, 0.30f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.28f, 0.27f, 0.25f, 0.55f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scale);
    // as wide as the panel the tables size; the plot does not count toward that width, so the panel can still shrink
    ImGuiWindow *win = ImGui::GetCurrentWindow();
    float max_x = win->DC.CursorMaxPos.x;
    ImGui::PlotLines("##ft", s.frame_ms, PERF_HISTORY, 0, nullptr, 0, top, ImVec2(-FLT_MIN, 48 * scale));
    win->DC.CursorMaxPos.x = max_x;
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    ImGui::Dummy(ImVec2(0, 2 * scale));
    // per frame, averaged over the last half second; the labels' column stretches, so the numbers end at the panel's
    // right edge, and the table still asks for no more than its widest label and number
    if (ImGui::BeginTable("##perfw", 2, ImGuiTableFlags_SizingFixedFit)) {
        static const PerfCol c1[] = {{UI_MENU_OV_FMT_MS, 888.88f}, {UI_MENU_OV_PER_FRAME, 888.8f}};
        ImGui::TableSetupColumn("##w0", ImGuiTableColumnFlags_WidthStretch);
        perf_column("##w1", c1, 2);
        perf_label(UI_MENU_OV_REPLAY, label_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.replay_ms);
        perf_label(UI_MENU_OV_GPU_TIME, label_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.gpu_ms);
        perf_label(UI_MENU_OV_PIPE_WAIT, label_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.pipe_wait_ms);
        perf_label(UI_MENU_OV_SHADER_WAIT, label_c);
        perf_cell(UI_MENU_OV_FMT_MS, s.xlate_ms);
        perf_label(UI_MENU_OV_TEX_UPLOADS, label_c);
        perf_cell(UI_MENU_OV_PER_FRAME, s.tex_uploads);
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(0, 4 * scale));
    perf_picture(t, label_c);
    if (s.gpu_name[0]) ImGui::TextDisabled("%s", s.gpu_name);
    if (s.cpu_name[0]) ImGui::TextDisabled("%s", s.cpu_name);
    ImGui::End();
    ImGui::PopStyleColor(1);
    ImGui::PopStyleVar(4);
}

static void perf_draw(const MenuTarget *t, float scale) {
    if (g_perf_mode == 2) return perf_full_draw(t, scale);
    float w = (float)t->width;
    if (!g_perf_mode || !g_perf_text[0]) return;
    // with the menu open: under its window, over the dimming layout_menu drew before
    ImDrawList *dl = g_open.load(std::memory_order_relaxed) ? ImGui::GetBackgroundDrawList() : ImGui::GetForegroundDrawList();
    ImVec2 sz = ImGui::CalcTextSize(g_perf_text);
    float pad_x = 10 * scale, pad_y = 6 * scale, r = 8 * scale;
    ImVec2 p(w - 12 * scale - sz.x - pad_x * 2, 12 * scale);   // the top right corner: the game's HUD leaves it empty
    ImVec2 q(p.x + sz.x + pad_x * 2, p.y + sz.y + pad_y * 2);
    dl->AddRectFilled(p, q, IM_COL32(18, 17, 16, 245), r);
    dl->AddRect(p, q, IM_COL32(61, 61, 59, 217), r, 0, 1.0f);
    dl->AddText(ImVec2(p.x + pad_x, p.y + pad_y), IM_COL32(242, 240, 232, 255), g_perf_text);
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

// Achievement unlock toast card: neutral dark surface, gold border, real RomFS game icon, sound.
static char g_ach_toast_title[256];
static StatsAch g_ach_toast_ach;
static float g_ach_toast_left = 0.0f;
static constexpr float kAchToastDuration = 4.5f;

static bool achievement_toast_live(void) {
    if (g_ach_toast_left > 0.0f) return true;
    StatsView s;
    int i = stats_take_notice(&s);
    if (i < 0 || i >= s.nach || !cfg_bool("TOTK_ACHIEVEMENTS")) return false;
    uint64_t t0 = plat_now_ns();
    g_ach_toast_ach = s.ach[i];
    g_ach_toast_ach.unlocked = 1;   // show full-brightness icon even for TOTK_ACH_DEMO
    ach_title_text(&s, &s.ach[i], g_ach_toast_title, sizeof g_ach_toast_title);
    g_ach_toast_left = kAchToastDuration;
    ach_sound_play(g_ach_toast_ach.is_major ? 1 : 0);
    rt_log("ach: toast trigger %.3f ms (%s)", (plat_now_ns() - t0) / 1e6,
           g_ach_toast_ach.id ? g_ach_toast_ach.id : "?");
    return true;
}

static void toast_draw(const MenuTarget *t, float scale) {
    int id = g_toast_text.load(std::memory_order_acquire);
    uint64_t now = plat_now_ns(), until = g_toast_until.load(std::memory_order_relaxed);
    if (id >= 0 && id < UI_TEXT_COUNT && now < until) {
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
        return;
    }
    if (g_ach_toast_left <= 0.0f || g_open.load(std::memory_order_relaxed)) return;
    if (!cfg_bool("TOTK_ACHIEVEMENTS")) {
        g_ach_toast_left = 0.0f;
        return;
    }
    float elapsed = kAchToastDuration - g_ach_toast_left;
    float a_in = elapsed < 0.25f ? elapsed / 0.25f : 1.0f;
    float a_out = g_ach_toast_left < 0.6f ? g_ach_toast_left / 0.6f : 1.0f;
    float a = fminf(a_in, a_out);
    float slide = (1.0f - a_in) * -14.0f * scale;
    g_ach_toast_left -= fminf(ImGui::GetIO().DeltaTime, 0.1f);

    ImDrawList *dl = ImGui::GetForegroundDrawList();
    ImFont *font = ImGui::GetFont();
    float fs = ImGui::GetFontSize();
    const char *hdr = menu_text(UI_ACH_UNLOCKED);
    ImVec2 hsz = font->CalcTextSizeA(fs * 0.86f, FLT_MAX, 0, hdr);
    ImVec2 tsz = font->CalcTextSizeA(fs * 1.12f, FLT_MAX, 0, g_ach_toast_title);
    float icon_r = 21 * scale;
    float pad_x = 16 * scale, pad_y = 12 * scale, gap = 14 * scale;
    float text_w = fmaxf(hsz.x, tsz.x);
    float w = pad_x + icon_r * 2 + gap + text_w + pad_x + 8 * scale;
    float h = fmaxf(icon_r * 2 + pad_y * 2, hsz.y + tsz.y + 4 * scale + pad_y * 2);
    ImVec2 p(((float)t->width - w) * 0.5f, 36 * scale + slide);
    ImVec2 q(p.x + w, p.y + h);
    dl->AddRectFilled(p, q, IM_COL32(18, 17, 16, (int)(242 * a)), 9 * scale);
    dl->AddRect(p, q, IM_COL32(220, 184, 108, (int)((g_ach_toast_ach.is_major ? 245 : 205) * a)), 9 * scale, 0,
                g_ach_toast_ach.is_major ? 1.8f : 1.3f);
    ach_icon_draw(dl, ImVec2(p.x + pad_x + icon_r, p.y + h * 0.5f), icon_r, &g_ach_toast_ach, a);
    float tx = p.x + pad_x + icon_r * 2 + gap;
    float ty = p.y + (h - (hsz.y + tsz.y + 3 * scale)) * 0.5f;
    dl->AddText(font, fs * 0.86f, ImVec2(tx, ty), IM_COL32(226, 192, 116, (int)(255 * a)), hdr);
    dl->AddText(font, fs * 1.12f, ImVec2(tx, ty + hsz.y + 3 * scale), IM_COL32(246, 242, 232, (int)(255 * a)),
                g_ach_toast_title);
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
    dl->AddRectFilled(p, q, IM_COL32(18, 17, 16, (int)(235 * alpha)), 6 * scale);
    dl->AddRect(p, q, IM_COL32(220, 184, 108, (int)((hover ? 255 : 150) * alpha)), 6 * scale);
    dl->AddText(ImVec2(p.x + pad, p.y + pad), IM_COL32(255, 255, 255, (int)(255 * alpha)), text);
    static bool held;
    bool down = ikb_down(KEY_MOUSE_L);
    if (hover && down && !held) {
        menu_go_to(TAB_GAME, "##channel");
        set_open(1);
        notice_left = 0;
    }
    held = down;
    if (!hover || notice_left > 6.75f) notice_left -= ImGui::GetIO().DeltaTime;
}

static std::atomic<bool> g_travel_screen;
extern "C" void menu_travel_screen(int open) {
    g_travel_screen.store(open != 0, std::memory_order_relaxed);
}

// Follow the actual load, then dissolve over the first destination frames while the game's
// own event fade clears. Input stays live.
static float travel_time(float &opacity) {
    static uint64_t start, fade_at;
    static unsigned exit_frames;
    bool loading = g_travel_screen.load(std::memory_order_relaxed);
    if (!loading && !start) return -1;
    uint64_t now = plat_now_ns();
    if (loading) {
        if (!start) start = now;
        fade_at = 0;
        exit_frames = 0;
    } else {
        // The skip path can still be positioning the player after a long frame. Cover at
        // least six presents and 75 ms, then dissolve over 145 ms while the game continues.
        if (!fade_at) fade_at = now + 75000000;
        if (++exit_frames <= 6 && now > fade_at) fade_at = now;
    }
    float time = (float)((now - start) * 1e-9);
    opacity = fminf(time * 6, 1);
    if (fade_at && now > fade_at) {
        opacity = 1 - (float)(now - fade_at) / 145000000;
        if (opacity <= 0) {
            start = 0;
            return -1;
        }
    }
    return time;
}

static void travel_draw(float t, float fade, float w, float h) {
    ImDrawList *list = ImGui::GetBackgroundDrawList();
    ImVec2 center(w * 0.5f, h * 0.5f);
    float size = fminf(w, h);
    int a = (int)(255 * fade);
    ImU32 top = IM_COL32(12, 32, 47, a), bottom = IM_COL32(20, 98, 92, a);
    list->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(w, h), top, top, bottom, bottom);
    // A soft core and expanding wave fronts behind the flecks. Use a quadratic radius to
    // accelerate into the foreground. Stagger the rays by the golden angle.
    for (int i = 1; i <= 24; i++) {
        float r = i / 24.0f;
        list->AddCircleFilled(center, size * (0.022f + 0.26f * r * r),
                              IM_COL32(135, 255, 226, (int)(fade * (1 - r) * 18)), 64);
    }
    for (int i = 0; i < 5; i++) {
        float u = fmodf(t * 0.56f + i * 0.2f, 1.0f);
        float r = size * (0.02f + 0.65f * u * u);
        int alpha = (int)(fade * u * (1 - u) * 190);
        list->AddCircle(center, r, IM_COL32(106, 250, 217, alpha), 128, size * 0.0012f);
    }
    for (int i = 0; i < 180; i++) {
        float u = fmodf(t * (0.52f + 0.06f * (i % 7)) + i * 0.173f, 1.0f);
        float angle = i * 2.399963f + t * 0.16f;
        float x = cosf(angle) * size, y = sinf(angle) * size;
        float r = 0.02f + u * u, tail = r - 0.055f * u * u;
        int alpha = (int)(fade * u * (1 - u) * 810);
        list->AddLine(ImVec2(center.x + x * tail, center.y + y * tail), ImVec2(center.x + x * r, center.y + y * r),
                      IM_COL32(166, 255, 228, alpha), size * (0.0007f + 0.0012f * u));
    }
}

extern "C" int menu_overlay_frame(uint64_t frame, const MenuTarget *t, const char **shot) {
    *shot = NULL;
    bool is_cfg = g_mode == MENU_CONFIG;
    float opacity = 0;
    float travel = is_cfg ? -1 : travel_time(opacity);
    if (!is_cfg) cheats_frame(frame);   // the data cheats and the buttons of the cheats that need them held
    if (!g_test.parsed) test_parse();
    if (g_test.next_set < g_test.n_sets && frame >= g_test.sets[g_test.next_set].frame) test_apply_sets(frame);
    if (g_perf_save.exchange(0)) cfg_save();
    if (!is_cfg) {
        perf_tick(plat_now_ns(), t);
        amiibo_tick();
    }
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
        if (u.phase == updates::Ready && !menu_save_busy()) gfx_window_request_close();
    }
    if (g_test.at && !g_test.opened && frame >= g_test.at) {
        g_test.opened = frame;
        g_test.page = first_visible_tab();
        g_tab_request = g_test.page;
        if (!open) {
            set_open(1);
            open = true;
        }
    }
    if (!open) {
        // closed: the last change goes to totk.ini now, and the folders it needs start being made
        if (g_save_pending) g_save_pending = opt_save_tick(1) | folders_tick(true);
        if (travel < 0 && !g_perf_mode && !toast_live() && !achievement_toast_live() && notice_left <= 0) {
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
        osk_cancel();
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
    if (travel >= 0) travel_draw(travel, opacity, t->width, t->height);
    int folders_wait = open ? folders_tick(false) : 0;   // before the rows, whose notes it sets
    if (open) {
        layout_menu(t->width, t->height, scale, u);
        osk_draw(scale);
        if (osk_take_confirmed()) opt_focus_first();
    }
    if (!is_cfg) {
        perf_draw(t, scale);
        if (notice_left > 0) update_notice(t, scale, u.version);
        toast_draw(t, scale);
    }
    ImGui::Render();
    if (open) g_save_pending = opt_save_tick(0) | folders_wait;
    g_cost_ns += plat_now_ns() - t0;
    if (g_test.page >= 0 && frame >= g_test.opened + g_test.per_page * (uint64_t)(g_test.page + 1)) {
        static char path[512];   // this frame's image goes to a file; then the next tab, or the menu closes
        const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
        snprintf(path, sizeof path, "%s/menu-test-%llu-%d.png", dir ? dir : ".", (unsigned long long)frame, g_test.page);
        *shot = path;
        int next = g_test.page + 1;
        while (next < TAB_COUNT && !tab_visible(next)) next++;
        if (next >= TAB_COUNT) {
            g_test.page = -1;
            set_open(0);   // the next frame lays out nothing
        } else {
            g_test.page = next;
            g_tab_request = g_test.page;
        }
    }
    if (!*shot && g_ach_toast_left > 0.0f && (kAchToastDuration - g_ach_toast_left) >= 0.5f &&
        cfg_bool("TOTK_ACH_DEMO")) {
        static bool demo_shot_taken = false;
        const char *dir = cfg_get("TOTK_MENU_TEST_DIR");
        if (!demo_shot_taken && dir && *dir) {
            static char demo_path[512];
            snprintf(demo_path, sizeof demo_path, "%s/ach-toast-live.png", dir);
            *shot = demo_path;
            demo_shot_taken = true;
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
