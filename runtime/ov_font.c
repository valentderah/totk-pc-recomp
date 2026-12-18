// Live button prompts: the prompt icons follow the input device without a restart, and prompts already on screen
// change on the next frame.
//
// nn::font rasterizes glyphs on demand through nn::fontll::ScalableFontEngine (exported by sdk, called through main's
// imports) into a texture cache in guest memory, keyed by character code; laid-out text points at a glyph's cell.
// - The engine's code arguments go through prompt_code, so a glyph rasterized now takes the current style.
// - While the font thread plots (patches-v143.txt set pfont, page +0xf40), every button glyph in the cache is also
//   rasterized in each style; a style change then copies the right one into the glyph's own cell.
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cfg.h"
#include "dispatch.h"
#include "host.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

// The block of the live font (tools/button_icons.py LIVE_STYLES: a style's button glyphs at code + 0x100 * block) for
// the device in use: 0 the game's own (a Nintendo pad), 1 Xbox, 3 PlayStation and 6 Steam Deck on the Nintendo pad
// layout (face buttons named by position), 2, 4 and 7 on the Xbox layout, 5 keyboard and mouse. Without
// romfs-patches-live loaded, always 0. TOTK_PFONT_TEST=2 cycles through the blocks every 2 s.
enum { STYLES = 8, LIVE_BLOCK = 0x100 };

static int live_loaded(void) {
    static int live = -1;
    if (rt_game_version != 143) return 0;   // the engine's places used here are 1.4.3's
    if (live < 0) {
        const char *p = romfs_prompts();
        if (!p) return 0;   // the overlay is not set up yet: ask again
        live = !strcmp(p, "romfs-patches-live");
    }
    return live;
}

// The pad layout in effect: the open gamepad's, else the one the setting picks for a pad without Nintendo labels
static int layout_now(void) {
    int layout = input_pad_layout();
    return layout >= 0 && layout < PAD_LAYOUT_COUNT ? layout : input_pad_layout_pick(cfg_get("TOTK_PAD_LAYOUT"), 0);
}

static int prompt_style(void) {
    static int test = -1;
    if (test < 0) test = getenv("TOTK_PFONT_TEST") ? atoi(getenv("TOTK_PFONT_TEST")) : 0;
    if (!live_loaded()) return 0;
    if (test == 2) return (int)(kern_now_ns() / 2000000000ull % STYLES);
    // button_icons (cfg.c), read again when a setting changed
    static unsigned seen = ~0u;
    static int forced = -1;   // -1 automatic, else PAD_FAMILY_* or 99 for the keyboard
    unsigned ver = cfg_version();
    if (ver != seen) {
        seen = ver;
        const char *v = cfg_get("TOTK_BUTTON_ICONS");
        forced = !v || !*v || !strcmp(v, "auto") ? -1
               : !strcmp(v, "keyboard") ? 99 : !strcmp(v, "xbox") ? PAD_FAMILY_XBOX
               : !strcmp(v, "playstation") ? PAD_FAMILY_PLAYSTATION : !strcmp(v, "nintendo") ? PAD_FAMILY_NINTENDO
               : !strcmp(v, "steamdeck") ? PAD_FAMILY_DECK : -1;
    }
    if (forced == 99 || (forced < 0 && input_kbm_last())) return 5;
    int by_position = layout_now() == PAD_LAYOUT_NINTENDO;
    switch (forced >= 0 ? forced : input_pad_family()) {
    case PAD_FAMILY_DECK: case PAD_FAMILY_STEAM: return by_position ? 6 : 7;   // Valve's names
    case PAD_FAMILY_PLAYSTATION: return by_position ? 3 : 4;
    case PAD_FAMILY_XBOX: return by_position ? 1 : 2;
    default: return 0;   // a Nintendo pad, or none
    }
}

static int is_prompt_code(uint32_t code) { return code >= 0xe040 && code < 0xe100; }

static _Thread_local int forced_style = -1;   // set while pfont rasterizes a glyph in a given style

// The button font's glyph of each Switch button (B_* order); 0 for none
static const uint16_t button_code[B_DOWN + 1] = {
    [B_A] = 0xE040, [B_B] = 0xE041, [B_X] = 0xE042, [B_Y] = 0xE043, [B_STICK_L] = 0xE056, [B_STICK_R] = 0xE057,
    [B_L] = 0xE044, [B_R] = 0xE045, [B_ZL] = 0xE046, [B_ZR] = 0xE047, [B_PLUS] = 0xE04B, [B_MINUS] = 0xE04C,
    [B_LEFT] = 0xE062, [B_UP] = 0xE060, [B_RIGHT] = 0xE063, [B_DOWN] = 0xE061,
};

