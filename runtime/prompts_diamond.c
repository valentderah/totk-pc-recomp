// Adapted from PR #1716 (IamSwan) runtime/prompts_diamond.c; updated so PC/KBM labels follow live input_map bindings,
// and, after PR #1641 (dx09271, runtime/ov_diamond.c), so a pad's letters and slots follow the pad bindings.
// Hooks nn::ui2d::Layout::Calculate (main+0x26a1c, hook main 26a1c in recomp/patches-v143.txt) via FNPROF_DIAMOND.
//
// The diamond's two slot pairs move on their own (diamond_swaps): with a pad's prompts (not the game's own, nor the
// keyboard's) A and B trade places when A's first binding in the layout in effect is the bottom button and B's the
// right one, X and Y when X's is the left button and Y's the top one. The Xbox layout's defaults trade both (the Xbox
// shape #1716 drew for every label variant), the Nintendo layout's trade neither; bind_x = pad:north and
// bind_y = pad:west on the Xbox layout trade only A and B. Each letter is the label, in the variant's family, of the
// face button its action is bound to (pad_letter), so the letters and the text prompts (prompts_live.c remap_cp) agree.
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "input_map.h"
#include "layout.h"
#include "platform/platform.h"
#include "prompts_controls.h"
#include "prompts_diamond.h"
#include "prompts_live.h"

static uint64_t layout_calculate_addr(void) {
    return MOD_MAIN_BASE + (rt_game_version == 143 ? 0x26a1cull : 0x7b6668ull);
}
static uint64_t vt_pane(void) { return rt_game_version == 143 ? 0x391ba18ull : 0x45d2be0ull; }
static uint64_t vt_picture(void) { return rt_game_version == 143 ? 0x391bc88ull : 0x45d2e50ull; }
static uint64_t vt_textbox(void) { return rt_game_version == 143 ? 0x391bf00ull : 0x45d30c8ull; }
static uint64_t vt_window(void) { return rt_game_version == 143 ? 0x391c558ull : 0x45d3720ull; }
#define MAX_INSTANCES 4
#define MAX_TRACKED 64
#define MAX_WALK 400
#define FAIL_RETRY_MS 2000

enum { LYT_ROOT = 0x18, LYT_NAME = 0x30 };
enum { PANE_PARENT = 0x18, PANE_CHILDREN = 0x20, PANE_LINK = 0x8, PANE_XFORM = 0x30, PANE_FLAGS = 0x58, PANE_ORIGIN = 0x5b,
       PANE_TEXT_FLAGS = 0x5c, PANE_NAME = 0xb0, PANE_MATERIAL = 0xd8, PANE_READ = 0xe0 };
enum { XF_ROTATE = 3, XF_N = 8, PANE_DIRTY = 0x10 };
enum { TB_BUF = 0xd8, TB_LEN = 0x112, TB_FLAGS = 0x114, TB_POSITION = 0x116, TB_END = 0x118, TB_CHANGED = 0x4,
       PANE_TEXT_SET = 0x10 };
enum { MAT_TEXTURE = 0x58 };

enum { R_NONE, R_LETTER, R_MOVE, R_LOOP, R_MIRROR, R_BASE };

typedef struct {
    uint64_t addr, vtable, parent, buf, mat;
    char name[25], like[25];
    uint8_t role, letter, pair, text, origin, position, alt_origin, alt_position;
    uint16_t ch;
    float xf[XF_N], alt[XF_N];
    uint64_t tex, alt_tex;
} Pane;

typedef struct {
    uint64_t layout, root, name;
    int n;
    Pane p[MAX_TRACKED];
    int touched, shape_now;
    uint32_t last_gen;
    uint64_t last_calc_ms;
} Instance;

static volatile int32_t on;
static volatile int32_t want = -1;
static Instance inst[MAX_INSTANCES];
static Instance scratch;
static volatile int32_t busy;
static struct { uint64_t addr, name, until; } other[256];

