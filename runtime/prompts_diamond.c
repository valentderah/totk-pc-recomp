// The action prompt's diamond follows the live prompts' variant (prompts_diamond.h). Offsets are game 1.4.3's nn::ui2d
// objects, read from the objects in guest memory (the action prompt is the layout named DoCommand_00, one of
// eui::ScreenMgr's screens, ScreenMgr::sInstance main+0x3acf960, see runtime/menu_cursor.c): a layout keeps its root
// pane at +0x18 and its name at +0x30; a pane its parent at +0x18, the list of its children at +0x20 (each link sits 8
// bytes into the child), its name at +0xb0 (24 bytes), its translate, rotate and scale floats from +0x30, the flag byte
// that makes the layout recalculate it at +0x58 and its origin at +0x5b; a TextBox keeps its UTF-16 text buffer at
// +0xd8, the length at +0x112, its flags at +0x114 and its text position at +0x116; a picture pane its material at
// +0xd8 and the material its texture at +0x58 (the enums below). The pane names and the positions the Xbox shape takes
// are the layout's own (tools/make_romfs_patches.py bflyt_xbox_diamond edits the same panes in the layout archive).
//
// The hook runs at the entry of nn::ui2d::Layout::Calculate (main+0x26a1c, x0 = the layout; the `hook main 26a1c` line of
// recomp/patches-v143.txt makes the lifter call prompts_diamond_fn_hit there), ~70 times a second per open layout, from
// changing worker threads. A layout that is not DoCommand_00 costs a table look-up; ours is compared with the wanted variant and only
// what differs is written, so a lost race, a layout made again or a switch heals at the next calculation. Only the panes of
// the layout being calculated are written, by the thread that calculates it, so the tree is alive. Before anything is
// written the layout's tree is walked from its root and every pane of the snapshot must be in it, in the order they were
// recorded (a freed pane keeps its bytes for a while, so its own fields prove nothing), and each is checked against the
// snapshot (class, name, parent, text buffer, material): a layout that fails gets a new snapshot, which takes the game's
// values of the panes that still are the snapshot's from the old one (carry), so a snapshot never takes our own values
// for the game's. A layout whose root or name changed, or that is gone, is dropped without a write: its panes went with
// the tree the game destroyed, and memory it freed may be another object's now. A slot that holds panes we changed is
// never given to another layout, but for one whose layout the screen manager lists no more (take_slot).
//
// What a variant changes in the layout (every value comes from the game's own pane values, snapshotted when the instance
// is first seen, so the Switch shape and the nintendo variant are always the game's):
//  - the letter boxes T_<A|B|X|Y>_<nn>: the character the variant gives their letter, and for the Xbox shape the place of
//    their partner (A<->B, X<->Y); the text is rewritten as the game's TextBox::SetString does (character, length, the
//    text-changed bits);
//  - the Xbox shape: each button's pane (N_Btn*) and hold flash (P_Capture*_01..03) takes its partner's place, the hold
//    flashes of A (N_LoopA_03) the same move, the X and Y flash, window and guide text panes trade places, origin, scale
//    and text position (the left button's text reaches left), and the lit base images (P_Base*) take their partner's
//    rotation, scale and texture. That is bflyt_xbox_diamond of tools/make_romfs_patches.py, field by field.
// The geometry (positions, flags, textures) is written on every calculation only while the Xbox shape shows, compared
// first, so a pane the game animates is held at the shape's value; a variant of the Switch shape writes only the letters,
// and the geometry once, when the shape comes back from the Xbox one.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "layout.h"
#include "platform/platform.h"
#include "prompts_diamond.h"

#define LAYOUT_CALCULATE (MOD_MAIN_BASE + 0x26a1cull)   // nn::ui2d::Layout::Calculate(this)
#define MAX_INSTANCES 4
#define MAX_TRACKED 64
#define MAX_WALK 400
#define FAIL_RETRY_MS 2000   // a layout whose snapshot failed is looked at again after this long