// A prompt follows the controller bindings (as Savage Wind's do): the glyph of a Switch button becomes the one of the
// button that, by default, sits where the button now bound to it is. Each style's block draws every button by the
// default layout, so that glyph shows the pad button the player presses. Keyboard prompts keep their own (drawn from
// the keys by make_romfs_patches.py --binds).
//
// A block draws the face buttons by one layout: 1, 3 and 6 by position (the Nintendo layout), 2, 4 and 7 by label
// (the Xbox layout), and prompt_style shows it only while that layout is in effect. Its glyphs are looked up in that
// layout, not the one in effect when the game plotted them: a cell held from before the pad was open (no layout yet)
// or from another layout would otherwise keep the other layout's answer, which for face buttons bound away from
// their defaults (bind_X = pad:north on the Xbox layout) names X for Y. The game's own block (0) is shown on either
// layout (a Nintendo pad), so it takes the layout in effect.
static int style_layout(int style) {
    switch (style) {
    case 1: case 3: case 6: return PAD_LAYOUT_NINTENDO;
    case 2: case 4: case 7: return PAD_LAYOUT_XBOX;
    default: return layout_now();
    }
}

static uint32_t follow_binding(uint32_t code, int style) {
    int action = -1;
    for (int a = 0; a <= B_DOWN && action < 0; a++)
        if (button_code[a] == code) action = a;
    if (action < 0) return code;
    int layout = style_layout(style);
    uint8_t now[INPUT_PAD_BINDING_MAX], def[INPUT_PAD_BINDING_MAX];
    if (input_map_pads_of(&input_map, action, layout, now, INPUT_PAD_BINDING_MAX) < 1) return code;
    const InputMap *d = input_map_defaults();
    for (int a = 0; a <= B_DOWN; a++) {
        int n = input_map_pads_of(d, a, layout, def, INPUT_PAD_BINDING_MAX);
        for (int i = 0; i < n; i++)
            if (def[i] == now[0] && button_code[a]) return button_code[a];
    }
    return code;   // a paddle or the touchpad: no glyph of its own
}

// For ov_hudtex.c and ov_diamond.c: the block in use and a button's glyph in a block after the bindings; whether the
// live prompts' folder is loaded
int ov_prompt_style(void) { return prompt_style(); }
int ov_prompts_live(void) { return live_loaded(); }

// For ov_diamond.c: which of the action diamond's slot pairs trade places (bit 0 A and B, bit 1 X and Y). A slot
// follows the place of the pad button its action is bound to (the first one, in the layout of the style's block, as
// follow_binding reads it): east is A's slot on a Switch, south B's, north X's, west Y's. A pair trades only when
// each of its two actions sits on the other's corner (A on south and B on east; X on west and Y on north); any other
// binding (a stick, a shoulder, one action alone on another corner) keeps the pair in the Switch's places. Only the
// pad styles the live prompts draw (blocks 1, 2, 3, 4, 6, 7): 0 for the game's own (a Nintendo pad), the keyboard,
// and without the live prompts.
static int first_pad(int action, int layout) {
    uint8_t b[INPUT_PAD_BINDING_MAX];
    return input_map_pads_of(&input_map, action, layout, b, INPUT_PAD_BINDING_MAX) > 0 ? b[0] : PAD_NONE;
}
int ov_diamond_swaps(void) {
    int style = prompt_style();
    if (style <= 0 || style == 5 || style >= STYLES) return 0;   // (5: the keyboard, KEY_STYLE below)
    int layout = style_layout(style);
    return (first_pad(B_A, layout) == PAD_SOUTH && first_pad(B_B, layout) == PAD_EAST ? 1 : 0) |
           (first_pad(B_X, layout) == PAD_WEST && first_pad(B_Y, layout) == PAD_NORTH ? 2 : 0);
}
uint32_t ov_follow_binding(uint32_t code, int style) { return follow_binding(code, style); }

static uint64_t main_base(void) {
    static uint64_t base;
    if (!base)
        for (int i = 0; i < rt_layout_count; i++)
            if (!strcmp(rt_layout[i].name, "main")) base = rt_layout[i].base;
    return base;
}

// The keyboard prompts follow the bindings too: the live font has every key's keycap at LIVE_KEY_BASE + its id
// (tools/button_icons.py KEY_NAMES), and a Switch button's glyph becomes the keycap of the first key bound to it. In
// text (the font), Y shows its first key that is not a mouse button where it has one, as make_romfs_patches.py draws
// it: while a menu has the pointer the left button is that menu's A. 0 without a key bound (or for a code that is no
// button): the style's own glyph stays.
enum { LIVE_KEY_BASE = 0xE900, KEY_STYLE = 5 };

// The left stick's single directions, which the keyboard presses with keys of their own
static const struct { uint16_t code; uint8_t action; } stick_dir[] = {
    {0xE052, B_SL_UP}, {0xE050, B_SL_DOWN}, {0xE05A, B_SL_LEFT}, {0xE058, B_SL_RIGHT}};

static int first_key(int action) {
    uint8_t k[INPUT_BINDING_MAX];
    return input_map_keys_of(&input_map, action, k, INPUT_BINDING_MAX) > 0 ? k[0] : 0;
}