static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint16_t rd16(uint64_t a) { uint16_t v; memcpy(&v, (const void *)(uintptr_t)a, 2); return v; }
static uint8_t rd8(uint64_t a) { return *(const volatile uint8_t *)(uintptr_t)a; }
static int ok_at(uint64_t p, uint64_t n) { return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n); }

static const struct { const char *name, *like; int role; } FIXED[] = {
    {"N_BtnA_00", "N_BtnB_00", R_MOVE}, {"N_BtnA_01", "N_BtnB_00", R_MOVE}, {"N_CompanionBtnA_00", "N_BtnB_00", R_MOVE},
    {"N_BtnB_00", "N_BtnA_00", R_MOVE}, {"N_BtnX_00", "N_BtnY_00", R_MOVE}, {"N_BtnY_00", "N_BtnX_00", R_MOVE},
    {"N_LoopA_03", "", R_LOOP},
    {"P_CaptureX_00", "P_CaptureY_00", R_MIRROR}, {"P_CaptureY_00", "P_CaptureX_00", R_MIRROR},
    {"W_BaseX_00", "W_BaseY_00", R_MIRROR}, {"W_BaseY_00", "W_BaseX_00", R_MIRROR},
    {"T_GuideX_00", "T_GuideY_00", R_MIRROR}, {"T_GuideY_00", "T_GuideX_00", R_MIRROR},
    {"T_GuideX_TW", "T_GuideY_TW", R_MIRROR}, {"T_GuideY_TW", "T_GuideX_TW", R_MIRROR},
    {"P_BaseA_00", "P_BaseB_00", R_BASE}, {"P_BaseA_01", "P_BaseB_00", R_BASE}, {"P_BaseB_00", "P_BaseA_00", R_BASE},
    {"P_BaseX_00", "P_BaseY_00", R_BASE}, {"P_BaseY_00", "P_BaseX_00", R_BASE},
};

static const float SLOTS[4][2] = {{39, 1}, {2, -39}, {1, 39}, {-38, 0}};

// The slot pair a followed pane belongs to: the key letter before its name's last '_' (N_BtnA_00, P_CaptureB_01,
// N_LoopA_03: A and B; W_BaseX_00, T_GuideY_TW: X and Y); a letter pane's own letter.
enum { SWAP_AB = 1, SWAP_XY = 2 };
static int pane_pair(const char *nm, int role, int letter) {
    if (role == R_LETTER) return letter < 2 ? SWAP_AB : SWAP_XY;
    const char *u = strrchr(nm, '_');
    return u && u > nm && (u[-1] == 'A' || u[-1] == 'B') ? SWAP_AB : SWAP_XY;
}

static int letter_index(char c) {
    const char *at = c ? strchr("ABXY", c) : NULL;
    return at ? (int)(at - "ABXY") : -1;
}

static uint16_t pc_letter_for_key(int key) {
    if (key >= KEY_A && key <= KEY_Z) return (uint16_t)('A' + key - KEY_A);
    if (key >= KEY_0 && key <= KEY_9) return (uint16_t)('0' + key - KEY_0);
    switch (key) {
    case KEY_LSHIFT: case KEY_RSHIFT: return 0x2191u;   // arrow up
    case KEY_SPACE: return 0x25ACu;                   // bar
    case KEY_MOUSE_L: return 'L';
    case KEY_MOUSE_R: return 'R';
    case KEY_MOUSE_M: return 'M';
    case KEY_LCTRL: case KEY_RCTRL: return 'C';
    case KEY_TAB: return 'T';
    case KEY_UP: return 0x2191u;
    case KEY_DOWN: return 0x2193u;
    case KEY_LEFT: return 0x2190u;
    case KEY_RIGHT: return 0x2192u;
    default: {
        const char *n = input_key_name(key);
        return (n && n[0]) ? (uint16_t)toupper((unsigned char)n[0]) : '?';
    }
    }
}

static int is_ps_variant(int v) { return v == PL_VAR_PS || v == PL_VAR_PS_XBOX; }