// nn::ui2d::Layout
enum { LYT_ROOT = 0x18, LYT_NAME = 0x30 };
// nn::ui2d::Pane
enum { PANE_PARENT = 0x18, PANE_CHILDREN = 0x20, PANE_LINK = 0x8, PANE_XFORM = 0x30, PANE_FLAGS = 0x58, PANE_ORIGIN = 0x5b,
       PANE_TEXT_FLAGS = 0x5c, PANE_NAME = 0xb0, PANE_MATERIAL = 0xd8, PANE_READ = 0xe0 };
// translate (3 floats), rotate (3) and scale (2) are contiguous from PANE_XFORM: the 32 bytes the layout file keeps at
// +0x2C of a pane section
enum { XF_ROTATE = 3, XF_N = 8, PANE_DIRTY = 0x10 };
// nn::ui2d::TextBox
enum { TB_BUF = 0xd8, TB_LEN = 0x112, TB_FLAGS = 0x114, TB_POSITION = 0x116, TB_END = 0x118, TB_CHANGED = 0x4,
       PANE_TEXT_SET = 0x10 };
// nn::ui2d::Material: the texture a picture draws
enum { MAT_TEXTURE = 0x58 };
// the vtables of the panes (a pane's first 8 bytes), from main's base: Pane, Picture, TextBox, Window
enum { VT_PANE = 0x391ba18, VT_PICTURE = 0x391bc88, VT_TEXTBOX = 0x391bf00, VT_WINDOW = 0x391c558 };

enum { R_NONE, R_LETTER, R_MOVE, R_LOOP, R_MIRROR, R_BASE };

typedef struct {
    uint64_t addr;       // the pane
    uint64_t vtable, parent, buf, mat;   // its class, and what it pointed to: its parent, a TextBox's text buffer, a picture's material (0: none)
    char name[25], like[25];   // like: the pane whose values the Xbox shape takes; a pane freed and made again is noticed by name and parent
    uint8_t role, letter, text, origin, position, alt_origin, alt_position;   // letter: 0..3 for A B X Y; text: a TextBox
    uint8_t told;        // TOTK_PROMPTS_DIAMOND_STATS: the game's rewrite of this pane was logged
    uint16_t ch;
    float xf[XF_N], alt[XF_N];   // as the game made it; as the Xbox shape wants it
    uint64_t tex, alt_tex;       // a base: the material's texture
} Pane;

typedef struct {
    uint64_t layout, root, name;   // the layout and what identifies it: a layout made again at its address differs in one
    int n;
    Pane p[MAX_TRACKED];
    int touched;                   // something of the game's was changed (variant 0 restores it)
    int shape_now;                 // the geometry written is the Xbox shape's
    int logged;                    // the variant of the last log line
    uint64_t changes;              // calculations that found something to write
    uint64_t absent_at;            // when take_slot found the layout in no screen of the game (ms; 0: it is, or not looked at)
} Instance;

static volatile int32_t on;           // the diamond's data is there
static volatile int32_t want = -1;    // the variant to show; -1 none yet
static PromptsLiveDiamond data[PL_VARIANTS];
static Instance inst[MAX_INSTANCES];
static Instance scratch;              // a snapshot in the making: a slot takes it only once it worked
static int next_slot;
static volatile int32_t busy;         // one thread at a time changes panes (and owns scratch, inst, next_slot)
// layouts not followed: address and name pointer; until: 0 for a layout that is not DoCommand_00, else the time (ms) a
// DoCommand_00 whose snapshot failed is tried again
static struct { uint64_t addr, name, until; } other[256];
static int stats_on;                  // TOTK_PROMPTS_DIAMOND_STATS=1: the cost of the hook per call, in the log
static volatile int32_t stats_busy;   // the counters below belong to one thread at a time
static struct { uint64_t n, ns, max, ours_n, ours_ns, ours_max, at; } stats;