static int bound_key(uint32_t code, int text) {
    int action = -1;
    for (int a = 0; a <= B_DOWN && action < 0; a++)
        if (button_code[a] == code) action = a;
    for (size_t i = 0; i < sizeof stick_dir / sizeof *stick_dir && action < 0; i++)
        if (stick_dir[i].code == code) action = stick_dir[i].action;
    if (action < 0) return 0;
    uint8_t k[INPUT_BINDING_MAX];
    int n = input_map_keys_of(&input_map, action, k, INPUT_BINDING_MAX);
    for (int i = 0; text && action == B_Y && i < n; i++)
        if (k[i] < KEY_MOUSE_L || k[i] > KEY_MOUSE_X2) return k[i];
    return n > 0 ? k[0] : 0;
}

// For ov_hudtex.c: the key bound to a button, as the button guide shows it (mouse buttons too)
int ov_bound_key(uint32_t code) { return bound_key(code, 0); }

// The style's own glyph of code: the default drawing of its block
static uint32_t style_code(uint32_t code, int style) {
    if (style != KEY_STYLE) code = follow_binding(code, style);
    return code + LIVE_BLOCK * (uint32_t)style;
}

static uint32_t prompt_code(uint32_t code) {
    int style = forced_style >= 0 ? forced_style : prompt_style();
    if (!is_prompt_code(code)) return code;
    if (!live_loaded()) return code + LIVE_BLOCK * (uint32_t)style;
    int key = style == KEY_STYLE ? bound_key(code, 1) : 0;
    return key ? LIVE_KEY_BASE + (uint32_t)key : style_code(code, style);
}

// ---- engine layer
// The engine serves every font, and other fonts use the private-use area too (the clock's colon), so a code is
// switched only where the switched glyph exists in the font the engine has now: only the live button font has them.
enum { PLT_CHECK_EXIST = 0x2bb7d70 };   // nn::fontll::ScalableFontEngine::CheckGlyphExist(uint), main's import stub
static _Thread_local int checking;   // inside live_code's own CheckGlyphExist: codes pass as they are

static uint32_t live_code(Cpu *c, uint64_t engine, uint32_t code) {
    if (checking || !is_prompt_code(code) || !live_loaded()) return code;
    uint32_t to = prompt_code(code);
    if (to == code) return code;
    // The call runs guest code on c: the observed call's arguments (x0..x7, x0 the engine) and the link are put back
    // before the observer goes on to the original.
    uint64_t args[8], lr = c->x[30];
    memcpy(args, c->x, sizeof args);
    checking = 1;
    int exists = (int)(rt_call(c, main_base() + PLT_CHECK_EXIST, 2, engine, (uint64_t)to) & 1);
    if (!exists && to >= LIVE_KEY_BASE) {   // a key whose keycap the font lacks: the style's own drawing
        int style = forced_style >= 0 ? forced_style : prompt_style();
        to = style_code(code, style);
        exists = (int)(rt_call(c, main_base() + PLT_CHECK_EXIST, 2, engine, (uint64_t)to) & 1);
    }
    checking = 0;
    memcpy(c->x, args, sizeof args);
    c->x[30] = lr;
    return exists ? to : code;
}

static void obs_check_glyph(Cpu *c) {   // bool CheckGlyphExist(uint32_t code)
    c->x[1] = live_code(c, c->x[0], (uint32_t)c->x[1]);
    c->x[0] = rt_original(c);
}
// The plot (main+0xcd8810: its glyph at +0xcd8940, an outlined face's fill at +0xcd8d90) sizes a glyph's cell by
// the glyph map it gets, which the engine trims to the glyph's ink: a button's sizer (LIVE_SIZER + its code, as large
// as all of the button's styles' glyphs together, tools/button_icons.py live_font) makes every button's cell large
// enough for any style, and pfont's capture right after the plot draws the style's glyph into it.
enum { LIVE_SIZER = 0x800, PLOT_ACQUIRE_RET = 0xcd8944, PLOT_FILL_RET = 0xcd8d94 };

static void obs_acquire_glyph(Cpu *c) {   // void *AcquireGlyphmap(uint32_t code, uint16_t format)
    uint32_t code = (uint32_t)c->x[1];
    uint64_t from = c->x[30] - main_base();
    if (is_prompt_code(code) && !checking && forced_style < 0 && live_loaded() &&
        (from == PLOT_ACQUIRE_RET || from == PLOT_FILL_RET)) {
        uint64_t args[8], lr = c->x[30];
        memcpy(args, c->x, sizeof args);
        checking = 1;
        int sized = (int)(rt_call(c, main_base() + PLT_CHECK_EXIST, 2, c->x[0], (uint64_t)(code + LIVE_SIZER)) & 1);
        checking = 0;
        memcpy(c->x, args, sizeof args);
        c->x[30] = lr;
        if (sized) {
            c->x[1] = code + LIVE_SIZER;
            c->x[0] = rt_original(c);
            return;
        }
    }
    c->x[1] = live_code(c, c->x[0], (uint32_t)c->x[1]);
    c->x[0] = rt_original(c);
}
static void obs_get_advance(Cpu *c) {   // GetAdvance(int16_t *, int16_t *, int32_t *, int32_t *, uint32_t code, uint16_t)
    c->x[5] = live_code(c, c->x[0], (uint32_t)c->x[5]);
    c->x[0] = rt_original(c);
}
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj", obs_check_glyph);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt", obs_acquire_glyph);
HOST_OBSERVER("_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt", obs_get_advance);