// The label of face button pad (PAD_SOUTH..PAD_NORTH) in the variant's family, 0 for any other input.
static uint16_t pad_letter(int v, int pad) {
    static const uint16_t xbox[4] = {'A', 'B', 'X', 'Y'};               // south, east, west, north
    // The live prompts' own symbols over characters the game's text never shows (button_icons.DIAMOND_GLYPHS), in the text
    // fonts: the game's ○ × △ □ are small outlines (and its × a small multiplication sign), not the discs drawn elsewhere
    static const uint16_t ps[4] = {0x2573, 0x25EF, 0x25C1, 0x25B7};     // × ○ □ △
    if (pad < PAD_SOUTH || pad > PAD_NORTH) return 0;
    return (is_ps_variant(v) ? ps : xbox)[pad - PAD_SOUTH];
}

static int first_pad_of(const InputMap *m, int action, int layout) {
    for (int i = 0; i < m->npads[layout]; i++)
        if (m->pads[layout][i].action == action) return m->pads[layout][i].pad;
    return PAD_NONE;
}

// The face button each of A, B, X and Y is on by default in a layout (input_map.c's tables)
static int default_pad(int idx, int layout) {
    static const int nintendo[4] = {PAD_EAST, PAD_SOUTH, PAD_NORTH, PAD_WEST}, xbox[4] = {PAD_SOUTH, PAD_EAST, PAD_WEST, PAD_NORTH};
    return (layout == PAD_LAYOUT_NINTENDO ? nintendo : xbox)[idx & 3];
}

// What the diamond shows for variant v under the bindings m: the four letters and the slot pairs that trade places.
static void diamond_plan(int v, const InputMap *m, int layout, uint16_t letters[4], int *swaps) {
    static const int acts[4] = {B_A, B_B, B_X, B_Y};
    *swaps = 0;
    if (v == PL_VAR_PC) {
        static const int defs[4] = {KEY_E, KEY_LSHIFT, KEY_SPACE, KEY_MOUSE_L};
        for (int idx = 0; idx < 4; idx++) {
            int key = defs[idx];
            for (int i = 0; i < m->nkeys; i++) {
                if (m->keys[i].action == acts[idx] && m->keys[i].key > KEY_NONE && m->keys[i].key < KEY_COUNT) {
                    key = m->keys[i].key;
                    break;
                }
            }
            letters[idx] = pc_letter_for_key(key);
        }
        return;
    }
    int pads[4];
    for (int idx = 0; idx < 4; idx++) {
        pads[idx] = first_pad_of(m, acts[idx], layout);
        // An action on no face button (a stick, a shoulder) keeps the letter of its default button
        letters[idx] = pad_letter(v, pads[idx]);
        if (!letters[idx]) letters[idx] = pad_letter(v, default_pad(idx, layout));
    }
    if (v == PL_VAR_NINTENDO) {
        static const uint16_t plain[4] = {'A', 'B', 'X', 'Y'};
        memcpy(letters, plain, sizeof plain);
        return;
    }
    *swaps = (pads[0] == PAD_SOUTH && pads[1] == PAD_EAST ? SWAP_AB : 0) |
             (pads[2] == PAD_WEST && pads[3] == PAD_NORTH ? SWAP_XY : 0);
}

// diamond_plan for the variant and bindings in effect, worked out again only when the variant or the prompts'
// generation (style, family, layout, bindings: input.c prompts_publish) changed, so a Calculate of the open screen does
// not copy the input map. Game thread only (the Calculate hook runs under `busy`).
static void plan_now(int v, uint16_t letters[4], int *swaps) {
    static int seen_v = -1;
    static uint32_t seen_gen;
    static uint16_t seen_letters[4];
    static int seen_swaps;
    uint32_t gen = input_prompts_generation();
    if (v != seen_v || gen != seen_gen) {
        InputMap m;
        input_map_snapshot(&m);
        int layout = input_prompts_pad_layout();
        if (layout < 0 || layout >= PAD_LAYOUT_COUNT) layout = PAD_LAYOUT_XBOX;
        diamond_plan(v, &m, layout, seen_letters, &seen_swaps);
        seen_v = v, seen_gen = gen;
    }
    memcpy(letters, seen_letters, sizeof seen_letters);
    *swaps = seen_swaps;
}