static uint64_t rd64(uint64_t a) { uint64_t v; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint16_t rd16(uint64_t a) { uint16_t v; memcpy(&v, (const void *)(uintptr_t)a, 2); return v; }
static uint8_t rd8(uint64_t a) { return *(const volatile uint8_t *)(uintptr_t)a; }
static int ok_at(uint64_t p, uint64_t n) { return p >= 0x10000 && p < (1ull << 47) && mem_guest_readable(p, n); }

// ---- what the layout is made of
static const struct { const char *name, *like; int role; } FIXED[] = {
    // a button and its bar: the partner's place (DIAMOND_MOVES)
    {"N_BtnA_00", "N_BtnB_00", R_MOVE}, {"N_BtnA_01", "N_BtnB_00", R_MOVE}, {"N_CompanionBtnA_00", "N_BtnB_00", R_MOVE},
    {"N_BtnB_00", "N_BtnA_00", R_MOVE}, {"N_BtnX_00", "N_BtnY_00", R_MOVE}, {"N_BtnY_00", "N_BtnX_00", R_MOVE},
    // A's hold flashes sit as far right of the diamond as its repeated-press ones (the move of P_CaptureA_01 to B's)
    {"N_LoopA_03", "", R_LOOP},
    // X and Y trade the side their bar reaches to (DIAMOND_MIRROR)
    {"P_CaptureX_00", "P_CaptureY_00", R_MIRROR}, {"P_CaptureY_00", "P_CaptureX_00", R_MIRROR},
    {"W_BaseX_00", "W_BaseY_00", R_MIRROR}, {"W_BaseY_00", "W_BaseX_00", R_MIRROR},
    {"T_GuideX_00", "T_GuideY_00", R_MIRROR}, {"T_GuideY_00", "T_GuideX_00", R_MIRROR},
    {"T_GuideX_TW", "T_GuideY_TW", R_MIRROR}, {"T_GuideY_TW", "T_GuideX_TW", R_MIRROR},
    // the lit base image: rotation, scale and texture of the partner's (DIAMOND_BASES)
    {"P_BaseA_00", "P_BaseB_00", R_BASE}, {"P_BaseA_01", "P_BaseB_00", R_BASE}, {"P_BaseB_00", "P_BaseA_00", R_BASE},
    {"P_BaseX_00", "P_BaseY_00", R_BASE}, {"P_BaseY_00", "P_BaseX_00", R_BASE},
};
// the places of the letters around a diamond, by the button the letter names (DIAMOND_SLOTS): A B X Y; the Xbox shape puts
// each at its partner's
static const float SLOTS[4][2] = {{39, 1}, {2, -39}, {1, 39}, {-38, 0}};

static int letter_index(char c) {
    const char *at = c ? strchr("ABXY", c) : NULL;
    return at ? (int)(at - "ABXY") : -1;
}

// The role of a pane by its name; like: the name of the pane the Xbox shape takes its values from; *letter: 0..3 of
// a letter box
static int role_of(const char *nm, char like[25], int *letter) {
    like[0] = 0;
    *letter = 0;
    int l = nm[0] == 'T' && nm[1] == '_' && nm[3] == '_' ? letter_index(nm[2]) : -1;
    if (l >= 0 && nm[4] >= '0' && nm[4] <= '9' && nm[5] >= '0' && nm[5] <= '9' && !nm[6]) {
        *letter = l;   // T_<letter>_<nn>: a letter around a diamond (T_Name_00 and the like are not these)
        return R_LETTER;
    }
    l = !strncmp(nm, "P_Capture", 9) ? letter_index(nm[9]) : -1;
    if (l >= 0 && !strncmp(nm + 10, "_0", 2) && nm[12] >= '1' && nm[12] <= '3' && !nm[13]) {   // the hold flashes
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

// ---- the instance: its panes and the values the game made them with
// The class of a pane by its name's prefix (N_ a plain pane, P_ a picture, T_ a text box, W_ a window): the vtable it must
// have; 0 for a name that has no class
static uint64_t vtable_of(const char *nm) {
    switch (nm[0]) {
    case 'N': return MOD_MAIN_BASE + VT_PANE;
    case 'P': return MOD_MAIN_BASE + VT_PICTURE;
    case 'T': return MOD_MAIN_BASE + VT_TEXTBOX;
    case 'W': return MOD_MAIN_BASE + VT_WINDOW;
    }
    return 0;
}

// The one walk of a layout's tree, for the snapshot and for the check before every write: the children of a pane in order,
// each readable and naming the pane that lists it as its parent, within the depth, pane and sibling bounds. visit sees
// each pane before its children and returns 0 to fail the walk.
typedef int (*Visit)(void *ctx, uint64_t pane);
static int walk(uint64_t pane, int depth, int *seen, Visit visit, void *ctx) {
    if (depth > 12 || ++*seen > MAX_WALK || !ok_at(pane, PANE_READ) || !visit(ctx, pane)) return 0;
    uint64_t head = pane + PANE_CHILDREN;
    int n = 0;
    for (uint64_t link = rd64(head); link != head && n < 64; link = rd64(link), n++) {
        if (!ok_at(link, 16)) return 0;
        uint64_t child = link - PANE_LINK;
        if (!ok_at(child, PANE_READ) || rd64(child + PANE_PARENT) != pane || !walk(child, depth + 1, seen, visit, ctx)) return 0;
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
    if (vt != vtable_of(nm)) {   // a pane named like one of the diamond's that is another class: its fields are not these
        static int told;
        if (told++ < 3) rt_log("prompts: diamond: %s at %#llx has vtable %#llx, not its class's: left alone", nm, (unsigned long long)pane, (unsigned long long)vt);
        return 1;
    }
    Pane *p = &in->p[in->n++];
    memset(p, 0, sizeof *p);
    p->addr = pane, p->role = (uint8_t)role, p->letter = (uint8_t)letter, p->parent = rd64(pane + PANE_PARENT), p->vtable = vt;
    memcpy(p->name, nm, sizeof p->name);
    memcpy(p->like, like, sizeof p->like);
    p->text = nm[0] == 'T';   // the panes of the diamond that start with T_ are TextBoxes
    if (p->text && !ok_at(pane, TB_END)) return 0;   // the fields of a TextBox reach past PANE_READ
    memcpy(p->xf, (const void *)(uintptr_t)(pane + PANE_XFORM), sizeof p->xf);
    p->origin = rd8(pane + PANE_ORIGIN);
    if (p->text) {
        p->position = rd8(pane + TB_POSITION);
        uint64_t buf = rd64(pane + TB_BUF);
        if (ok_at(buf, 4)) p->ch = rd16(buf), p->buf = role == R_LETTER ? buf : 0;   // only a letter's buffer is written
    }
    if (role == R_BASE) {
        uint64_t mat = rd64(pane + PANE_MATERIAL);
        if (ok_at(mat, MAT_TEXTURE + 8)) p->mat = mat, p->tex = rd64(mat + MAT_TEXTURE);
    }
    return 1;
}

// The snapshot's panes were recorded in the order the walk meets them, so the live tree holds them all when meeting
// each one's address in turn
typedef struct { const Instance *in; int k; } Match;
static int match(void *ctx, uint64_t pane) {
    Match *m = ctx;
    if (m->k < m->in->n && m->in->p[m->k].addr == pane) m->k++;
    return 1;
}

// 1 when every pane of the snapshot is in the tree the layout holds now, in the order it was recorded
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

// What the Xbox shape wants of each pane, from the originals; a pane whose partner is missing is left alone
static void shape_values(Instance *in) {
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i], *q = p->like[0] ? find(in, p->like) : NULL;
        memcpy(p->alt, p->xf, sizeof p->alt);
        p->alt_origin = p->origin, p->alt_position = p->position, p->alt_tex = p->tex;
        switch (p->role) {
        case R_LETTER:
            p->alt[0] = SLOTS[p->letter ^ 1][0], p->alt[1] = SLOTS[p->letter ^ 1][1];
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

// A snapshot taken while our values are in some panes: a pane that is one of old's (same address, name and parent) has
// the game's values old kept, not the ones it holds now. Only what we wrote is carried: a letter when the text buffer is
// the same one, the geometry while the Xbox shape was written (the texture when the material is the same one). Reads
// nothing of the old tree's memory and writes nothing.
static void carry(Instance *in, const Instance *old) {
    in->touched = old->touched, in->shape_now = old->shape_now;
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i];
        for (int k = 0; k < old->n; k++) {
            const Pane *o = &old->p[k];
            if (o->addr != p->addr || o->parent != p->parent || memcmp(o->name, p->name, sizeof p->name)) continue;
            if (old->touched && o->buf && o->buf == p->buf) p->ch = o->ch;
            if (old->shape_now && o->role) {
                memcpy(p->xf, o->xf, sizeof p->xf), p->origin = o->origin, p->position = o->position;
                if (o->mat && o->mat == p->mat) p->tex = o->tex;
            }
            break;
        }
    }
}

// old: the instance of the same layout whose panes may hold our values (NULL: none)
static int snapshot(Instance *in, uint64_t lyt, const Instance *old) {
    memset(in, 0, sizeof *in);
    in->layout = lyt, in->root = rd64(lyt + LYT_ROOT), in->name = rd64(lyt + LYT_NAME);
    int seen = 0;
    if (!ok_at(in->root, PANE_READ) || !walk(in->root, 0, &seen, record, in)) return 0;
    if (old) carry(in, old);
    shape_values(in);
    in->logged = -1;
    return 1;
}

// ---- writing: compare first, and only the difference goes to the game's memory
static int put_bytes(uint64_t a, const void *v, size_t n) {
    if (!memcmp((const void *)(uintptr_t)a, v, n)) return 0;
    mem_thaw(a, n);   // a frozen region (graphics upload candidates) would fault on the write
    memcpy((void *)(uintptr_t)a, v, n);
    return 1;
}
static void flag_or(uint64_t a, uint8_t bits) { *(volatile uint8_t *)(uintptr_t)a |= bits; }
static void flag_clear(uint64_t a, uint8_t bits) { *(volatile uint8_t *)(uintptr_t)a &= (uint8_t)~bits; }
// as TextBox::SetString ends: the text-changed bit of the box, and the pane's bit that says the text is laid out
static void text_changed(uint64_t tb) {
    mem_thaw(tb, TB_END);
    *(volatile uint16_t *)(uintptr_t)(tb + TB_FLAGS) |= TB_CHANGED;
    flag_clear(tb + PANE_TEXT_FLAGS, PANE_TEXT_SET);
}

// floats [first, first + n) of the pane's transform; 1 when written
static int put_xf(const Pane *p, const float *xf, int first, int n) {
    if (!put_bytes(p->addr + PANE_XFORM + 4 * (uint64_t)first, xf + first, 4 * (size_t)n)) return 0;
    flag_or(p->addr + PANE_FLAGS, PANE_DIRTY);
    return 1;
}

// 1 when the pane is still the one that was snapshotted (same class, name and parent) and the range its fields are in is readable
static int pane_same(const Pane *p) {
    uint64_t a = p->addr;
    return ok_at(a, p->text ? TB_END : PANE_READ) && rd64(a) == p->vtable &&
           !memcmp((const void *)(uintptr_t)(a + PANE_NAME), p->name, 24) && rd64(a + PANE_PARENT) == p->parent;
}

// 1 when, besides, the memory the pane points to and apply_pane writes through (a letter's text buffer, a base's
// material) is the snapshot's and readable
static int pane_ok(const Pane *p) {
    return pane_same(p) && (!p->buf || (rd64(p->addr + TB_BUF) == p->buf && ok_at(p->buf, 4))) &&
           (!p->mat || (rd64(p->addr + PANE_MATERIAL) == p->mat && ok_at(p->mat, MAT_TEXTURE + 8)));
}

// The letter of a text pane, then (geo) its geometry: the Xbox shape's when shape, else the game's own. through: the
// pane's buffer and material are the snapshot's, so they may be written through.
static int apply_pane(const Pane *p, int shape, int v, int geo, int through) {
    const float *xf = shape ? p->alt : p->xf;
    int w = 0;
    // A box whose character was not read (p->ch 0: empty when snapshotted, the game sets it later) is not written: it could
    // not be given back, and its buffer is not known to hold the character and the end
    if (p->role == R_LETTER && through && p->ch && p->buf) {
        uint16_t ch = v ? data[v].letter[p->letter] : p->ch;
        if (ch && (rd16(p->buf) != ch || rd16(p->addr + TB_LEN) != 1)) {
            const uint16_t text[2] = {ch, 0};
            put_bytes(p->buf, text, sizeof text);
            const uint16_t one = 1;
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
        uint8_t origin = shape ? p->alt_origin : p->origin, position = shape ? p->alt_position : p->position;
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

// Makes the instance show variant v. -1 when a pane is not what it was (the layout was made again) or is not in the tree
// the layout holds now (a child the game freed while the root stayed): nothing is written and the caller takes a new
// snapshot; else the number of values written. The panes' own fields prove nothing about a freed pane: its memory may
// still hold what it did, so the live tree is walked first.
static int apply(Instance *in, int v) {
    int shape = v > 0 && (data[v].flags & PL_DIAMOND_XBOX), w = 0;
    if (!tree_live(in)) return -1;
    for (int i = 0; i < in->n; i++)
        if (in->p[i].role && !pane_ok(&in->p[i])) return -1;
    int geo = shape || in->shape_now;   // the Switch shape's geometry is the game's: written only to undo the Xbox one
    for (int i = 0; i < in->n; i++) {
        Pane *p = &in->p[i];
        if (!p->role) continue;
        int pw = apply_pane(p, shape, v, geo, 1);
        if (pw && stats_on && in->logged == v && !p->told) {   // the game changed it after our write: it animates the pane
            p->told = 1;
            rt_log("prompts: diamond: the game changed %s after variant %s wrote it", p->name, prompts_live_variant_name(v));
        }
        w += pw;
    }
    in->shape_now = shape;
    return w;
}

// The slot a new layout takes: a free one, or one whose layout is gone (its panes are not written: they went with the
// tree); else one that holds nothing of ours, which is logged; else one that holds a layout whose panes we changed and
// that the game freed. A layout the game frees while it shows a variant (a reload builds its screens again) is not
// calculated again, so nothing tells the slot it is gone but the screen manager's list: the slot is given up when the list
// lacks its layout in two checks FAIL_RETRY_MS apart (a layout that finds no slot is looked at again that long after, so
// they come with the new layout's tries) and the layout was not calculated in between (the hook clears absent_at). Its
// panes are not written: they went with the tree. NULL when every slot holds a layout that may be alive and whose panes
// we changed: writing to one from this thread would race the thread that calculates it, and giving it up would let a
// later snapshot take our values for the game's.
static Instance *take_slot(void) {
    for (int i = 0; i < MAX_INSTANCES; i++) {
        Instance *in = &inst[i];
        if (!in->layout) return in;
        if (!ok_at(in->layout, LYT_NAME + 8) || rd64(in->layout + LYT_ROOT) != in->root || rd64(in->layout + LYT_NAME) != in->name)
            return in;
    }
    static int told;
    for (int k = 0; k < MAX_INSTANCES; k++) {
        Instance *in = &inst[(next_slot + k) % MAX_INSTANCES];
        if (in->touched || in->shape_now) continue;
        next_slot = (int)(in - inst) + 1;
        if (told++ < 8)
            rt_log("prompts: diamond: all %d slots hold live layouts; the one at %#llx, which is not changed, is given up",
                   MAX_INSTANCES, (unsigned long long)in->layout);
        return in;
    }
    uint64_t now = plat_now_ms();
    for (int i = 0; i < MAX_INSTANCES; i++) {
        Instance *in = &inst[i];
        if (menu_cursor_layout_listed(in->layout) != 0) {   // listed, or the list cannot be read: not known to be gone
            in->absent_at = 0;
            continue;
        }
        if (!in->absent_at) in->absent_at = now;
        else if (now - in->absent_at >= FAIL_RETRY_MS) {
            rt_log("prompts: diamond: the layout at %#llx is in no screen of the game any more: its slot is given up",
                   (unsigned long long)in->layout);
            return in;
        }
    }
    return NULL;
}

// ---- the hook
static void note_stats(uint64_t t0, int ours) {
    uint64_t dt = plat_now_ns() - t0;
    if (__atomic_exchange_n(&stats_busy, 1, __ATOMIC_ACQUIRE)) return;   // a debug counter: a call that finds it taken is not counted
    stats.n++, stats.ns += dt;
    if (dt > stats.max) stats.max = dt;
    if (ours) {
        stats.ours_n++, stats.ours_ns += dt;
        if (dt > stats.ours_max) stats.ours_max = dt;
    }
    uint64_t now = plat_now_ms();
    if (!stats.at) stats.at = now;
    if (now - stats.at >= 5000) {
        rt_log("prompts: diamond: %llu hook calls, %.0f ns each (max %llu ns); %llu of the layout's, %.0f ns each (max %llu ns)",
               (unsigned long long)stats.n, (double)stats.ns / (double)stats.n, (unsigned long long)stats.max,
               (unsigned long long)stats.ours_n, stats.ours_n ? (double)stats.ours_ns / (double)stats.ours_n : 0,
               (unsigned long long)stats.ours_max);
        memset(&stats, 0, sizeof stats);
        stats.at = now;
    }
    __atomic_store_n(&stats_busy, 0, __ATOMIC_RELEASE);
}

static int is_ours(uint64_t name) {
    static const char wanted[] = "DoCommand_00";
    return ok_at(name, sizeof wanted) && !memcmp((const void *)(uintptr_t)name, wanted, sizeof wanted);
}

// x0 is the layout the game is calculating, so reading its own fields is as safe as the game's
void prompts_diamond_fn_hit(uint64_t addr, uint64_t x0) {
    if (addr != LAYOUT_CALCULATE || !__atomic_load_n(&on, __ATOMIC_ACQUIRE)) return;
    int v = __atomic_load_n(&want, __ATOMIC_ACQUIRE);
    if (v < 0 || v >= PL_VARIANTS) return;
    uint64_t t0 = stats_on ? plat_now_ns() : 0;
    uint64_t name = rd64(x0 + LYT_NAME);
    unsigned slot = (unsigned)(x0 >> 4) & 255;
    int ours = 0;
    if (other[slot].addr == x0 && other[slot].name == name && (!other[slot].until || plat_now_ms() < other[slot].until))
        goto done;
    if (__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) goto done;   // another thread is at the panes: the next call
    Instance *in = NULL;
    for (int i = 0; i < MAX_INSTANCES; i++)
        if (inst[i].layout == x0) in = &inst[i];
    if (in && (in->root != rd64(x0 + LYT_ROOT) || in->name != name)) {   // made again: the old panes went with the old tree
        in->layout = 0, in = NULL;   // dropped without a write, the new tree holds the game's values
    }
    if (!in) {
        if (!is_ours(name)) {
            other[slot].addr = x0, other[slot].name = name, other[slot].until = 0;
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            goto done;
        }
        // Not in a slot until it worked, and not tried at every calculation (70 a second, each a walk of the panes) after
        // it failed: the failure is remembered for FAIL_RETRY_MS, with the layouts that are not ours.
        if (!snapshot(&scratch, x0, NULL)) {
            static int told;
            other[slot].addr = x0, other[slot].name = name, other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
            if (told++ < 3) rt_log("prompts: diamond: the panes of the layout at %#llx are not as expected", (unsigned long long)x0);
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            goto done;
        }
        in = take_slot();
        if (!in) {   // every slot holds a layout we changed: this one is not followed, and looked at again later
            static int told;
            other[slot].addr = x0, other[slot].name = name, other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
            if (told++ < 3)
                rt_log("prompts: diamond: the layout at %#llx is not followed: all %d slots hold layouts with panes changed",
                       (unsigned long long)x0, MAX_INSTANCES);
            __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
            goto done;
        }
        memcpy(in, &scratch, sizeof *in);
        rt_log("prompts: diamond: layout DoCommand_00 at %#llx, %d panes followed (thread %u)", (unsigned long long)x0, in->n,
               plat_thread_id());
        if (stats_on) {   // which panes: a pane the layout lacks is left alone, so this tells what a variant cannot move
            char names[MAX_TRACKED * 20];
            size_t at = 0;
            for (int i = 0; i < in->n && at < sizeof names; i++) {
                int n = snprintf(names + at, sizeof names - at, " %s%s", in->p[i].name, in->p[i].role ? "" : "(dropped)");
                if (n < 0 || (size_t)n >= sizeof names - at) break;
                at += (size_t)n;
            }
            rt_log("prompts: diamond: panes:%s", names);
        }
    }
    ours = 1;
    in->absent_at = 0;   // calculated now: alive
    if (v || in->touched) {
        int w = apply(in, v);
        if (w < 0) {   // a pane of the layout was made again
            static int told;
            if (told++ < 8) rt_log("prompts: diamond: the layout at %#llx was made again", (unsigned long long)x0);
            // The new snapshot takes the game's values of the panes that are still ours from the old one. If it fails
            // the old one stays in its slot, so the retry carries from it too, and nothing is written meanwhile.
            if (!snapshot(&scratch, x0, in)) {
                other[slot].addr = x0, other[slot].name = name, other[slot].until = plat_now_ms() + FAIL_RETRY_MS;
                __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
                goto done;
            }
            memcpy(in, &scratch, sizeof *in);
            w = apply(in, v);
            if (w < 0) {   // the new snapshot does not pass either: the next calculation tries again, the slot's marks stay
                __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
                goto done;
            }
        }
        if (w > 0) {
            in->touched = v != 0 || in->touched;
            if (in->logged != v)
                rt_log("prompts: diamond: %s: %d values written (thread %u, world %lld ms)", prompts_live_variant_name(v), w,
                       plat_thread_id(), (long long)(frame_step_world_us() / 1000));
            else if (++in->changes % 1000 == 0)
                rt_log("prompts: diamond: the game changed the diamond again %llu times since", (unsigned long long)in->changes);
            in->logged = v;
        } else if (w == 0 && in->logged < 0) in->logged = v;
        if (v == 0 && w >= 0) in->touched = 0;   // nothing of ours is left in the panes
    }
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
done:
    if (stats_on) note_stats(t0, ours);
}

// The hook (a check of every hooked function's entry) starts at the first variant but 0 and stays on: while the game's own
// prompts show nothing is changed, and the diamond is snapshotted at the layout's next calculation after it starts.
void prompts_diamond_want(int variant) {
    __atomic_store_n(&want, variant, __ATOMIC_RELEASE);
    if (variant > 0 && __atomic_load_n(&on, __ATOMIC_ACQUIRE))
        __atomic_fetch_or(&g_fnprof, FNPROF_DIAMOND, __ATOMIC_SEQ_CST);
}

void prompts_diamond_start(const PromptsLiveFile *f) {
    if (!f->has_diamond) {
        rt_log("prompts: diamond: left alone, prompts-live.bin is format version %u without its data (run the setup again)",
               f->version);
        return;
    }
    memcpy(data, f->diamond, sizeof data);
    const char *s = getenv("TOTK_PROMPTS_DIAMOND_STATS");
    stats_on = s && *s && strcmp(s, "0");
    __atomic_store_n(&on, 1, __ATOMIC_RELEASE);
    rt_log("prompts: diamond: on, hooking nn::ui2d::Layout::Calculate from the first variant but nintendo's");
}
