// The action prompt's diamond of the live prompts (runtime/prompts_diamond.c) on a layout made in host memory with the
// game's pane values: what each variant writes, that the game's own values come back with variant 0, that nothing is
// written twice, and that a layout that is not DoCommand_00 or lacks a pane is left alone. Guest addresses are host
// pointers here, as in the game.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "layout.h"
#include "prompts_diamond.h"

// ---- what prompts_diamond.c takes from the runtime
volatile int g_fnprof;
static int thaws;
void rt_log(const char *fmt, ...) {
    if (!getenv("TOTK_CHECK_VERBOSE")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  [log] ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}
static int reads;   // memory checks made: a layout the hook does not look at again costs none
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a, (void)n; reads++; return 1; }
void mem_thaw(uint64_t a, uint64_t n) { (void)a, (void)n; thaws++; }
static uint64_t now_ns;
uint64_t plat_now_ns(void) { return now_ns; }
uint32_t plat_thread_id(void) { return 1; }
int64_t frame_step_world_us(void) { return 0; }
// the screen manager's list (menu_cursor.c): every layout listed, none known, or only those of alive[]
static int list_mode = 1;   // 1: every layout is listed; -1: the list cannot be read; 0: only alive[]
static uint64_t alive[16];
static int nalive;
int menu_cursor_layout_listed(uint64_t layout) {
    if (list_mode) return list_mode;
    for (int i = 0; i < nalive; i++)
        if (alive[i] == layout) return 1;
    return 0;
}

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

#define CALCULATE (MOD_MAIN_BASE + 0x26a1cull)
enum { BLOCK = 0x200, MAX_PANES = 80, TEXT_BUF = 8 };

// ---- a pane the way nn::ui2d lays it out in memory (runtime/prompts_diamond.c): parent +0x18, children list head +0x20,
// own link +0x8, transform +0x30 (translate, rotate, scale), flags +0x58, origin +0x5b, name +0xb0, a TextBox's buffer
// +0xd8 (length +0x112, flags +0x114, text position +0x116) or a picture's material +0xd8 (texture +0x58)
typedef struct { _Alignas(16) uint8_t b[BLOCK]; } Block;
typedef struct { const char *name; float xf[8]; uint8_t origin, position; } Spec;

// the pane's vtable (its first 8 bytes), offsets from main's base as the RE probe found them in game 1.4.3: a plain pane
// (N_), a picture (P_), a text box (T_), a window (W_), the root; the check of the class by the pane's name prefix
enum { VT_PANE = 0x391ba18, VT_PICTURE = 0x391bc88, VT_TEXTBOX = 0x391bf00, VT_WINDOW = 0x391c558, VT_ROOT = 0x391bdc8 };
static uint64_t vtable_of(char prefix) {
    return prefix == 'N' ? VT_PANE : prefix == 'P' ? VT_PICTURE : prefix == 'T' ? VT_TEXTBOX : prefix == 'W' ? VT_WINDOW : VT_ROOT;
}

static uint64_t addr(const void *p) { return (uint64_t)(uintptr_t)p; }
static void set64(void *p, size_t off, uint64_t v) { memcpy((uint8_t *)p + off, &v, 8); }
static uint64_t get64(const void *p, size_t off) { uint64_t v; memcpy(&v, (const uint8_t *)p + off, 8); return v; }
static float getf(const void *p, size_t off) { float v; memcpy(&v, (const uint8_t *)p + off, 4); return v; }
static uint16_t get16(const void *p, size_t off) { uint16_t v; memcpy(&v, (const uint8_t *)p + off, 2); return v; }

static void adopt(Block *parent, Block *child) {   // the child's link goes to the end of the parent's circular list
    uint64_t head = addr(parent->b) + 0x20, link = addr(child->b) + 0x8;
    uint64_t tail = get64(parent->b, 0x28);
    memcpy((void *)(uintptr_t)tail, &link, 8);   // tail->next
    set64(child->b, 0x8, head), set64(child->b, 0x10, tail), set64(parent->b, 0x28, link);
    set64(child->b, 0x18, addr(parent->b));
}

// kind: a letter box ('L', its buffer holds the letter it is named for), a guide text ('G'), a picture with a texture ('P')
static Block *pane(Block *parent, const Spec *s, char kind, uint64_t tex) {
    Block *p = calloc(1, sizeof *p);
    set64(p->b, 0, MOD_MAIN_BASE + vtable_of(s->name[0]));
    set64(p->b, 0x20, addr(p->b) + 0x20), set64(p->b, 0x28, addr(p->b) + 0x20);   // no children: the list head points at itself
    memcpy(p->b + 0xb0, s->name, strlen(s->name));
    memcpy(p->b + 0x30, s->xf, sizeof s->xf);
    p->b[0x5b] = s->origin;
    if (kind == 'L' || kind == 'G') {
        uint16_t *buf = calloc(TEXT_BUF, 2);
        buf[0] = kind == 'L' ? (uint16_t)s->name[2] : 'G';
        set64(p->b, 0xd8, addr(buf));
        uint16_t len = kind == 'L' ? 1 : 5, flags = 0x104;
        memcpy(p->b + 0x112, &len, 2), memcpy(p->b + 0x114, &flags, 2);
        p->b[0x116] = s->position;
    } else if (kind == 'P') {
        Block *material = calloc(1, sizeof *material);
        set64(material->b, 0x58, tex);
        set64(p->b, 0xd8, addr(material->b));
    }
    if (parent) adopt(parent, p);
    return p;
}