static int role_of(const char *nm, char like[25], int *letter) {
    like[0] = 0;
    *letter = 0;
    int l = nm[0] == 'T' && nm[1] == '_' && nm[3] == '_' ? letter_index(nm[2]) : -1;
    if (l >= 0 && nm[4] >= '0' && nm[4] <= '9' && nm[5] >= '0' && nm[5] <= '9' && !nm[6]) {
        *letter = l;
        return R_LETTER;
    }
    l = !strncmp(nm, "P_Capture", 9) ? letter_index(nm[9]) : -1;
    if (l >= 0 && !strncmp(nm + 10, "_0", 2) && nm[12] >= '1' && nm[12] <= '3' && !nm[13]) {
        snprintf(like, 25, "P_Capture%c_0%c", "BAYX"[l], nm[12]);
        return R_MOVE;
    }
    for (size_t i = 0; i < sizeof FIXED / sizeof *FIXED; i++)
        if (!strcmp(nm, FIXED[i].name)) {
            snprintf(like, 25, "%s", FIXED[i].like);
            return FIXED[i].role;
        }
    return R_NONE;
}

static uint64_t vtable_of(const char *nm) {
    switch (nm[0]) {
    case 'N': return MOD_MAIN_BASE + vt_pane();
    case 'P': return MOD_MAIN_BASE + vt_picture();
    case 'T': return MOD_MAIN_BASE + vt_textbox();
    case 'W': return MOD_MAIN_BASE + vt_window();
    }
    return 0;
}

typedef int (*Visit)(void *ctx, uint64_t pane);
static int walk(uint64_t pane, int depth, int *seen, Visit visit, void *ctx) {
    if (depth > 12 || ++*seen > MAX_WALK || !ok_at(pane, PANE_READ) || !visit(ctx, pane)) return 0;
    uint64_t head = pane + PANE_CHILDREN;
    int n = 0;
    for (uint64_t link = rd64(head); link != head && n < 64; link = rd64(link), n++) {
        if (!ok_at(link, 16)) return 0;
        uint64_t child = link - PANE_LINK;
        if (!ok_at(child, PANE_READ) || rd64(child + PANE_PARENT) != pane || !walk(child, depth + 1, seen, visit, ctx))
            return 0;
    }
    return 1;
}

static int record(void *ctx, uint64_t pane) {
    Instance *in = ctx;
    char nm[25];
    memcpy(nm, (const void *)(uintptr_t)(pane + PANE_NAME), 24);
    nm[24] = 0;
    char like[25];
    int letter, role = role_of(nm, like, &letter);
    if (!role || in->n >= MAX_TRACKED) return 1;
    uint64_t vt = rd64(pane);
    if (vt != vtable_of(nm)) return 1;
    Pane *p = &in->p[in->n++];
    memset(p, 0, sizeof *p);
    p->addr = pane; p->role = (uint8_t)role; p->letter = (uint8_t)letter; p->parent = rd64(pane + PANE_PARENT); p->vtable = vt;
    p->pair = (uint8_t)pane_pair(nm, role, letter);
    memcpy(p->name, nm, sizeof p->name);
    memcpy(p->like, like, sizeof p->like);
    p->text = nm[0] == 'T';
    if (p->text && !ok_at(pane, TB_END)) return 0;
    memcpy(p->xf, (const void *)(uintptr_t)(pane + PANE_XFORM), sizeof p->xf);
    p->origin = rd8(pane + PANE_ORIGIN);
    if (p->text) {
        p->position = rd8(pane + TB_POSITION);
        uint64_t buf = rd64(pane + TB_BUF);
        if (ok_at(buf, 4)) p->ch = rd16(buf), p->buf = role == R_LETTER ? buf : 0;
    }
    if (role == R_BASE) {
        uint64_t mat = rd64(pane + PANE_MATERIAL);
        if (ok_at(mat, MAT_TEXTURE + 8)) p->mat = mat, p->tex = rd64(mat + MAT_TEXTURE);
    }
    return 1;
}