#ifdef RT_PATCH_PAGE
// ---- texture cache layer (1.4.3 main)
#define HOST_PFONT_REPAINT (RT_PATCH_PAGE + 0xf40)
#define HOST_PFONT_CALL (RT_PATCH_PAGE + 0xf30)
enum {
    FN_SET_FACE = 0x10bd564,   // (cache, face)
    FN_MEM_BEGIN = 0x10b6344,  // (memory) -> CPU address of the cache texture's pool
    FN_MEM_END = 0x10b6358,    // (memory)
    PLT_SET_SCALE = 0x2bb7d80, PLT_CHECK = 0x2bb7ca0, PLT_ACQUIRE = 0x2bb7d90, PLT_RELEASE = 0x2bb7da0,
    PLT_SET_FLAG = 0x2bb7d00,   // the engine's rendering mode: 2 the outlined glyph (an outlined face's), 1 the fill
};
// cache fields
enum { C_ENGINE = 0x08, C_W = 0x28, C_H = 0x2c, C_PLOTTED = 0x70, C_ROW_HEIGHT_FN = 0x1be8, C_FACES = 0x1bf0,
       C_OUTLINE = 0x1c00, C_MEM = 0x1e98, C_MEM_OFF = 0x1ea0 };
// glyph node fields
enum { N_NEXT = 0x08, N_CODE = 0x30, N_FACE = 0x34, N_SIZE = 0x36, N_FLAGS = 0x38, N_ROW_CLASS = 0x3a, N_X = 0x40,
       N_Y = 0x42, N_W = 0x44 };
// glyph map fields (AcquireGlyphmap)
enum { G_LEFT = 0x0c, G_ASCENT = 0x0e, G_W = 0x1c, G_H = 0x1e, G_BITS = 0x28 };

#define U8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define U16(a) (*(volatile uint16_t *)(uintptr_t)(a))
#define S16(a) (*(volatile int16_t *)(uintptr_t)(a))
#define U32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define U64(a) (*(volatile uint64_t *)(uintptr_t)(a))


// A plotted button glyph's cell, rasterized in every style while the font thread plots (no engine use elsewhere):
// a style change then only copies bytes into the cell, from any thread, as the game's plot (main+0xcd8810) writes
// them: rows cleared across the glyph's width + 2, the bitmap one column in, bottom-up rows. Kept inside the old cell.
// A cell is written only while the texture still holds what it held when captured or last written (seen): a cell the
// game evicted can keep its node unchanged while another glyph is plotted in its place, and still_there cannot tell.
enum { MAX_CELLS = 512, MAX_ROW_H = 512, MAX_CELL_W = 512 };   // every plotted button glyph must be held: it starts as a sizer
typedef struct {
    uint64_t node, cache;
    uint32_t code;
    uint16_t x, y, w, size, face;
    uint8_t outlined;   // its face is outlined ([cache + 0x1c00][face]): two glyphs make the cell (raster_style)
    int rows;
    uint8_t *texture;   // the cache texture's CPU address
    uint32_t tw, th;
    uint8_t *px[STYLES];   // each style's rows (rows x (w + 2) bytes), allocated for the cell's size
    uint8_t *seen;         // the cell's rows in the texture when captured or last written (same size, same block)
} Cell;
static Cell cells[MAX_CELLS];
static volatile int cell_count;
static volatile int shown_style = -1;

// A node the game has plotted: it exists (flag 0x40 marks a code the font lacks) and has its cell (a new node's width
// is 0 until the plot places it). Bit 1, pending, stays set after the plot (main+0xcd8810 never clears it).
static int plotted(uint64_t node) { return !(U8(node + N_FLAGS) & 0x40) && U16(node + N_W) > 0; }

static int still_there(const Cell *e) {
    return U32(e->node + N_CODE) == e->code && U16(e->node + N_X) == e->x && U16(e->node + N_Y) == e->y &&
           U16(e->node + N_SIZE) == e->size && U16(e->node + N_FACE) == e->face && plotted(e->node);
}

// The glyph of e's code in the engine at a size of size16 (16.16 pixels): the glyph map, and for an outlined face (as
// the plot does it, main+0xcd8d78..0xcd8ed0) the plain fill too, taken in the engine's mode 1 with the outline
// mode 2 put back. The caller releases the glyph map (only that one, as the plot does).
static uint64_t acquire_code(Cpu *c, const Cell *e, uint64_t engine, uint32_t code, uint64_t size16, uint64_t *fill) {
    uint64_t m = main_base();
    rt_call(c, m + PLT_SET_SCALE, 5, engine, size16, 0ull, 0ull, size16);
    rt_call(c, m + PLT_CHECK, 1, engine);
    uint64_t g = rt_call(c, m + PLT_ACQUIRE, 3, engine, (uint64_t)code, 8ull);
    rt_call(c, m + PLT_CHECK, 1, engine);
    *fill = 0;
    if (e->outlined && g) {
        rt_call(c, m + PLT_SET_FLAG, 2, engine, 1ull);
        *fill = rt_call(c, m + PLT_ACQUIRE, 3, engine, (uint64_t)code, 8ull);
        rt_call(c, m + PLT_CHECK, 1, engine);
        rt_call(c, m + PLT_SET_FLAG, 2, engine, 2ull);
    }
    return g;
}