// The values of the game's DoCommand_00 (a dump of its pane tree, 1.4.3), in layout units: the letters around a diamond
// stand where the Switch has them (around A: B below, X above, Y at the left), X's guide reaches right and Y's left.
#define XY(x, y) {x, y, 0, 0, 0, 0, 1, 1}
static const struct { Spec s; char kind; } PANES[] = {
    {{"N_LoopA_00", XY(0, 0)}, 0},
    {{"T_B_00", XY(2, -39)}, 'L'}, {{"T_X_00", XY(1, 39)}, 'L'}, {{"T_Y_00", XY(-38, 0)}, 'L'},
    {{"T_A_01", XY(39, 1)}, 'L'}, {{"T_X_01", XY(1, 39)}, 'L'}, {{"T_Y_01", XY(-38, 0)}, 'L'},
    {{"T_A_02", XY(39, 1)}, 'L'}, {{"T_B_02", XY(2, -39)}, 'L'}, {{"T_Y_02", XY(-38, 0)}, 'L'},
    {{"T_A_03", XY(39, 1)}, 'L'}, {{"T_B_03", XY(2, -39)}, 'L'}, {{"T_X_03", XY(1, 39)}, 'L'},
    {{"T_Name_00", XY(7, 7)}, 'G'},   // text that only looks like a letter pane
    {{"N_BtnA_00", XY(39, 0)}, 0}, {{"N_BtnA_01", XY(39, 0)}, 0}, {{"N_CompanionBtnA_00", XY(39, 0)}, 0},
    {{"N_BtnB_00", XY(0, -39)}, 0}, {{"N_BtnX_00", XY(0, 39)}, 0}, {{"N_BtnY_00", XY(-39, 0)}, 0},
    {{"P_CaptureA_01", XY(129, 6)}, 0}, {{"P_CaptureA_02", XY(129, 6)}, 0}, {{"P_CaptureA_03", XY(129, 6)}, 0},
    {{"P_CaptureB_01", XY(90, -38)}, 0}, {{"P_CaptureB_02", XY(90, -38)}, 0}, {{"P_CaptureB_03", XY(90, -38)}, 0},
    {{"P_CaptureX_01", XY(90, 38)}, 0}, {{"P_CaptureX_02", XY(90, 38)}, 0}, {{"P_CaptureX_03", XY(90, 38)}, 0},
    {{"P_CaptureY_01", XY(-129, 0)}, 0}, {{"P_CaptureY_02", XY(-129, 0)}, 0}, {{"P_CaptureY_03", XY(-129, 0)}, 0},
    {{"P_CaptureA_08", XY(90, 6)}, 0},   // another flash of A's: not moved
    {{"N_LoopA_03", XY(100, 0)}, 0},
    {{"P_CaptureX_00", {90, 0, 0, 0, 0, 0, 1, 1}}, 0}, {{"P_CaptureY_00", {-90, 0, 0, 0, 0, 0, 1, 1}}, 0},
    {{"W_BaseX_00", {-50, 0, 0, 0, 0, 0, 1, 1}, 1, 0}, 0}, {{"W_BaseY_00", {50, 0, 0, 0, 0, 0, -1, 1}, 1, 0}, 0},
    {{"T_GuideX_00", {32, 0, 0, 0, 0, 0, 1, 1}, 1, 1}, 'G'}, {{"T_GuideY_00", {-34, 0, 0, 0, 0, 0, 1, 1}, 2, 2}, 'G'},
    {{"T_GuideX_TW", {32, 0, 0, 0, 0, 0, 1.15f, 1.15f}, 1, 1}, 'G'}, {{"T_GuideY_TW", {-34, 0, 0, 0, 0, 0, 1.15f, 1.15f}, 2, 2}, 'G'},
    {{"P_BaseA_00", {0, 0, 0, 0, 0, 0, 1, 1}}, 'P'}, {{"P_BaseA_01", {0, 0, 0, 0, 0, 0, 1, 1}}, 'P'},
    {{"P_BaseB_00", {0, 0, 0, 0, 0, 90, 1, 1}}, 'P'},
    {{"P_BaseX_00", {0, 0, 0, 0, 0, 180, -1, 1}}, 'P'}, {{"P_BaseY_00", {0, 0, 0, 0, 0, 180, 1, 1}}, 'P'},
};
#define NPANES ((int)(sizeof PANES / sizeof *PANES))

typedef struct { Block *layout, *root, *p[MAX_PANES]; int n; } Tree;

// skip: the name of a pane the layout lacks (NULL: none). The first pane is a group the next three letter boxes sit in.
// layout and root: the layout object and its root pane of a tree the game made again with new children (NULL: new ones);
// the old children keep their bytes, as freed memory does until something else takes it
static Tree make_tree_in(Block *layout, Block *root, const char *name, const char *skip) {
    Tree t = {0};
    t.layout = layout ? layout : calloc(1, sizeof *t.layout);
    if (root) {
        t.root = root;
        set64(root->b, 0x20, addr(root->b) + 0x20), set64(root->b, 0x28, addr(root->b) + 0x20);
    } else {
        t.root = pane(NULL, &(Spec){"RootPane", XY(0, 0)}, 0, 0);
    }
    Block *group = NULL;
    for (int i = 0; i < NPANES; i++) {
        if (skip && !strcmp(PANES[i].s.name, skip)) continue;
        Block *p = pane(i >= 1 && i <= 3 ? group : t.root, &PANES[i].s, PANES[i].kind, 0x1000 + 0x10 * (uint64_t)i);
        if (!i) group = p;
        t.p[t.n++] = p;
    }
    set64(t.layout->b, 0x18, addr(t.root->b));
    if (!layout) set64(t.layout->b, 0x30, addr(strdup(name)));
    return t;
}
static Tree make_tree(const char *name, const char *skip) { return make_tree_in(NULL, NULL, name, skip); }
static int idx(const Tree *t, const char *name) {
    for (int i = 0; i < t->n; i++)
        if (!strcmp((const char *)t->p[i]->b + 0xb0, name)) return i;
    return -1;
}
static Block *by_name(const Tree *t, const char *name) { return t->p[idx(t, name)]; }
static void calc(const Tree *t) { prompts_diamond_fn_hit(CALCULATE, addr(t->layout->b)); }

// the tree as it is in memory now: every pane's bytes, its box's first characters, its material's texture
typedef struct { uint8_t b[MAX_PANES][BLOCK]; uint16_t text[MAX_PANES][3]; uint64_t tex[MAX_PANES]; } Image;
static void image(const Tree *t, Image *im) {
    memset(im, 0, sizeof *im);
    for (int i = 0; i < t->n; i++) {
        memcpy(im->b[i], t->p[i]->b, BLOCK);
        if (PANES[i].kind == 'L' || PANES[i].kind == 'G') memcpy(im->text[i], (void *)(uintptr_t)get64(t->p[i]->b, 0xd8), 6);
        if (PANES[i].kind == 'P') im->tex[i] = get64((void *)(uintptr_t)get64(t->p[i]->b, 0xd8), 0x58);
    }
}
static int same_image(const Tree *t, const Image *want) {
    Image now;
    image(t, &now);
    return !memcmp(&now, want, sizeof now);
}
static void clean_dirty(const Tree *t) {   // what the game does with the flag, so a second write shows up
    for (int i = 0; i < t->n; i++) t->p[i]->b[0x58] &= (uint8_t)~0x10;
}
// the game's own values in all n panes: every byte but the dirty flags (the game's to clear), the texts and the textures
static int same_game_values(const Image *now, const Image *want, int n) {
    for (int p = 0; p < n; p++)
        for (int k = 0; k < BLOCK; k++)
            if (k != 0x58 && now->b[p][k] != want->b[p][k]) return 0;
    return !memcmp(now->text, want->text, sizeof now->text) && !memcmp(now->tex, want->tex, sizeof now->tex);
}