typedef struct { const Instance *in; int k; } Match;
static int match(void *ctx, uint64_t pane) {
    Match *m = ctx;
    if (m->k < m->in->n && m->in->p[m->k].addr == pane) m->k++;
    return 1;
}

static int tree_live(const Instance *in) {
    if (!ok_at(in->layout, LYT_NAME + 8) || rd64(in->layout + LYT_ROOT) != in->root) return 0;
    Match m = {in, 0};
    int seen = 0;
    return walk(in->root, 0, &seen, match, &m) && m.k == in->n;
}

static Pane *find(Instance *in, const char *name) {
    for (int i = 0; i < in->n; i++)
        if (!strcmp(in->p[i].name, name)) return &in->p[i];
    return NULL;
}

static void shape_values(Instance *in) {
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i], *q = p->like[0] ? find(in, p->like) : NULL;
        memcpy(p->alt, p->xf, sizeof p->alt);
        p->alt_origin = p->origin; p->alt_position = p->position; p->alt_tex = p->tex;
        switch (p->role) {
        case R_LETTER:
            p->alt[0] = SLOTS[p->letter ^ 1][0]; p->alt[1] = SLOTS[p->letter ^ 1][1];
            break;
        case R_MOVE:
            if (q) p->alt[0] = q->xf[0], p->alt[1] = q->xf[1];
            else p->role = R_NONE;
            break;
        case R_LOOP: {
            Pane *a = find(in, "P_CaptureA_01"), *b = find(in, "P_CaptureB_01");
            if (a && b) p->alt[0] += b->xf[0] - a->xf[0], p->alt[1] += b->xf[1] - a->xf[1];
            else p->role = R_NONE;
            break;
        }
        case R_MIRROR:
            if (q) memcpy(p->alt, q->xf, sizeof p->alt), p->alt_origin = q->origin, p->alt_position = q->position;
            else p->role = R_NONE;
            break;
        case R_BASE:
            if (q) memcpy(p->alt + XF_ROTATE, q->xf + XF_ROTATE, (XF_N - XF_ROTATE) * sizeof(float)), p->alt_tex = q->tex ? q->tex : p->tex;
            else p->role = R_NONE;
            break;
        }
    }
}

static void carry(Instance *in, const Instance *old) {
    in->touched = old->touched; in->shape_now = old->shape_now;
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i];
        for (int k = 0; k < old->n; k++) {
            const Pane *o = &old->p[k];
            if (o->addr != p->addr || o->parent != p->parent || memcmp(o->name, p->name, sizeof p->name)) continue;
            if (old->touched && o->buf && o->buf == p->buf) p->ch = o->ch;
            if (old->shape_now && o->role) {
                memcpy(p->xf, o->xf, sizeof p->xf); p->origin = o->origin; p->position = o->position;
                if (o->mat && o->mat == p->mat) p->tex = o->tex;
            }
            break;
        }
    }
}

static int snapshot(Instance *in, uint64_t lyt, const Instance *old) {
    memset(in, 0, sizeof *in);
    in->layout = lyt; in->root = rd64(lyt + LYT_ROOT); in->name = rd64(lyt + LYT_NAME);
    int seen = 0;
    if (!ok_at(in->root, PANE_READ) || !walk(in->root, 0, &seen, record, in)) return 0;
    if (old) carry(in, old);
    shape_values(in);
    return 1;
}

static int put_bytes(uint64_t a, const void *v, size_t n) {
    if (!memcmp((const void *)(uintptr_t)a, v, n)) return 0;
    mem_thaw(a, n);
    memcpy((void *)(uintptr_t)a, v, n);
    return 1;
}
static void flag_or(uint64_t a, uint8_t bits) { *(volatile uint8_t *)(uintptr_t)a |= bits; }
static void flag_clear(uint64_t a, uint8_t bits) { *(volatile uint8_t *)(uintptr_t)a &= (uint8_t)~bits; }
static void text_changed(uint64_t tb) {
    mem_thaw(tb, TB_END);
    *(volatile uint16_t *)(uintptr_t)(tb + TB_FLAGS) |= TB_CHANGED;
    flag_clear(tb + PANE_TEXT_FLAGS, PANE_TEXT_SET);
}