static uint64_t acquire_at(Cpu *c, const Cell *e, uint64_t engine, uint64_t size16, uint64_t *fill) {
    return acquire_code(c, e, engine, e->code, size16, fill);
}

static void release(Cpu *c, uint64_t engine, uint64_t g) {
    rt_call(c, main_base() + PLT_RELEASE, 2, engine, g);
    rt_call(c, main_base() + PLT_CHECK, 1, engine);
}

// The keyboard's prompts for a group of keys (the d-pad, the left stick: Move is W A S D by default; the right stick
// keeps the folder's drawing, the mouse, which turns the camera, as Savage Wind shows it) drawn from the
// keys bound now: each one's keycap (LIVE_KEY_BASE + its id) in a grid, as make_romfs_patches.py draws the group from
// the keys of totk.ini; four as two by two in reading order (up, left / down, right: W A / S D), which the cell of
// one icon fits larger than a cross, or a pair across or down
static const struct { uint16_t code; uint8_t n, cols, rows; struct { uint8_t action, col, row; } k[4]; } key_groups[] = {
    {0xE049, 4, 2, 2, {{B_UP, 0, 0}, {B_LEFT, 1, 0}, {B_DOWN, 0, 1}, {B_RIGHT, 1, 1}}},
    {0xE064, 2, 1, 2, {{B_UP, 0, 0}, {B_DOWN, 0, 1}}},
    {0xE065, 2, 2, 1, {{B_LEFT, 0, 0}, {B_RIGHT, 1, 0}}},
    {0xE05E, 4, 2, 2, {{B_SL_UP, 0, 0}, {B_SL_LEFT, 1, 0}, {B_SL_DOWN, 0, 1}, {B_SL_RIGHT, 1, 1}}},
    {0xE05C, 2, 1, 2, {{B_SL_UP, 0, 0}, {B_SL_DOWN, 0, 1}}},
    {0xE054, 2, 2, 1, {{B_SL_LEFT, 0, 0}, {B_SL_RIGHT, 1, 0}}},
};

// The cell's origin: its left edge in pixels right of the pen and its baseline's row, those of the sizer glyph the
// plot drew it from (its ink's box, a square in each corner, at the cell's top left); 0 when the sizer cannot be had
// (the glyph is then centred across the cell and set on the text line's baseline)
static int cell_origin(Cpu *c, const Cell *e, uint64_t engine, int *left, int *baseline) {
    Cell plain = *e;   // (its outline's second pass is not needed: only the place)
    plain.outlined = 0;
    uint64_t fill, g = acquire_code(c, &plain, engine, e->code + LIVE_SIZER, (uint64_t)e->size << 16, &fill);
    if (!g) return 0;
    int ok = S16(g + G_W) == e->w;   // the glyph the cell was made from
    *left = S16(g + G_LEFT), *baseline = S16(g + G_ASCENT);
    release(c, engine, g);
    return ok;
}

// The ink of a glyph map: its box of non-zero texels (x0, y0 inclusive, x1, y1 exclusive); 0 when it has none
static int ink_box(uint64_t g, int box[4]) {
    int w = S16(g + G_W), h = S16(g + G_H);
    box[0] = w, box[1] = h, box[2] = box[3] = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (U8(g + G_BITS + (uint64_t)y * w + x)) {
                if (x < box[0]) box[0] = x;
                if (x >= box[2]) box[2] = x + 1;
                if (y < box[1]) box[1] = y;
                if (y >= box[3]) box[3] = y + 1;
            }
    return box[2] > box[0] && box[3] > box[1];
}