// A tree the game freed: its panes, text buffers and materials hold a sentinel, as the memory of other objects would
typedef struct { uint8_t *p; size_t n; } Region;
enum { MAX_DEAD = 3 * MAX_PANES + 1, SENTINEL = 0xA5 };
static int dead_fill(const Tree *t, Region *r) {
    int n = 0;
    r[n++] = (Region){t->root->b, BLOCK};
    for (int i = 0; i < t->n; i++) {
        uint8_t *extra = (uint8_t *)(uintptr_t)get64(t->p[i]->b, 0xd8);
        if (PANES[i].kind == 'L' || PANES[i].kind == 'G') r[n++] = (Region){extra, TEXT_BUF * 2};
        if (PANES[i].kind == 'P') r[n++] = (Region){extra, BLOCK};
        r[n++] = (Region){t->p[i]->b, BLOCK};
    }
    for (int i = 0; i < n; i++) memset(r[i].p, SENTINEL, r[i].n);
    return n;
}
static int dead_intact(const Region *r, int n) {
    for (int i = 0; i < n; i++)
        for (size_t k = 0; k < r[i].n; k++)
            if (r[i].p[k] != SENTINEL) return 0;
    return 1;
}

// The same memory kept as it is: nothing of it may change, whatever its panes' fields still say. A tree the game freed holds
// its bytes until another object takes the memory, so the checks that go by what a pane holds (its name, parent, text
// buffer, material) still pass for it.
typedef struct { Region r[MAX_DEAD]; uint8_t *copy[MAX_DEAD]; int n; } Frozen;
static void freeze_region(Frozen *f, uint8_t *p, size_t n) {
    f->r[f->n] = (Region){p, n};
    f->copy[f->n] = malloc(n);
    memcpy(f->copy[f->n], p, n);
    f->n++;
}
static void freeze_pane(Frozen *f, const Block *p, char kind) {
    uint8_t *extra = (uint8_t *)(uintptr_t)get64(p->b, 0xd8);
    if (kind == 'L' || kind == 'G') freeze_region(f, extra, TEXT_BUF * 2);
    if (kind == 'P') freeze_region(f, extra, BLOCK);
    freeze_region(f, (uint8_t *)p->b, BLOCK);
}
static Frozen freeze(const Tree *t, int with_root) {
    Frozen f = {0};
    if (with_root) freeze_region(&f, t->root->b, BLOCK);
    for (int i = 0; i < t->n; i++) freeze_pane(&f, t->p[i], PANES[i].kind);
    return f;
}
static int frozen_intact(const Frozen *f) {
    for (int i = 0; i < f->n; i++)
        if (memcmp(f->r[i].p, f->copy[i], f->r[i].n)) return 0;
    return 1;
}

static float tx(const Tree *t, const char *n, int k) { return getf(by_name(t, n)->b, 0x30 + 4 * k); }
static uint16_t letter(const Tree *t, const char *n) { return get16((void *)(uintptr_t)get64(by_name(t, n)->b, 0xd8), 0); }
static uint64_t texture(const Tree *t, const char *n) { return get64((void *)(uintptr_t)get64(by_name(t, n)->b, 0xd8), 0x58); }
#define XY_IS(t, n, ox, oy) (tx(t, n, 0) == (ox) && tx(t, n, 1) == (oy))
// bytes [from, from + n) of pane a now are those of pane b before (orig): the transform, origin and text position
static int takes(const Tree *t, const Image *o, const char *a, const char *b, size_t from, size_t n) {
    return !memcmp(by_name(t, a)->b + from, o->b[idx(t, b)] + from, n);
}

// the Xbox shape, every piece of it, from the game's own values (the transformation of bflyt_xbox_diamond)
static void expect_xbox_shape(const Tree *t, const Image *o, const char *what) {
    // the letters around the diamonds stand at their partner's place (A<->B, X<->Y)
    CHECK(XY_IS(t, "T_A_01", 2, -39) && XY_IS(t, "T_B_00", 39, 1) && XY_IS(t, "T_X_01", -38, 0) && XY_IS(t, "T_Y_00", 1, 39) &&
              XY_IS(t, "T_Y_02", 1, 39) && XY_IS(t, "T_X_03", -38, 0), "%s: letter places", what);
    // each button and its flashes take the partner's place
    CHECK(XY_IS(t, "N_BtnA_00", 0, -39) && XY_IS(t, "N_BtnA_01", 0, -39) && XY_IS(t, "N_CompanionBtnA_00", 0, -39), "%s: A's panes", what);
    CHECK(XY_IS(t, "N_BtnB_00", 39, 0) && XY_IS(t, "N_BtnX_00", -39, 0) && XY_IS(t, "N_BtnY_00", 0, 39), "%s: B, X and Y", what);
    CHECK(XY_IS(t, "P_CaptureA_02", 90, -38) && XY_IS(t, "P_CaptureB_03", 129, 6) && XY_IS(t, "P_CaptureX_01", -129, 0) &&
              XY_IS(t, "P_CaptureY_02", 90, 38), "%s: the flashes", what);
    CHECK(XY_IS(t, "P_CaptureA_08", 90, 6), "%s: another flash of A's stays", what);
    // A's hold flashes move as P_CaptureA_01 does to B's: (90 - 129, -38 - 6) more
    CHECK(XY_IS(t, "N_LoopA_03", 61, -44), "%s: A's hold flashes (%g %g)", what, tx(t, "N_LoopA_03", 0), tx(t, "N_LoopA_03", 1));
    // X and Y swap transform (32 bytes from +0x30), origin and, for the texts, the text position
    CHECK(takes(t, o, "P_CaptureX_00", "P_CaptureY_00", 0x30, 32) && takes(t, o, "P_CaptureY_00", "P_CaptureX_00", 0x30, 32) &&
              takes(t, o, "W_BaseX_00", "W_BaseY_00", 0x30, 32) && takes(t, o, "W_BaseY_00", "W_BaseX_00", 0x30, 32) &&
              takes(t, o, "T_GuideX_00", "T_GuideY_00", 0x30, 32) && takes(t, o, "T_GuideY_TW", "T_GuideX_TW", 0x30, 32),
          "%s: mirrored panes", what);
    CHECK(by_name(t, "W_BaseX_00")->b[0x5b] == 1 && by_name(t, "T_GuideX_00")->b[0x5b] == 2 && by_name(t, "T_GuideY_00")->b[0x5b] == 1 &&
              by_name(t, "T_GuideX_00")->b[0x116] == 2 && by_name(t, "T_GuideY_TW")->b[0x116] == 1 &&
              by_name(t, "T_GuideX_TW")->b[0x5b] == 2, "%s: origin and text position of the guides", what);
    // the lit bases: rotation and scale (+0x3c, 20 bytes) and texture of the partner's, translation kept
    CHECK(takes(t, o, "P_BaseA_00", "P_BaseB_00", 0x3c, 20) && takes(t, o, "P_BaseA_01", "P_BaseB_00", 0x3c, 20) &&
              takes(t, o, "P_BaseB_00", "P_BaseA_00", 0x3c, 20) && takes(t, o, "P_BaseX_00", "P_BaseY_00", 0x3c, 20) &&
              takes(t, o, "P_BaseY_00", "P_BaseX_00", 0x3c, 20) && takes(t, o, "P_BaseA_00", "P_BaseA_00", 0x30, 12),
          "%s: base rotation and scale", what);
    CHECK(texture(t, "P_BaseA_00") == o->tex[idx(t, "P_BaseB_00")] && texture(t, "P_BaseA_01") == o->tex[idx(t, "P_BaseB_00")] &&
              texture(t, "P_BaseB_00") == o->tex[idx(t, "P_BaseA_00")] && texture(t, "P_BaseX_00") == o->tex[idx(t, "P_BaseY_00")] &&
              texture(t, "P_BaseY_00") == o->tex[idx(t, "P_BaseX_00")], "%s: base textures", what);
}