static int put_xf(const Pane *p, const float *xf, int first, int n) {
    if (!put_bytes(p->addr + PANE_XFORM + 4 * (uint64_t)first, xf + first, 4 * (size_t)n)) return 0;
    flag_or(p->addr + PANE_FLAGS, PANE_DIRTY);
    return 1;
}

static int pane_ok(const Pane *p) {
    uint64_t a = p->addr;
    return ok_at(a, p->text ? TB_END : PANE_READ) && rd64(a) == p->vtable &&
           !memcmp((const void *)(uintptr_t)(a + PANE_NAME), p->name, 24) && rd64(a + PANE_PARENT) == p->parent &&
           (!p->buf || (rd64(a + TB_BUF) == p->buf && ok_at(p->buf, 4))) &&
           (!p->mat || (rd64(a + PANE_MATERIAL) == p->mat && ok_at(p->mat, MAT_TEXTURE + 8)));
}

static int apply_pane(const Pane *p, int shape, int v, int geo, int through, const uint16_t letters[4]) {
    const float *xf = shape ? p->alt : p->xf;
    int w = 0;
    if (p->role == R_LETTER && through && p->ch && p->buf) {
        uint16_t ch = v ? letters[p->letter] : p->ch;
        if (ch && (rd16(p->buf) != ch || rd16(p->addr + TB_LEN) != 1)) {
            const uint16_t text[2] = {ch, 0};
            const uint16_t one = 1;
            put_bytes(p->buf, text, sizeof text);
            put_bytes(p->addr + TB_LEN, &one, sizeof one);
            text_changed(p->addr);
            w++;
        }
    }
    if (!geo) return w;
    switch (p->role) {
    case R_LETTER:
    case R_MOVE:
    case R_LOOP:
        w += put_xf(p, xf, 0, 2);
        break;
    case R_MIRROR: {
        w += put_xf(p, xf, 0, XF_N);
        uint8_t origin = shape ? p->alt_origin : p->origin;
        uint8_t position = shape ? p->alt_position : p->position;
        if (put_bytes(p->addr + PANE_ORIGIN, &origin, 1)) flag_or(p->addr + PANE_FLAGS, PANE_DIRTY), w++;
        if (p->text && put_bytes(p->addr + TB_POSITION, &position, 1)) text_changed(p->addr), w++;
        break;
    }
    case R_BASE: {
        w += put_xf(p, xf, XF_ROTATE, XF_N - XF_ROTATE);
        uint64_t tex = shape ? p->alt_tex : p->tex;
        if (through && tex && p->mat && rd64(p->mat + MAT_TEXTURE) != tex) {
            put_bytes(p->mat + MAT_TEXTURE, &tex, sizeof tex);
            w++;
        }
        break;
    }
    }
    return w;
}

// in->shape_now: the slot pairs (SWAP_*) traded on screen now.
static int apply(Instance *in, int v) {
    int swaps = 0, w = 0;
    uint16_t letters[4];
    plan_now(v, letters, &swaps);
    if (!v) swaps = 0;
    if (!tree_live(in)) return -1;
    for (int i = 0; i < in->n; i++)
        if (in->p[i].role && !pane_ok(&in->p[i])) return -1;
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i];
        if (!p->role) continue;
        int geo = (swaps | in->shape_now) & p->pair;
        w += apply_pane(p, (swaps & p->pair) != 0, v, geo, 1, letters);
    }
    in->shape_now = swaps;
    return w;
}