// 1 when e's cell took the keycaps of its group's keys (out: its rows, stride bytes apart); 0 when its code is no
// group or a key of it has no keycap in the font (the folder's own drawing of the group stays). The keys' ink (the
// font gives every button glyph one box, mostly margin) is fitted into the box the cell's own glyph shows: the rows
// of the text line outside it are not drawn.
static int raster_group(Cpu *c, Cell *e, uint64_t engine, uint8_t *out, int stride, int baseline) {
    int gi = -1;
    for (size_t i = 0; i < sizeof key_groups / sizeof *key_groups && gi < 0; i++)
        if (key_groups[i].code == e->code) gi = (int)i;
    if (gi < 0 || e->outlined) return 0;
    uint32_t codes[4];
    for (int i = 0; i < key_groups[gi].n; i++) {
        int k = first_key(key_groups[gi].k[i].action);
        if (k <= 0) return 0;
        codes[i] = LIVE_KEY_BASE + (uint32_t)k;
        if (!(rt_call(c, main_base() + PLT_CHECK_EXIST, 2, engine, (uint64_t)codes[i]) & 1)) return 0;
    }
    // the box the cell shows: the cell's own glyph at full size (any style's: they share it)
    int sizer_left, sizer_base;
    if (cell_origin(c, e, engine, &sizer_left, &sizer_base)) baseline = sizer_base;
    else sizer_left = INT32_MIN;
    uint64_t fill, g = acquire_code(c, e, engine, e->code, (uint64_t)e->size << 16, &fill);
    if (!g) return 0;
    int bw = S16(g + G_W), bh = S16(g + G_H), btop = baseline - S16(g + G_ASCENT), bleft = S16(g + G_LEFT);
    release(c, engine, g);
    int bx = sizer_left == INT32_MIN ? (e->w - bw) / 2 : bleft - sizer_left;
    if (bw > e->w) bw = e->w;
    if (btop < 0) bh += btop, btop = 0;
    if (btop + bh > e->rows) bh = e->rows - btop;
    // one keycap's ink at full size gives the scale
    int ink[4];
    g = acquire_code(c, e, engine, codes[0], (uint64_t)e->size << 16, &fill);
    if (!g) return 0;
    int have = ink_box(g, ink);
    release(c, engine, g);
    if (!have || bw <= 0 || bh <= 0) return 0;
    int cols = key_groups[gi].cols, rows = key_groups[gi].rows;
    float kw = (float)(ink[2] - ink[0]), kh = (float)(ink[3] - ink[1]), gap = kw * 0.08f;
    float f = fminf(bw / (cols * kw + (cols - 1) * gap), bh / (rows * kh + (rows - 1) * gap));
    uint64_t size16 = (uint64_t)((double)e->size * f * 65536.0);
    float cw = kw * f, ch = kh * f, gp = gap * f;
    float x0 = (bw - (cols * cw + (cols - 1) * gp)) / 2, y0 = btop + (bh - (rows * ch + (rows - 1) * gp)) / 2;
    x0 += (float)(bx < 0 ? 0 : bx);
    for (int i = 0; i < key_groups[gi].n; i++) {
        g = acquire_code(c, e, engine, codes[i], size16, &fill);
        if (!g) continue;
        if (ink_box(g, ink)) {
            int gw = S16(g + G_W), iw = ink[2] - ink[0], ih = ink[3] - ink[1];
            int ox = (int)(x0 + key_groups[gi].k[i].col * (cw + gp) + (cw - iw) / 2);
            int oy = (int)(y0 + key_groups[gi].k[i].row * (ch + gp) + (ch - ih) / 2);
            for (int r = 0; r < ih; r++) {
                if (oy + r < 0 || oy + r >= e->rows) continue;
                for (int x = 0; x < iw; x++) {
                    if (ox + x < 0 || ox + x >= e->w) continue;
                    uint8_t v = U8(g + G_BITS + (uint64_t)(ink[1] + r) * gw + ink[0] + x), *t = out + (oy + r) * stride + 1 + ox + x;
                    if (v > *t) *t = v;
                }
            }
        }
        release(c, engine, g);
    }
    return 1;
}