static PromptsLiveFile file_with(int version) {
    static const uint16_t shapes[4] = {0x25CB, 0xD7, 0x25B3, 0x25A1}, ps_xbox[4] = {0xD7, 0x25CB, 0x25A1, 0x25B3},
                          pc[4] = {'E', 0x2191, 0x25AC, 'L'}, swapped[4] = {'B', 'A', 'Y', 'X'}, game[4] = {'A', 'B', 'X', 'Y'};
    const uint16_t *letters[PL_VARIANTS] = {game, swapped, game, shapes, ps_xbox, pc};
    PromptsLiveFile f = {.version = (uint32_t)version, .has_diamond = version >= 2};
    for (int v = 0; v < PL_VARIANTS; v++) {
        f.diamond[v].flags = v == 2 || v == 4 ? PL_DIAMOND_XBOX : 0;
        memcpy(f.diamond[v].letter, letters[v], 8);
    }
    return f;
}

int main(void) {
    Tree t = make_tree("DoCommand_00", NULL);
    Image orig, after;
    image(&t, &orig);

    // nothing happens before the diamond is started, with a version 1 file, or for another function
    prompts_diamond_want(2);
    calc(&t);
    CHECK(same_image(&t, &orig) && !g_fnprof, "a hook call before the start changes nothing");
    PromptsLiveFile v1 = file_with(1);
    prompts_diamond_start(&v1);
    prompts_diamond_want(2);
    calc(&t);
    CHECK(same_image(&t, &orig) && !g_fnprof, "a version 1 file leaves the diamond alone and the hook off");
    PromptsLiveFile v2 = file_with(2);
    prompts_diamond_start(&v2);
    CHECK(!g_fnprof, "the hook stays off after the start (%d): the game's own prompts need none", g_fnprof);
    prompts_diamond_want(-1);
    calc(&t);
    prompts_diamond_fn_hit(MOD_MAIN_BASE + 0x585bd0, addr(t.layout->b));
    CHECK(same_image(&t, &orig), "no variant yet, and another function: nothing");

    // variant 0, the game's own: not a byte touched, also at the first sight of the layout, and the hook stays off
    prompts_diamond_want(0);
    calc(&t);
    CHECK(same_image(&t, &orig) && !thaws && !g_fnprof, "variant 0 writes nothing and starts no hook (%d)", g_fnprof);

    // xbox (variant 1): the hook starts, the layout is first seen at its next calculation, the letters trade places
    prompts_diamond_want(1);
    CHECK(g_fnprof == FNPROF_DIAMOND, "the first variant but 0 starts the hook (%d)", g_fnprof);
    calc(&t);
    CHECK(letter(&t, "T_A_01") == 'B' && letter(&t, "T_B_00") == 'A' && letter(&t, "T_X_01") == 'Y' && letter(&t, "T_Y_00") == 'X' &&
              letter(&t, "T_B_03") == 'A' && letter(&t, "T_X_03") == 'Y' && letter(&t, "T_A_02") == 'B' && letter(&t, "T_Y_02") == 'X',
          "xbox: letters %c %c %c %c", letter(&t, "T_A_01"), letter(&t, "T_B_00"), letter(&t, "T_X_01"), letter(&t, "T_Y_00"));
    CHECK(get16(by_name(&t, "T_A_01")->b, 0x112) == 1 && (get16(by_name(&t, "T_A_01")->b, 0x114) & 4) &&
              !(by_name(&t, "T_A_01")->b[0x5c] & 0x10), "a changed box says so");
    CHECK(letter(&t, "T_Name_00") == 'G', "text that only looks like a letter pane is not a letter");
    CHECK(XY_IS(&t, "N_BtnA_00", 39, 0) && XY_IS(&t, "T_B_00", 2, -39) && XY_IS(&t, "P_CaptureA_01", 129, 6), "xbox: Switch shape");

    // nothing is written twice: a second call finds the diamond as wanted
    clean_dirty(&t);
    image(&t, &after);
    int before = thaws;
    calc(&t), calc(&t);
    CHECK(same_image(&t, &after) && thaws == before, "a second calculation writes nothing");

    // the game's own values come back with variant 0, byte for byte (the dirty flags are the game's to clear)
    prompts_diamond_want(0);
    calc(&t);
    CHECK(g_fnprof == FNPROF_DIAMOND, "the hook stays on after a variant but 0 (%d)", g_fnprof);
    {
        Image now;
        image(&t, &now);
        for (int i = 0; i < t.n; i++)
            for (int k = 0; k < BLOCK; k++)
                if (k != 0x58 && now.b[i][k] != orig.b[i][k]) {
                    CHECK(0, "variant 0: pane %s byte %#x differs", PANES[i].s.name, k);
                    break;
                }
        CHECK(!memcmp(now.text, orig.text, sizeof now.text) && !memcmp(now.tex, orig.tex, sizeof now.tex), "variant 0: text and textures");
    }

    // xbox-label (variant 2): the letters stay, the diamond takes the Xbox shape
    prompts_diamond_want(2);
    calc(&t);
    CHECK(letter(&t, "T_A_01") == 'A' && letter(&t, "T_X_03") == 'X', "xbox-label: letters stay");
    expect_xbox_shape(&t, &orig, "xbox-label");
    CHECK((by_name(&t, "N_BtnA_00")->b[0x58] & 0x10) && !(by_name(&t, "P_CaptureA_08")->b[0x58] & 0x10),
          "moved panes are flagged for the game, the others not");
    clean_dirty(&t);
    image(&t, &after);
    before = thaws;
    calc(&t);
    CHECK(same_image(&t, &after) && thaws == before, "xbox-label: a second calculation writes nothing");

    // playstation-xbox (4) from xbox-label: the letters change, the shape is already there
    prompts_diamond_want(4);
    calc(&t);
    CHECK(letter(&t, "T_A_01") == 0xD7 && letter(&t, "T_B_00") == 0x25CB && letter(&t, "T_X_01") == 0x25A1 && letter(&t, "T_Y_00") == 0x25B3,
          "playstation-xbox: the shapes %#x", letter(&t, "T_A_01"));
    expect_xbox_shape(&t, &orig, "playstation-xbox");

    // playstation (3): back to the Switch shape, with the shapes as letters
    prompts_diamond_want(3);
    calc(&t);
    CHECK(letter(&t, "T_B_00") == 0xD7 && letter(&t, "T_A_01") == 0x25CB && letter(&t, "T_X_01") == 0x25B3 && letter(&t, "T_Y_00") == 0x25A1,
          "playstation: the shapes as letters");
    CHECK(XY_IS(&t, "N_BtnA_00", 39, 0) && XY_IS(&t, "T_A_01", 39, 1) && XY_IS(&t, "N_LoopA_03", 100, 0) &&
              takes(&t, &orig, "W_BaseX_00", "W_BaseX_00", 0x30, 32) && texture(&t, "P_BaseA_00") == orig.tex[idx(&t, "P_BaseA_00")],
          "playstation: the Switch shape is back");

    // pc (5): E, an arrow, a bar and L, in the Switch's shape
    prompts_diamond_want(5);
    calc(&t);
    CHECK(letter(&t, "T_A_01") == 'E' && letter(&t, "T_B_00") == 0x2191 && letter(&t, "T_X_01") == 0x25AC && letter(&t, "T_Y_00") == 'L' &&
              XY_IS(&t, "N_BtnB_00", 0, -39), "pc: letters and the Switch shape");
    prompts_diamond_want(0);
    calc(&t);
    {
        Image now;
        image(&t, &now);
        CHECK(!memcmp(now.text, orig.text, sizeof now.text) && !memcmp(now.tex, orig.tex, sizeof now.tex) &&
                  XY_IS(&t, "N_BtnA_00", 39, 0) && letter(&t, "T_A_01") == 'A', "variant 0 again: the game's own");
    }

    // a layout that is not DoCommand_00 is not touched
    Tree other = make_tree("Other_00", NULL);
    Image other_orig;
    image(&other, &other_orig);
    prompts_diamond_want(2);
    calc(&other), calc(&other);
    CHECK(same_image(&other, &other_orig), "another layout is left alone");

    // a layout without a pane of the diamond: what it has is applied, nothing else breaks
    Tree thin = make_tree("DoCommand_00", "N_BtnB_00");
    calc(&thin);
    CHECK(XY_IS(&thin, "N_BtnA_00", 39, 0) && XY_IS(&thin, "N_BtnX_00", -39, 0) && XY_IS(&thin, "T_A_01", 2, -39),
          "without N_BtnB_00: A stays, the rest takes the shape");

    // a layout made again at the same address: its panes are the new ones, taken from their own values. The old tree is
    // freed by the game, and its memory (the panes, the text buffers, the materials) is other objects' now: not a byte of
    // it may change, before or after the new tree is taken. The old tree keeps its bytes (a name, parent, text buffer and
    // material that every check of the pane's own fields passes), so a write to it shows. prompts_diamond.c checks the
    // live tree first, not the panes
    calc(&t);   // t shows variant 2
    Tree again = make_tree("DoCommand_00", NULL);
    Image again_orig;
    image(&again, &again_orig);
    Tree same_place = again;
    same_place.layout = t.layout;                          // the old layout object, now holding the new tree
    Frozen freed = freeze(&t, 1);
    set64(t.layout->b, 0x18, addr(again.root->b));
    calc(&same_place);
    CHECK(XY_IS(&same_place, "N_BtnA_00", 0, -39) && letter(&same_place, "T_A_01") == 'A' &&
              XY_IS(&same_place, "T_A_01", 2, -39), "a layout made again is taken as new");
    CHECK(frozen_intact(&freed), "a layout made again (root changed): the old tree's memory is not written");
    prompts_diamond_want(4);
    calc(&same_place);
    CHECK(letter(&same_place, "T_A_01") == 0xD7, "the new tree shows the variant");
    prompts_diamond_want(0);
    calc(&same_place);
    {
        Image now;
        image(&same_place, &now);
        CHECK(same_game_values(&now, &again_orig, same_place.n) && letter(&same_place, "T_A_01") == 'A',
              "the new tree gets the game's own values back");
    }
    CHECK(frozen_intact(&freed), "a layout made again (root changed): the old tree's memory is still not written");

    // the same with the old memory wiped, as freed memory that was reused holds other bytes: nothing of it is written or
    // trusted (a name that does not match, a parent that does not either)
    {
        Tree wiped = make_tree("DoCommand_00", NULL);
        prompts_diamond_want(2);
        calc(&wiped);
        Region dead[MAX_DEAD];
        int ndead = dead_fill(&wiped, dead);
        Tree fresh = make_tree_in(wiped.layout, wiped.root, "DoCommand_00", NULL);   // same layout and root, new children
        Image fresh_orig;
        image(&fresh, &fresh_orig);
        calc(&fresh);
        CHECK(dead_intact(dead + 1, ndead - 1), "new children, the old ones wiped: the old memory is not written");   // dead[0]: the live root
        expect_xbox_shape(&fresh, &fresh_orig, "new children, the old ones wiped");
        prompts_diamond_want(0);
        calc(&fresh);
    }

    // the layout object and its root stay, the children are made again (a screen's parts rebuilt in place): the old
    // children are freed and their bytes intact, so every field of theirs the panes' own checks read still passes. The
    // new children show the variant, take their own values back with variant 0, and not a byte of the old ones changes
    {
        Tree u = make_tree("DoCommand_00", NULL);
        prompts_diamond_want(2);
        calc(&u);
        Frozen old = freeze(&u, 0);   // the root is the live tree's, and its list of children is rewritten
        Tree u2 = make_tree_in(u.layout, u.root, "DoCommand_00", NULL);
        Image u2_orig;
        image(&u2, &u2_orig);
        calc(&u2);
        CHECK(frozen_intact(&old), "same layout and root, new children: the freed children's memory is not written");
        expect_xbox_shape(&u2, &u2_orig, "new children under the same root");
        prompts_diamond_want(4);
        calc(&u2);
        CHECK(letter(&u2, "T_A_01") == 0xD7 && frozen_intact(&old), "new children: the variant is shown, the old ones untouched");
        prompts_diamond_want(0);
        calc(&u2);
        calc(&u2);
        Image now;
        image(&u2, &now);
        CHECK(same_game_values(&now, &u2_orig, u2.n) && frozen_intact(&old),
              "new children: the game's own values come back, the old ones untouched");
    }

    // one child made again, the rest of the tree is the old one: it is not in the live tree any more, so it is not written;
    // the new child shows the variant and takes its own value back, the others go on as before
    {
        Tree w = make_tree("DoCommand_00", NULL);
        Image w_orig;
        image(&w, &w_orig);
        prompts_diamond_want(4);
        calc(&w);
        expect_xbox_shape(&w, &w_orig, "before a child is made again");
        int k = idx(&w, "T_A_01");
        Block *gone = w.p[k], *parent = (Block *)(uintptr_t)get64(gone->b, 0x18);
        Frozen old = {0};
        freeze_pane(&old, gone, 'L');
        uint64_t prev = get64(gone->b, 0x10), next = get64(gone->b, 0x8);   // the child leaves its parent's list
        memcpy((void *)(uintptr_t)prev, &next, 8), memcpy((uint8_t *)(uintptr_t)next + 8, &prev, 8);
        w.p[k] = pane(parent, &PANES[k].s, PANES[k].kind, 0);   // the new child, at the end of the list
        calc(&w);
        CHECK(frozen_intact(&old), "one child made again: the freed child's memory is not written");
        CHECK(letter(&w, "T_A_01") == 0xD7 && letter(&w, "T_B_00") == 0x25CB, "one child made again: the new child shows the variant (%#x)",
              letter(&w, "T_A_01"));
        prompts_diamond_want(0);
        calc(&w);
        CHECK(letter(&w, "T_A_01") == 'A' && XY_IS(&w, "T_A_01", 39, 1) && XY_IS(&w, "N_BtnA_00", 39, 0) && letter(&w, "T_B_00") == 'B' &&
                  frozen_intact(&old),
              "one child made again: the game's own values come back, the freed child untouched");
    }

    // a pane named like one of the diamond's that is another class (its vtable is not its prefix's) is left alone, as a
    // pane the layout lacks is
    {
        Tree odd = make_tree("DoCommand_00", NULL);
        set64(by_name(&odd, "N_BtnB_00")->b, 0, MOD_MAIN_BASE + VT_TEXTBOX);
        Image odd_orig;
        image(&odd, &odd_orig);
        prompts_diamond_want(2);
        calc(&odd);
        CHECK(XY_IS(&odd, "N_BtnB_00", 0, -39) && XY_IS(&odd, "N_BtnA_00", 39, 0) && XY_IS(&odd, "N_BtnX_00", -39, 0) &&
                  XY_IS(&odd, "T_A_01", 2, -39),
              "a pane of another class is left alone, the rest takes the shape");
        CHECK(!memcmp(by_name(&odd, "N_BtnB_00")->b, odd_orig.b[idx(&odd, "N_BtnB_00")], BLOCK), "the pane of another class is not written");
        prompts_diamond_want(0);
        calc(&odd);
    }

    // a letter box that holds no character yet (the game sets it later) is not written: it could not be given back
    {
        Tree empty = make_tree("DoCommand_00", NULL);
        uint16_t *buf = (uint16_t *)(uintptr_t)get64(by_name(&empty, "T_A_01")->b, 0xd8);
        memset(buf, 0, TEXT_BUF * 2);
        Frozen box = {0};
        freeze_region(&box, (uint8_t *)buf, TEXT_BUF * 2);
        freeze_region(&box, by_name(&empty, "T_A_01")->b + 0x110, 8);
        prompts_diamond_want(1);
        calc(&empty);
        CHECK(frozen_intact(&box), "an empty letter box is not written");
        CHECK(letter(&empty, "T_B_00") == 'A' && letter(&empty, "T_X_01") == 'Y', "the other letters take the variant");
        prompts_diamond_want(0);
        calc(&empty);
        CHECK(frozen_intact(&box) && letter(&empty, "T_B_00") == 'B', "variant 0: the empty box is as it was, the others back");
    }

    // more layouts than slots (4): a slot that holds panes we changed is never given up (writing to its panes would race
    // the thread that calculates it) and the layout that finds none is left alone, looked at again after the retry
    // time; a slot that holds nothing of ours goes silently, and the layout that takes it is snapshotted from the game's
    // values, never the Xbox shape's
    {
        enum { N = 6 };
        Tree n[N];
        static Image o[N];
        prompts_diamond_want(0);   // what the layouts above hold: nothing of ours
        calc(&same_place), calc(&thin);
        for (int i = 0; i < N; i++) n[i] = make_tree("DoCommand_00", NULL), image(&n[i], &o[i]);
        now_ns = 0;
        prompts_diamond_want(2);
        for (int round = 0; round < 3; round++) {
            for (int i = 0; i < 4; i++) {
                calc(&n[i]);
                expect_xbox_shape(&n[i], &o[i], "layouts that fit the slots");
            }
            int r = reads;
            for (int i = 4; i < N; i++) {
                calc(&n[i]);
                CHECK(same_image(&n[i], &o[i]), "layout %d finds every slot changed: left alone (round %d)", i, round);
            }
            if (round) CHECK(reads == r, "a layout without a slot is not walked again at once (%d checks)", reads - r);
        }
        prompts_diamond_want(0);
        for (int round = 0; round < 2; round++)
            for (int i = 0; i < N; i++) calc(&n[i]);
        for (int i = 0; i < N; i++) {
            Image now;
            image(&n[i], &now);
            CHECK(same_game_values(&now, &o[i], n[i].n), "layout %d after variant 0: the game's own values", i);
        }
        // every slot is free to be given up now: the layouts that had none take one after the retry time
        now_ns = 3000000000ull;
        prompts_diamond_want(2);
        for (int i = 4; i < N; i++) calc(&n[i]), expect_xbox_shape(&n[i], &o[i], "layout with a slot given up");
        calc(&n[0]);   // its slot may be gone: a snapshot of a layout holding the game's values
        expect_xbox_shape(&n[0], &o[0], "layout snapshotted again");
        prompts_diamond_want(0);
        for (int round = 0; round < 2; round++)
            for (int i = 0; i < N; i++) calc(&n[i]);
        for (int i = 0; i < N; i++) {
            Image now;
            image(&n[i], &now);
            CHECK(same_game_values(&now, &o[i], n[i].n), "layout %d after the slots were given up: the game's own values", i);
        }

        // a layout whose snapshot fails takes no slot and is not looked at again for a while
        Tree good = make_tree("DoCommand_00", NULL), bad = make_tree("DoCommand_00", NULL);
        Image good_orig, bad_orig, good_now;
        image(&good, &good_orig), image(&bad, &bad_orig);
        now_ns = 1000000000ull;
        prompts_diamond_want(2);
        calc(&good);
        expect_xbox_shape(&good, &good_orig, "good layout");
        image(&good, &good_now);
        uint64_t parent = get64(bad.p[5]->b, 0x18);
        set64(bad.p[5]->b, 0x18, 0x1234);   // a child whose parent is not the pane that lists it
        for (int i = 0; i < 8; i++) calc(&bad);
        int r = reads;
        for (int i = 0; i < 100; i++) calc(&bad);
        CHECK(reads == r, "a failed layout is not walked again at once (%d memory checks)", reads - r);
        before = thaws;
        calc(&good);
        CHECK(same_image(&good, &good_now) && thaws == before, "failed snapshots did not cost the good layout its slot");
        set64(bad.p[5]->b, 0x18, parent);
        now_ns = 4000000000ull;   // past the retry time
        calc(&bad);
        expect_xbox_shape(&bad, &bad_orig, "the layout made whole, after the retry time");

        // a pane whose text buffer or material is another one: the layout is snapshotted again, taking the game's values
        // of the panes still ours from the old snapshot, and the buffer and material the game replaced are not written
        Tree s = make_tree("DoCommand_00", NULL);
        Image s_orig;
        image(&s, &s_orig);
        prompts_diamond_want(4);
        calc(&s);
        expect_xbox_shape(&s, &s_orig, "before the buffer changes");
        uint16_t *old_buf = (uint16_t *)(uintptr_t)get64(by_name(&s, "T_A_01")->b, 0xd8);
        uint8_t *old_material = (uint8_t *)(uintptr_t)get64(by_name(&s, "P_BaseA_00")->b, 0xd8);
        old_buf[0] = 0xBEEF, set64(old_material, 0x58, 0xDEAD);   // now other objects' memory
        uint16_t *fresh = calloc(TEXT_BUF, 2);
        fresh[0] = 'A';   // what SetString of the game makes
        set64(by_name(&s, "T_A_01")->b, 0xd8, addr(fresh));
        Block *material = calloc(1, sizeof *material);
        set64(material->b, 0x58, s_orig.tex[idx(&s, "P_BaseA_00")]);
        set64(by_name(&s, "P_BaseA_00")->b, 0xd8, addr(material->b));
        calc(&s);
        CHECK(fresh[0] == 0xD7 && get16(by_name(&s, "T_A_01")->b, 0x112) == 1, "a new text buffer takes the variant's letter (%#x)", fresh[0]);
        CHECK(get64(material->b, 0x58) == s_orig.tex[idx(&s, "P_BaseB_00")], "a new material takes the shape's texture");
        expect_xbox_shape(&s, &s_orig, "after the buffer and material changed");
        CHECK(old_buf[0] == 0xBEEF && get64(old_material, 0x58) == 0xDEAD, "the buffer and material the game replaced are not written");

        // the same with only the text buffer replaced, then only the material: each check of pane_ok on its own keeps
        // the freed memory unwritten
        {
            Tree t = make_tree("DoCommand_00", NULL);
            Image t_orig;
            image(&t, &t_orig);
            prompts_diamond_want(2);
            calc(&t);
            prompts_diamond_want(4);
            calc(&t);
            uint16_t *gone = (uint16_t *)(uintptr_t)get64(by_name(&t, "T_A_01")->b, 0xd8);
            gone[0] = 0xBEEF;
            uint16_t *buf2 = calloc(TEXT_BUF, 2);
            buf2[0] = 'A';
            set64(by_name(&t, "T_A_01")->b, 0xd8, addr(buf2));
            prompts_diamond_want(2);
            calc(&t);
            CHECK(gone[0] == 0xBEEF, "only the text buffer replaced: the old buffer is not written");
            CHECK(buf2[0] == 'A', "only the text buffer replaced: the new buffer takes the variant's letter");
            prompts_diamond_want(0);
            calc(&t);   // back to the game's values, so the slot is free again for the cases below
        }
        {
            Tree t = make_tree("DoCommand_00", NULL);
            Image t_orig;
            image(&t, &t_orig);
            prompts_diamond_want(4);
            calc(&t);
            uint8_t *gone = (uint8_t *)(uintptr_t)get64(by_name(&t, "P_BaseA_00")->b, 0xd8);
            set64(gone, 0x58, 0xDEAD);
            Block *m2 = calloc(1, sizeof *m2);
            set64(m2->b, 0x58, t_orig.tex[idx(&t, "P_BaseA_00")]);
            set64(by_name(&t, "P_BaseA_00")->b, 0xd8, addr(m2->b));
            prompts_diamond_want(0);
            calc(&t);
            CHECK(get64(gone, 0x58) == 0xDEAD, "only the material replaced: the old material is not written");
            CHECK(get64(m2->b, 0x58) == t_orig.tex[idx(&t, "P_BaseA_00")], "only the material replaced: the new one holds the game's texture");
        }
        prompts_diamond_want(4);

        // geometry: a variant of the Switch shape leaves the panes to the game once they are back; the Xbox shape holds
        // them at its values
        prompts_diamond_want(3);
        calc(&s);
        CHECK(XY_IS(&s, "N_BtnA_00", 39, 0), "playstation: the Switch shape is back");
        float game_moved[2] = {10, 12};
        memcpy(by_name(&s, "N_BtnA_00")->b + 0x30, game_moved, sizeof game_moved);   // an animation of the game's
        calc(&s);
        CHECK(XY_IS(&s, "N_BtnA_00", 10, 12), "the Switch shape's variant does not rewrite a pane the game moves");
        prompts_diamond_want(4);
        calc(&s);
        CHECK(XY_IS(&s, "N_BtnA_00", 0, -39), "the Xbox shape holds the pane at its place");
        memcpy(by_name(&s, "N_BtnA_00")->b + 0x30, game_moved, sizeof game_moved);
        calc(&s);
        CHECK(XY_IS(&s, "N_BtnA_00", 0, -39), "the Xbox shape holds it again after the game moved it");

        // after a new snapshot of a layout showing the Xbox shape, the Switch shape and then variant 0 bring back the
        // game's values (the snapshot kept the shape and letter marks of the old one)
        prompts_diamond_want(0);
        calc(&good), calc(&bad), calc(&s);   // a slot of every layout is free to be given up again
        Tree tr = make_tree("DoCommand_00", NULL);
        Image tr_orig;
        image(&tr, &tr_orig);
        prompts_diamond_want(4);
        calc(&tr);
        uint16_t *tr_fresh = calloc(TEXT_BUF, 2);
        tr_fresh[0] = 'A';
        set64(by_name(&tr, "T_A_01")->b, 0xd8, addr(tr_fresh));
        Block *tr_material = calloc(1, sizeof *tr_material);
        set64(tr_material->b, 0x58, tr_orig.tex[idx(&tr, "P_BaseA_00")]);
        set64(by_name(&tr, "P_BaseA_00")->b, 0xd8, addr(tr_material->b));
        prompts_diamond_want(3);
        calc(&tr);   // the pane check fails: new snapshot, then the Switch shape with the shapes as letters
        CHECK(XY_IS(&tr, "N_BtnA_00", 39, 0) && XY_IS(&tr, "T_A_01", 39, 1) && texture(&tr, "P_BaseA_00") == tr_orig.tex[idx(&tr, "P_BaseA_00")] &&
                  takes(&tr, &tr_orig, "W_BaseX_00", "W_BaseX_00", 0x30, 32) && tr_fresh[0] == 0x25CB,
              "playstation after a new snapshot: the game's shape (letter %#x)", tr_fresh[0]);
        prompts_diamond_want(0);
        calc(&tr);
        {
            Image now;
            image(&tr, &now);
            Image want = tr_orig;   // but for the two pointers the game replaced
            const char *replaced[2] = {"T_A_01", "P_BaseA_00"};
            for (int i = 0; i < 2; i++) memset(now.b[idx(&tr, replaced[i])] + 0xd8, 0, 8), memset(want.b[idx(&tr, replaced[i])] + 0xd8, 0, 8);
            CHECK(same_game_values(&now, &want, tr.n) && tr_fresh[0] == 'A', "variant 0 after a new snapshot: the game's own values");
        }
    }

    // A layout the game frees while it shows a variant (a reload builds its screens again) is not calculated again, so it
    // would hold its slot for good. The screen manager's list says it is gone: the slot is given up, without a write, when
    // the layout is in no screen in two checks FAIL_RETRY_MS (2 s) apart and was not calculated between them; a list that
    // cannot be read gives up nothing
    {
        enum { H = 4 };
        Tree held[H], late = make_tree("DoCommand_00", NULL);
        static Image held_orig[H];
        Image late_orig;
        image(&late, &late_orig);
        prompts_diamond_want(2);
        now_ns = 100000000000ull;
        list_mode = 0, nalive = 0;
        for (int i = 0; i < H; i++) {
            held[i] = make_tree("DoCommand_00", NULL);
            image(&held[i], &held_orig[i]);
            alive[nalive++] = addr(held[i].layout->b);
            calc(&held[i]);
            expect_xbox_shape(&held[i], &held_orig[i], "a layout holding a slot");
        }
        alive[nalive++] = addr(late.layout->b);
        calc(&late);
        CHECK(same_image(&late, &late_orig), "every slot holds a layout the list has: the new layout is not followed");
        list_mode = -1;
        for (int i = 0; i < 3; i++) now_ns += 2100000000ull, calc(&late);
        CHECK(same_image(&late, &late_orig), "the list cannot be read: no slot is given up");
        // layouts 0 and 1 are in no screen now; 0 goes on being calculated, 1 never is again (the game freed it)
        list_mode = 0, alive[0] = alive[1] = 0;
        Frozen freed1 = freeze(&held[1], 1);
        now_ns += 2100000000ull;
        calc(&late);   // the first check of layouts 0 and 1
        CHECK(same_image(&late, &late_orig), "a layout in no screen once: its slot is not given up yet");
        Tree quick = make_tree("DoCommand_00", NULL);   // another layout's second check, too soon after the first
        Image quick_orig;
        image(&quick, &quick_orig);
        now_ns += 500000000ull;
        calc(&quick);
        CHECK(same_image(&quick, &quick_orig), "a second check less than 2 s after the first gives up no slot");
        now_ns += 500000000ull;
        calc(&held[0]);
        now_ns += 1200000000ull;   // 2.2 s after the first check
        calc(&late);
        expect_xbox_shape(&late, &late_orig, "the freed layout's slot is given up");
        CHECK(frozen_intact(&freed1), "the freed layout's panes are not written when its slot is given up");
        prompts_diamond_want(0);
        for (int i = 0; i < H; i++)
            if (i != 1) calc(&held[i]);
        calc(&late);
        for (int i = 0; i < H; i++) {
            Image now;
            image(&held[i], &now);
            if (i != 1) CHECK(same_game_values(&now, &held_orig[i], held[i].n), "layout %d, calculated through it all, gets the game's own values back", i);
        }
        Image now;
        image(&late, &now);
        CHECK(same_game_values(&now, &late_orig, late.n), "the layout that took the freed slot gets the game's own values back");
        CHECK(frozen_intact(&freed1), "the freed layout's panes are still not written");
        list_mode = 1;
    }

    printf("prompts_diamond: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