static Instance *take_slot(void) {
    uint64_t now = plat_now_ms();
    for (int i = 0; i < MAX_INSTANCES; i++) {
        Instance *in = &inst[i];
        if (!in->layout) return in;
        if (!ok_at(in->layout, LYT_NAME + 8) || rd64(in->layout + LYT_ROOT) != in->root || rd64(in->layout + LYT_NAME) != in->name)
            return in;
    }
    for (int i = 0; i < MAX_INSTANCES; i++) {
        Instance *in = &inst[i];
        if (!in->touched && !in->shape_now) return in;
    }
    // Reclaim the stalest untouched-recently slot (not calculated for > FAIL_RETRY_MS).
    Instance *best = NULL;
    for (int i = 0; i < MAX_INSTANCES; i++) {
        if (now - inst[i].last_calc_ms >= FAIL_RETRY_MS && (!best || inst[i].last_calc_ms < best->last_calc_ms))
            best = &inst[i];
    }
    return best;
}

static int is_ours(uint64_t name) {
    static const char wanted[] = "DoCommand_00";
    return ok_at(name, sizeof wanted) && !memcmp((const void *)(uintptr_t)name, wanted, sizeof wanted);
}

void prompts_diamond_fn_hit(uint64_t addr, uint64_t x0) {
    if (addr != layout_calculate_addr()) return;
    prompts_controls_layout_hit(x0);   // the Controls page's lines (prompts_controls.c)
    if (!__atomic_load_n(&on, __ATOMIC_ACQUIRE)) return;
    int v = __atomic_load_n(&want, __ATOMIC_ACQUIRE);
    if (v < 0 || v >= PL_VAR_COUNT) return;
    if (!ok_at(x0, LYT_NAME + 8) || !ok_at(x0, LYT_ROOT + 8)) return;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) return;
    uint64_t name = rd64(x0 + LYT_NAME);
    unsigned slot = (unsigned)(x0 >> 4) & 255;
    if (other[slot].addr == x0 && other[slot].name == name && (!other[slot].until || plat_now_ms() < other[slot].until)) {
        __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
        return;
    }
    Instance *in = NULL;
    for (int i = 0; i < MAX_INSTANCES; i++)
        if (inst[i].layout == x0) in = &inst[i];
    if (in && (in->root != rd64(x0 + LYT_ROOT) || in->name != name)) {
        in->layout = 0;
        in = NULL;
    }
    if (!in) {
        if (!is_ours(name)) {
            other[slot].addr = x0; other[slot].name = name; other[slot].until = 0;
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            return;
        }
        if (!snapshot(&scratch, x0, NULL)) {
            other[slot].addr = x0; other[slot].name = name; other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            return;
        }
        in = take_slot();
        if (!in) {
            other[slot].addr = x0; other[slot].name = name; other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            return;
        }
        memcpy(in, &scratch, sizeof *in);
        rt_log("prompts: diamond: layout DoCommand_00 at %#llx, %d panes followed", (unsigned long long)x0, in->n);
    }
    uint64_t calc_ms = plat_now_ms();
    in->last_calc_ms = calc_ms;
    if (v || in->touched) {
        int w = apply(in, v);
        if (w < 0) {
            if (!snapshot(&scratch, x0, in)) {
                other[slot].addr = x0; other[slot].name = name; other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
                __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
                return;
            }
            memcpy(in, &scratch, sizeof *in);
            in->last_calc_ms = calc_ms;
            w = apply(in, v);
        }
        if (w > 0) in->touched = (v != 0) || in->touched;
        if (v == 0 && w >= 0) in->touched = 0;
    }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
}

void prompts_diamond_want(int variant) {
    __atomic_store_n(&want, variant, __ATOMIC_RELEASE);
    if (variant > 0 && __atomic_load_n(&on, __ATOMIC_ACQUIRE))
        __atomic_fetch_or(&g_fnprof, FNPROF_DIAMOND, __ATOMIC_SEQ_CST);
}

void prompts_diamond_start(void) {
    if (rt_game_version != 143 && rt_game_version != 121) return;
    __atomic_store_n(&on, 1, __ATOMIC_RELEASE);
    rt_log("prompts: diamond: ready (hooks nn::ui2d::Layout::Calculate when live switches away from nintendo)");
}