// e's cell in a style: its glyph rasterized as the plot does (rows cleared across the cell's width + 2, the bitmap one
// column in). The cell was sized by the glyph of the style in effect when the game plotted it, so the glyph of
// another style can be wider (a trigger's L2 tab where a keyboard key was) or taller: it is rasterized smaller, to fit,
// and centred on where the full-size glyph would sit; a narrower one is centred in the cell.
static void raster_style(Cpu *c, Cell *e, int style) {
    uint64_t m = main_base(), engine = U64(e->cache + C_ENGINE);
    int stride = e->w + 2;
    uint8_t *out = e->px[style];
    memset(out, 0, (size_t)e->rows * stride);
    forced_style = style;
    rt_call(c, m + FN_SET_FACE, 2, e->cache, (uint64_t)e->face);
    float scale;
    memcpy(&scale, (const void *)(uintptr_t)(U64(e->cache + C_FACES) + e->face * 0x1cull + 8), 4);
    int baseline = (int)(scale * (float)e->size + 0.5f);
    if (style == KEY_STYLE && live_loaded() && raster_group(c, e, engine, out, stride, baseline)) { forced_style = -1; return; }
    int sizer, sizer_base;
    if (cell_origin(c, e, engine, &sizer, &sizer_base)) baseline = sizer_base;
    else sizer = INT32_MIN;
    uint64_t fill, g = acquire_at(c, e, engine, (uint64_t)e->size << 16, &fill);
    if (!g) { forced_style = -1; return; }
    int gw = S16(g + G_W), gh = S16(g + G_H), top = baseline - S16(g + G_ASCENT), left = S16(g + G_LEFT);
    // the glyph's centre across the cell: where its own left puts it (the cell starts at the sizer's left), else
    // the cell's middle
    float mid_x = sizer == INT32_MIN ? e->w / 2.0f : (float)(left - sizer) + gw / 2.0f;
    int top_room = top < 0 ? 0 : top, bottom = top + gh > e->rows ? e->rows : top + gh;   // the rows it may use
    float fit = 1.0f;
    if (gw > e->w) fit = (float)e->w / (float)gw;
    if (gh > 0 && bottom - top_room < gh && (float)(bottom - top_room) / (float)gh < fit)
        fit = (float)(bottom - top_room) / (float)gh;
    if (fit < 1.0f) {
        int mid = top + gh / 2;
        release(c, engine, g);
        g = acquire_at(c, e, engine, (uint64_t)((double)e->size * fit * 65536.0), &fill);
        if (!g) { forced_style = -1; return; }
        gw = S16(g + G_W), gh = S16(g + G_H), top = mid - gh / 2;
        if (top + gh > e->rows) top = e->rows - gh;
        if (top < 0) top = 0;
    }
    forced_style = -1;
    int cw = gw < e->w ? gw : e->w, x0 = (int)lroundf(mid_x - gw / 2.0f);
    if (x0 + cw > e->w) x0 = e->w - cw;
    if (x0 < 0) x0 = 0;
    int fw = fill ? S16(fill + G_W) : 0, fh = fill ? S16(fill + G_H) : 0;
    for (int r = 0; r < e->rows; r++) {
        int gr = r - top;
        if (gr < 0 || gr >= gh || cw <= 0) continue;
        uint8_t *row = out + r * stride + 1 + x0;
        if (!fill) {
            memcpy(row, (const void *)(uintptr_t)(g + G_BITS + (uint64_t)gr * gw), (size_t)cw);
            continue;
        }
        for (int x = 0; x < cw; x++) {
            int a = U8(g + G_BITS + (uint64_t)gr * gw + x);
            int b = gr < fh ? U8(fill + G_BITS + (uint64_t)gr * fw + x) : 0;
            row[x] = (uint8_t)(a - (b >> 1));
        }
    }
    release(c, engine, g);
}

// Row r of e's cell in the texture, NULL for a row outside it (bottom-up rows, as the plot writes them)
static uint8_t *cell_row(const Cell *e, int r) {
    uint32_t ty = e->y + (uint32_t)r;
    if (ty >= e->th || (uint32_t)(e->x + e->w + 2) > e->tw) return NULL;
    return e->texture + (uint64_t)(e->th - 1 - ty) * e->tw + e->x;
}

static void cell_read(const Cell *e, uint8_t *out) {
    int stride = e->w + 2;
    for (int r = 0; r < e->rows; r++) {
        const uint8_t *row = cell_row(e, r);
        if (row) memcpy(out + r * stride, row, (size_t)stride);
    }
}

// Writes style's rows into e's cell: 1, or 0 when the texture no longer holds what was seen there (another glyph
// took the cell), which drops the cell unwritten
static int show(Cell *e, int style) {
    int stride = e->w + 2;
    for (int r = 0; r < e->rows; r++) {
        const uint8_t *row = cell_row(e, r);
        if (row && memcmp(row, e->seen + r * stride, (size_t)stride)) {
            e->node = 0;
            return 0;
        }
    }
    for (int r = 0; r < e->rows; r++) {
        uint8_t *row = cell_row(e, r);
        if (row) memcpy(row, e->px[style] + r * stride, (size_t)stride);
    }
    memcpy(e->seen, e->px[style], (size_t)e->rows * stride);
    return 1;
}

static int show_all(int style) {
    int n = 0, taken = 0;
    for (int i = 0; i < cell_count; i++)
        if (cells[i].node && still_there(&cells[i])) {
            if (show(&cells[i], style)) n++;
            else taken++;
        }
    if (taken) rt_log("font: %d button cell(s) hold another glyph now: dropped, left as the game drew them", taken);
    return n;
}

// Plotted glyphs hang off the cache's shelf rows (row i at cache + 0x80 + i * 0x18, list head first, row count at
// cache + 0x1880), linked through node + 0x10.
enum { C_ROWS = 0x80, C_ROW_STRIDE = 0x18, C_ROW_COUNT = 0x1880, N_ROW_LINK = 0x10 };

static unsigned cells_cfg;    // cfg_version the held cells were rasterized at (the bindings in them)
static int cells_layout = -1;  // and the pad layout then (the game's own block follows it, style_layout)

