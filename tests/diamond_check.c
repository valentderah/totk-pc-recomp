// runtime/ov_diamond.c's layout of the live prompts' action diamond (ov_diamond_poll), on a DoCommand_00 pane tree
// built here: no game files. The panes are plain memory laid out as nn::ui2d::Pane's floats, flags and origin; the
// expected arrangement of each slot pair (ov_font.c ov_diamond_swaps' bits, set here) is worked out from
// tools/make_romfs_patches.py's DIAMOND_* tables, not from the runtime's own.
#include "ov_diamond.c"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

// ---- the rest of the runtime
const int rt_game_version = 143;
static uint64_t now_ns = 1000000000ull;
static int swaps, live = 1, screen_open = 1, logs;
static char last_log[512];
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    logs++;
}
uint64_t plat_now_ns(void) { return now_ns; }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a, (void)n; return 1; }
int ov_diamond_swaps(void) { return swaps; }
int ov_prompts_live(void) { return live; }

// ---- the panes: two instances of the layout (a screen built again elsewhere)
enum { MAX_PANES = 128, F = 0x30, FLAGS = 0x58, BASE = 0x5b };
typedef struct { _Alignas(16) uint8_t b[0x100]; char name[29]; } Pane;
static Pane sets[2][MAX_PANES], pristine[MAX_PANES];
static int n_panes, inst;
uint64_t menu_ui_root(const char *layout) {
    return screen_open && !strcmp(layout, "DoCommand_00") ? (uint64_t)(uintptr_t)sets[inst][0].b : 0;
}
int menu_ui_panes(const char *layout, void (*fn)(void *, uint64_t, const char *), void *arg) {
    if (!menu_ui_root(layout)) return 0;
    for (int i = 0; i < n_panes; i++) fn(arg, (uint64_t)(uintptr_t)sets[inst][i].b, sets[inst][i].name);
    return n_panes;
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static float getf(const Pane *p, int k) { float v; memcpy(&v, p->b + F + 4 * k, 4); return v; }
static void setf(Pane *p, int k, float v) { memcpy(p->b + F + 4 * k, &v, 4); }
static Pane *in(Pane *set, const char *name) {
    for (int i = 0; i < n_panes; i++)
        if (!strcmp(set[i].name, name)) return &set[i];
    printf("no pane %s\n", name);
    exit(2);
}

// (pane, the pane whose translation it takes): make_romfs_patches.py DIAMOND_MOVES
static const char *moves[][2] = {
    {"N_BtnA_00", "N_BtnB_00"}, {"N_BtnA_01", "N_BtnB_00"}, {"N_CompanionBtnA_00", "N_BtnB_00"},
    {"N_BtnB_00", "N_BtnA_00"}, {"N_BtnX_00", "N_BtnY_00"}, {"N_BtnY_00", "N_BtnX_00"},
    {"P_CaptureA_01", "P_CaptureB_01"}, {"P_CaptureA_02", "P_CaptureB_02"}, {"P_CaptureA_03", "P_CaptureB_03"},
    {"P_CaptureB_01", "P_CaptureA_01"}, {"P_CaptureB_02", "P_CaptureA_02"}, {"P_CaptureB_03", "P_CaptureA_03"},
    {"P_CaptureX_01", "P_CaptureY_01"}, {"P_CaptureX_02", "P_CaptureY_02"}, {"P_CaptureX_03", "P_CaptureY_03"},
    {"P_CaptureY_01", "P_CaptureX_01"}, {"P_CaptureY_02", "P_CaptureX_02"}, {"P_CaptureY_03", "P_CaptureX_03"}};
// DIAMOND_MIRROR: the pairs that trade origin, translation, rotation and scale
static const char *mirrors[][2] = {
    {"P_CaptureX_00", "P_CaptureY_00"}, {"N_CaptureX_00", "N_CaptureY_00"}, {"P_CaptureKeyX_00", "P_CaptureKeyY_00"},
    {"W_BaseX_00", "W_BaseY_00"}, {"T_GuideX_00", "T_GuideY_00"}, {"T_GuideX_TW", "T_GuideY_TW"},
    {"T_CaptureGuideX_00", "T_CaptureGuideY_00"}, {"T_CaptureGuideX_TW", "T_CaptureGuideY_TW"}};
// panes that stay: the diamonds, the lit bases (left as they are at run time), others
static const char *still[] = {"N_A_00", "N_B_00", "N_X_00", "N_Y_00", "N_StopA_00", "P_BaseA_00", "P_BaseA_01",
                              "P_BaseB_00", "P_BaseX_00", "P_BaseY_00", "T_Title_00", "N_InOut_00"};
// The letters' places in the live folder (DIAMOND_SLOTS raised by LIVE_LETTER_RISE) and each diamond's letters
static const float slot[4][2] = {{39, 4}, {2, -36}, {1, 42}, {-38, 3}};   // A B X Y
static const char *letters[] = {"T_B_00", "T_X_00", "T_Y_00", "T_A_01", "T_X_01", "T_Y_01", "T_A_02", "T_B_02",
                                "T_Y_02", "T_A_03", "T_B_03", "T_X_03", "T_B_04", "T_X_04", "T_Y_04"};
static int letter_index(const char *name) { return (int)(strchr("ABXY", name[2]) - "ABXY"); }
// The slot pair a piece belongs to (1 A and B, 2 X and Y): its key letter, just before its name's last '_'
static int pair_of(const char *name) {
    const char *u = strrchr(name, '_');
    return u[-1] == 'A' || u[-1] == 'B' ? 1 : 2;
}

enum { PLAIN, NO_LOOP, TWICE, LETTERS_TURNED, NO_TW };   // NO_TW: a layout without the _TW guide texts
static int no_tw;
static int is_tw(const char *s) { size_t n = strlen(s); return n > 3 && !strcmp(s + n - 3, "_TW"); }
static Pane *add(Pane *set, const char *name) {
    Pane *p = &set[n_panes++];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    memcpy(p->b + 0xb0, name, strlen(name));
    int j = n_panes;
    for (int k = 0; k < 8; k++) setf(p, k, 100.0f + 20.0f * j + 1.25f * k);
    p->b[BASE] = (uint8_t)(j % 9 | (j % 3) << 4);
    p->b[FLAGS] = 1;
    return p;
}
static void build(Pane *set, int how) {
    n_panes = 0;
    add(set, "RootPane");
    for (size_t i = 0; i < sizeof moves / sizeof *moves; i++) add(set, moves[i][0]);
    add(set, how == NO_LOOP ? "N_LoopA_04" : "N_LoopA_03");
    for (size_t i = 0; i < sizeof mirrors / sizeof *mirrors; i++)
        if (!(how == NO_TW && is_tw(mirrors[i][0]))) add(set, mirrors[i][0]), add(set, mirrors[i][1]);
    for (size_t i = 0; i < sizeof still / sizeof *still; i++) add(set, still[i]);
    if (how == TWICE) add(set, "N_BtnB_00");
    for (size_t i = 0; i < sizeof letters / sizeof *letters; i++) {
        Pane *p = add(set, letters[i]);
        int l = letter_index(letters[i]), at = how == LETTERS_TURNED ? (l + 1) % 4 : l;
        setf(p, 0, slot[at][0]), setf(p, 1, slot[at][1]);
    }
}

// The pane's translation, rotation, scale and origin are those of want
static int same_look(const Pane *p, const Pane *want) {
    return !memcmp(p->b + F, want->b + F, 32) && p->b[BASE] == want->b[BASE];
}

// Instance s is laid out with the slot pairs of mask in each other's places (1 A and B, 2 X and Y), the others as
// built (worked out from pristine here)
static void expect(int s, int mask, const char *when) {
    Pane want[MAX_PANES];
    memcpy(want, pristine, sizeof want);
    for (size_t i = 0; i < sizeof moves / sizeof *moves; i++)
        if (mask & pair_of(moves[i][0])) memcpy(in(want, moves[i][0])->b + F, in(pristine, moves[i][1])->b + F, 8);
    for (size_t i = 0; i < sizeof mirrors / sizeof *mirrors; i++)
        for (int k = 0; k < 2 && (mask & 2) && !(no_tw && is_tw(mirrors[i][0])); k++) {
            Pane *w = in(want, mirrors[i][k]), *from = in(pristine, mirrors[i][1 - k]);
            memcpy(w->b + F, from->b + F, 32);
            w->b[BASE] = from->b[BASE];
        }
    Pane *loop = in(want, "N_LoopA_03");
    for (int k = 0; k < 2 && (mask & 1); k++)
        setf(loop, k, getf(in(pristine, "N_LoopA_03"), k) + getf(in(pristine, "P_CaptureB_01"), k) -
                      getf(in(pristine, "P_CaptureA_01"), k));
    static const char partner[] = "BAYX";
    for (size_t i = 0; i < sizeof letters / sizeof *letters; i++) {
        if (!(mask & (letter_index(letters[i]) < 2 ? 1 : 2))) continue;
        int to = letter_index((char[]){'T', '_', partner[letter_index(letters[i])], 0});
        setf(in(want, letters[i]), 0, slot[to][0]), setf(in(want, letters[i]), 1, slot[to][1]);
    }
    for (int i = 0; i < n_panes; i++) {
        CHECK(same_look(&sets[s][i], &want[i]), "%s: %s is not laid out for swaps %d (x %g y %g, want %g %g)", when,
              want[i].name, mask, getf(&sets[s][i], 0), getf(&sets[s][i], 1), getf(&want[i], 0), getf(&want[i], 1));
        if (!same_look(&pristine[i], &want[i]))
            CHECK(sets[s][i].b[FLAGS] & 0x10, "%s: %s moved without its matrix flag", when, want[i].name);
    }
}

static void untouched(int s, const char *when) {
    for (int i = 0; i < n_panes; i++)
        CHECK(!memcmp(sets[s][i].b, pristine[i].b, sizeof pristine[i].b), "%s: %s was written", when, pristine[i].name);
}

static void step(int ms) { now_ns += (uint64_t)ms * 1000000ull; ov_diamond_poll(); }

static void fresh(int how) {   // a new process's state: nothing read yet
    have_home = 0, told = 0, n_letters = 0, no_tw = how == NO_TW;
    build(pristine, how);
    build(sets[0], how), build(sets[1], how);
    inst = 0;
}

int main(void) {
    fresh(PLAIN);
    // no pair swapped (the Nintendo layout's bindings, the keyboard): nothing moves (the layout is read)
    swaps = 0, step(0);
    untouched(0, "swaps 0");
    CHECK(have_home, "the layout was not read");
    // the Xbox layout's defaults: both pairs on the open prompt
    swaps = 3, step(60);
    expect(0, 3, "swaps 3");
    CHECK(strstr(last_log, "A and B swapped, X and Y swapped"), "the change was not logged: %s", last_log);
    // a change within TICK_MS waits for the next tick
    swaps = 0, step(10);
    expect(0, 3, "swaps 0 before the tick");
    step(60);
    expect(0, 0, "swaps 0");
    // A and B alone (the Xbox layout with bind_x = pad:north, bind_y = pad:west), X and Y alone, and switches between
    // every two masks while the screen stays open
    const int order[] = {1, 3, 2, 0, 2, 1, 0, 3, 1, 2, 3, 0, 1};
    for (size_t i = 0; i < sizeof order / sizeof *order; i++) {
        swaps = order[i], step(60);
        char when[32];
        snprintf(when, sizeof when, "swaps %d (step %zu)", order[i], i);
        expect(0, order[i], when);
    }
    swaps = 1, step(60);
    CHECK(strstr(last_log, "A and B swapped, X and Y in the Switch's places"), "swaps 1 was not logged: %s", last_log);
    expect(0, 1, "the Deck's binds");
    // back to the Switch's: every value as built
    swaps = 0, step(60);
    for (int i = 0; i < n_panes; i++)
        CHECK(same_look(&sets[0][i], &pristine[i]), "back: %s keeps a value", pristine[i].name);
    // a screen built again elsewhere, opened while both pairs are swapped
    swaps = 3, step(60);
    inst = 1, step(60);
    expect(1, 3, "the screen built again");
    // built again at the same address: laid out again within RECHECK_MS
    build(sets[1], PLAIN);
    step(60);
    untouched(1, "the same address, before the recheck");
    step(RECHECK_MS);
    expect(1, 3, "the same address, after the recheck");
    // a pane an animation moved is left as it is, the others go back
    setf(in(sets[1], "N_BtnX_00"), 0, 999.0f);
    logs = 0;
    swaps = 0, step(60);
    CHECK(getf(in(sets[1], "N_BtnX_00"), 0) == 999.0f, "a pane holding other values was written");
    CHECK(same_look(in(sets[1], "N_BtnY_00"), in(pristine, "N_BtnY_00")), "N_BtnY_00 did not go back");
    CHECK(logs == 2 && strstr(last_log, "other values"), "the pane left alone was not logged: %s", last_log);
    memcpy(in(sets[1], "N_BtnX_00")->b + F, in(pristine, "N_BtnX_00")->b + F, 32);
    // a closed screen is not read; opened again, it is laid out at the next tick
    screen_open = 0, swaps = 1, step(60);
    expect(1, 0, "closed");
    screen_open = 1, step(60);
    expect(1, 1, "opened again");
    // no live prompts: nothing
    fresh(PLAIN);
    live = 0, swaps = 3, step(6000);
    untouched(0, "not live");
    CHECK(!have_home, "read without the live prompts");
    live = 1;
    // a layout without the _TW guide texts is read all the same, and the rest follows the swaps
    fresh(NO_TW);
    logs = 0;
    swaps = 3, step(60);
    CHECK(have_home, "a layout without the _TW texts was not read");
    expect(0, 3, "without the _TW texts");
    swaps = 2, step(60);
    expect(0, 2, "without the _TW texts, X and Y alone");
    swaps = 0, step(60);
    expect(0, 0, "without the _TW texts, back");
    CHECK(logs >= 2 && !strstr(last_log, "does not read"), "without the _TW texts: %d logs (%s)", logs, last_log);
    // a layout that differs: nothing written, logged once
    const int kinds[] = {NO_LOOP, TWICE, LETTERS_TURNED};
    for (int k = 0; k < 3; k++) {
        fresh(kinds[k]);
        logs = 0;
        swaps = 3, step(6000);
        untouched(0, "a layout that differs");
        step(6000);
        untouched(0, "a layout that differs, again");
        CHECK(logs == 1 && strstr(last_log, "does not read"), "layout %d: %d logs (%s)", kinds[k], logs, last_log);
    }
    if (failures) return 1;
    puts("diamond: each slot pair swapped alone and together, switches between them, rebuilt and reopened screens, "
         "panes moved by others, closed screens, no _TW texts and unknown layouts passed");
    return 0;
}