static int capture_cache(Cpu *c, uint64_t cache) {
    int added = 0, rows = (int)U32(cache + C_ROW_COUNT);
    unsigned ver = cfg_version();
    int layout = layout_now();
    if (ver != cells_cfg || layout != cells_layout) {   // the bindings may have changed: every held cell is drawn again
        cells_cfg = ver, cells_layout = layout;
        int n = 0;
        for (int i = 0; i < cell_count; i++)
            if (cells[i].node && cells[i].cache == cache && still_there(&cells[i])) {
                for (int st = 0; st < STYLES; st++) raster_style(c, &cells[i], st);
                n++;
            }
        if (n && shown_style >= 0) show_all(shown_style);
    }
    if (rows > 256) rows = 256;
    for (int i = 0; i < cell_count; i++)   // drop cells the game evicted or reused
        if (cells[i].node && cells[i].cache == cache && !still_there(&cells[i])) cells[i].node = 0;
    for (int i = 0; i < rows; i++) {
        uint64_t head = cache + C_ROWS + (uint64_t)i * C_ROW_STRIDE;
        for (uint64_t l = U64(head + 8), k = 0; l && l != head && k < 4096; l = U64(l + 8), k++) {
            uint64_t node = l - N_ROW_LINK;
            if (!is_prompt_code(U32(node + N_CODE)) || !plotted(node)) continue;
            uint16_t face = U16(node + N_FACE);
            int have = 0, slot = -1;
            for (int j = 0; j < cell_count && !have; j++) {
                if (cells[j].node == node && still_there(&cells[j])) have = 1;
                if (!cells[j].node && slot < 0) slot = j;
            }
            if (have) continue;
            if (slot < 0) {
                if (cell_count >= MAX_CELLS) continue;
                slot = cell_count;
            }
            int row_h = (int)(uint32_t)rt_call(c, U64(cache + C_ROW_HEIGHT_FN), 1, (uint64_t)U8(node + N_ROW_CLASS));
            int w = U16(node + N_W);
            if (row_h <= 0 || row_h > MAX_ROW_H || w <= 0 || w + 2 > MAX_CELL_W) continue;
            uint8_t *pix = malloc((size_t)(STYLES + 1) * row_h * (w + 2));
            if (!pix) continue;
            Cell *e = &cells[slot];
            e->node = 0;
            free(e->px[0]);   // (a slot of a cell the game dropped)
            for (int st = 0; st < STYLES; st++) e->px[st] = pix + (size_t)st * row_h * (w + 2);
            e->seen = pix + (size_t)STYLES * row_h * (w + 2);
            e->cache = cache, e->code = U32(node + N_CODE), e->face = face, e->size = U16(node + N_SIZE);
            e->outlined = U8(U64(cache + C_OUTLINE) + face) != 0;
            e->x = U16(node + N_X), e->y = U16(node + N_Y), e->w = (uint16_t)w, e->rows = row_h;
            e->tw = U32(cache + C_W), e->th = U32(cache + C_H);
            uint64_t mem = U64(cache + C_MEM);
            e->texture = (uint8_t *)(uintptr_t)(rt_call(c, main_base() + FN_MEM_BEGIN, 1, mem) + U64(cache + C_MEM_OFF));
            for (int st = 0; st < STYLES; st++) raster_style(c, e, st);
            cell_read(e, e->seen);   // the glyph the game just plotted there
            e->node = node;
            if (slot == cell_count) cell_count = slot + 1;
            added++;
        }
    }
    return added;
}

// Plots the cache's pending glyphs (the game's main+0xcd8810), then holds every button glyph now in it in each style.
static void plot_and_capture(Cpu *c, uint64_t cache) {
    rt_call(c, main_base() + 0xcd8810, 1, cache);
    if (!live_loaded()) return;   // other prompts: the game's own plot alone, nothing held or redrawn
    int added = capture_cache(c, cache);
    if (added) {
        int style = prompt_style();
        rt_log("font: %d button glyph(s) captured (%d held)", added, cell_count);
        if (shown_style >= 0) show_all(style);   // (new cells too: the keyboard's key groups are drawn here, not by the plot)
    }
}

// Font thread, at main+0xcd87f8 (the site's own load, x0 = [x0 + 0xd8], the cache), before the game's own call of
// the plot: plots here first so the button glyphs just plotted are held, then the game's call finds nothing to do.
static void pfont_capture(Cpu *c) {
    uint64_t cache = U64(c->x[0] + 0xd8);
    plot_and_capture(c, cache);
    c->x[0] = cache;
}

// At main+0xc624e8, the plot's other caller (title and load screens), in place of its call: x0 is the cache. The
// instruction after it loads x0 again, so the plot's result is not needed.
static void pfont_capture_call(Cpu *c) { plot_and_capture(c, c->x[0]); }

// A style change rewrites every held button cell in place; the texture is GPU-visible memory, so it shows next frame.
static void *pfont_watch(void *arg) {
    (void)arg;
    for (;;) {
        struct timespec ts = {0, 16000000};
        nanosleep(&ts, NULL);
        int style = prompt_style();
        if (style != shown_style) {
            int n = shown_style >= 0 ? show_all(style) : 0;
            if (shown_style >= 0) rt_log("font: prompt style %d, %d button cell(s) rewritten", style, n);
            shown_style = style;
        }
    }
    return NULL;
}

__attribute__((constructor)) static void pfont_register(void) {
    if (rt_game_version != 143) return;   // the font cache's places below are 1.4.3's
    input_prompts_set_live_ok(1);
    rt_register_host(HOST_PFONT_REPAINT, pfont_capture);
    rt_register_host(HOST_PFONT_CALL, pfont_capture_call);
    pthread_t t;
    if (!pthread_create(&t, NULL, pfont_watch, NULL)) pthread_detach(t);
}
#endif
