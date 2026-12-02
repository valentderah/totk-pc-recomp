// runtime/ov_controls.c's move of an open Special Controls tip to another device's set (tip_move, ov_controls_poll),
// on tip animations built here: no game files. Each controller type's animation is a BFLAN pai1 section in the layout
// tools/action_guide.py writes, one copy per set (0 the game's own, then the devices', the last the keyboard's); the
// panes are plain memory laid out as nn::ui2d::Pane's floats and flags.
#include "ov_controls.c"

#include <stdarg.h>

// ---- the rest of the runtime
const int rt_game_version = 143;
InputMap input_map;
static uint64_t now_ns;
static int page_open = 1;
static char last_log[512];
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}
uint64_t plat_now_ns(void) { return now_ns; }
const char *cfg_get(const char *name) { (void)name; return NULL; }
const char *cfg_device_profile(void) { return "desktop"; }
unsigned cfg_version(void) { return 0; }
int input_kbm_last(void) { return 0; }
int input_pad_family(void) { return 0; }
int input_map_keys_of(const InputMap *m, int action, uint8_t *out, int max) { (void)m, (void)action, (void)out, (void)max; return 0; }
uint32_t mem_query(uint64_t a, RtMemoryInfo *out) { (void)a, (void)out; return 1; }
const char *romfs_prompts(void) { return NULL; }
const char *romfs_prompts_dir(void) { return NULL; }

// ---- the panes
enum { MAX_PANES = 96 };
typedef struct { _Alignas(16) uint8_t b[0x100]; char name[29]; } Pane;
static Pane panes[MAX_PANES];
static int n_panes;
int menu_ui_open(const char *layout) { return page_open && !strcmp(layout, "SystemActionGuide_00"); }
int menu_ui_panes(const char *layout, void (*fn)(void *, uint64_t, const char *), void *arg) {
    if (!menu_ui_open(layout)) return 0;
    for (int i = 0; i < n_panes; i++) fn(arg, (uint64_t)(uintptr_t)panes[i].b, panes[i].name);
    return 1;
}
static Pane *pane(const char *name) {
    for (int i = 0; i < n_panes; i++)
        if (!strcmp(panes[i].name, name)) return &panes[i];
    Pane *p = &panes[n_panes++];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    return p;
}
static float get_f(const char *name, int target) { float v; memcpy(&v, pane(name)->b + 0x30 + 4 * target, 4); return v; }
static void put_f(const char *name, int target, float v) { memcpy(pane(name)->b + 0x30 + 4 * target, &v, 4); }

// ---- the animations: per type, curves (pane, FLPA target or FLVI) with one key per frame
enum { SETS = 5, KEYBOARD = SETS - 1, TYPES = 3, FRAMES = 4, MOVING = 22 };
// type 0: 22 positions that move between the sets, a width (W_) whose pane's x follows half its change, a shown
//         flag, a turn the same in every set that tells frames 0 and 1 apart (their positions are the same in set 0)
// type 1: the same, but frames 2 and 3 are the same everywhere but in set 2, and no turn tells them apart
// type 2: 19 positions only, too few to know a tip by
typedef struct { char name[29]; int vis, target; } Def;
static Def defs[TYPES][40];
static int n_defs[TYPES];

static float value(int s, int g, int d, int f) {
    const Def *c = &defs[g][d];
    if (c->target == 5) return g == 0 ? 10.0f * (f == 1) : 0.0f;   // the turn: the same in every set
    if (g == 0 && f == 1 && s == 0) f = 0;                          // set 0: frames 0 and 1 the same
    if (g == 1 && f == 3 && s != 2) f = 2;                          // frames 2 and 3 the same but in set 2
    if (c->target == 8) return 40.0f + 13.0f * s + 3.0f * f;
    if (c->vis) return (float)((s + f + g) % 2);
    return 100.0f * (float)(g + 1) + 7.0f * (float)s + 31.0f * (float)f + 2.5f * (float)d;
}

static uint8_t blob[SETS][TYPES][16384];
static uint32_t blob_size[TYPES];
static uint8_t *guides;

static void w16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void w32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void wf(uint8_t *p, float v) { memcpy(p, &v, 4); }

// One type's animation of set s, laid out as read_curves reads it: a header whose u16 at +6 is its size, then pai1
// (+0xe the entries, +0x10 their table); an entry: the pane's name (28 bytes), its tag count at +28, the tags at +32;
// a tag: FLPA or FLVI, its curve count at +4, the curves at +8; a curve: target at +1, key type at +2, key count at
// +4, the keys at +12 (frame, value, slope: 12 bytes each).
static uint32_t build(int s, int g, uint8_t *out) {
    const uint32_t head = 0x14, pai = head;
    uint32_t n = (uint32_t)n_defs[g], at = pai + 0x14 + 4 * n;
    memcpy(out, "FLAN", 4), w16(out + 6, head);
    memcpy(out + pai, "pai1", 4), w16(out + pai + 0xe, (uint16_t)n), w32(out + pai + 0x10, 0x14);
    for (uint32_t d = 0; d < n; d++) {
        const Def *c = &defs[g][d];
        uint32_t eo = at;
        w32(out + pai + 0x14 + 4 * d, eo - pai);
        memcpy(out + eo, c->name, strlen(c->name));
        out[eo + 28] = 1;
        uint32_t to = eo + 36;
        w32(out + eo + 32, to - eo);
        memcpy(out + to, c->vis ? "FLVI" : "FLPA", 4);
        out[to + 4] = 1;
        uint32_t io = to + 12;
        w32(out + to + 8, io - to);
        out[io + 1] = (uint8_t)c->target, out[io + 2] = 2, w16(out + io + 4, FRAMES);
        for (int f = 0; f < FRAMES; f++) {
            uint8_t *k = out + io + 12 + 12 * f;
            float v = value(s, g, (int)d, f);
            wf(k, (float)f);
            if (c->vis) w32(k + 4, (uint32_t)v);
            else wf(k + 4, v);
            wf(k + 8, 0);
        }
        at = io + 12 + 12 * FRAMES;
    }
    w32(out + pai + 4, at - pai);
    return at;
}

static void setup(void) {
    for (int g = 0; g < TYPES; g++) {
        int moving = g == 2 ? 19 : MOVING;
        for (int i = 0; i < moving; i++) {
            Def *c = &defs[g][n_defs[g]++];
            snprintf(c->name, sizeof c->name, "N_T%dPos_%02d", g, i);
        }
        if (g < 2) {
            snprintf(defs[g][n_defs[g]].name, 29, "W_T%dLine_00", g), defs[g][n_defs[g]++].target = 8;
            snprintf(defs[g][n_defs[g]].name, 29, "N_T%dShown_00", g), defs[g][n_defs[g]++].vis = 1;
            snprintf(defs[g][n_defs[g]].name, 29, "N_T%dTurn_00", g), defs[g][n_defs[g]++].target = 5;
        }
    }
    uint32_t per = 0;
    for (int g = 0; g < TYPES; g++) {
        for (int s = 0; s < SETS; s++) blob_size[g] = build(s, g, blob[s][g]);
        per += blob_size[g];
    }
    guides = malloc((size_t)per * SETS);
    for (int s = 0; s < SETS; s++) {
        uint8_t *p = guides + (size_t)s * per;
        for (int g = 0; g < TYPES; g++) memcpy(p, blob[s][g], blob_size[g]), p += blob_size[g];
    }
    cp.loaded = 1, cp.n_sets = SETS - 1, cp.n_guides = TYPES, cp.guide_set = per, cp.guides = guides;
    for (int g = 0; g < TYPES; g++) cp.guide_size[g] = blob_size[g];
}

// The panes as set s's type g shows them at frame f; noise > 0 moves the turn of the other type (another animation)
static void show(int s, int g, int f) {
    for (int t = 0; t < TYPES; t++)
        for (int d = 0; d < n_defs[t]; d++) pane(defs[t][d].name);
    for (int i = 0; i < n_panes; i++) memset(panes[i].b, 0, sizeof panes[i].b), panes[i].b[0x58] = 0x80;
    for (int d = 0; d < n_defs[g]; d++) {
        const Def *c = &defs[g][d];
        float v = value(s, g, d, f);
        if (c->vis) pane(c->name)->b[0x58] = (uint8_t)(0x80 | (v != 0));
        else put_f(c->name, c->target, v);
        if (c->target == 8) put_f(c->name, 0, 500.0f + v / 2);   // the line's x: its near end at 500
    }
}

// The panes show set s's moving values of type g at frame f (positions, width with the line's x, shown flags)
static int shows(int s, int g, int f) {
    for (int d = 0; d < n_defs[g]; d++) {
        const Def *c = &defs[g][d];
        float v = value(s, g, d, f);
        if (c->target == 5) continue;
        if (c->vis) {
            if ((pane(c->name)->b[0x58] & 1) != (v != 0)) return 0;
        } else if (fabsf(get_f(c->name, c->target) - v) > 1e-3f) {
            return 0;
        }
        if (c->target == 8 && fabsf(get_f(c->name, 0) - (500.0f + v / 2)) > 1e-3f) return 0;
    }
    return 1;
}

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static int ambiguous(int s, int g, int f, int want) { return g == 1 && s != 2 && f >= 2 && want == 2; }

int main(void) {
    setup();
    for (int g = 0; g < TYPES; g++) CHECK(read_curves(g), "type %d's animation reads", g);
    CHECK(n_frames[0] == FRAMES && n_frames[1] == FRAMES, "frames %d %d", n_frames[0], n_frames[1]);
    for (int g = 0; g < 2; g++) {
        int moves = 0, still = 0;
        for (int i = 0; i < n_curves[g]; i++) moves += curve[g][i].moves, still += !curve[g][i].moves;
        CHECK(moves == MOVING + 2 && still == 1, "type %d: %d curves move, %d do not", g, moves, still);
    }

    // Every tip of every set, moved to every set
    long moved = 0, left = 0;
    for (int noise = 0; noise < 2; noise++)
        for (int s = 0; s < SETS; s++)
            for (int g = 0; g < TYPES; g++)
                for (int f = 0; f < FRAMES; f++)
                    for (int want = 0; want < SETS; want++) {
                        show(s, g, f);
                        if (noise) put_f("N_T1Turn_00", 5, 77.0f), put_f("N_T0Pos_00", 6, 3.0f);   // other values
                        static Pane before[MAX_PANES];
                        memcpy(before, panes, sizeof panes);
                        int r = tip_move(want), same = !memcmp(before, panes, sizeof panes);
                        if (g == 2 || ambiguous(s, g, f, want)) {
                            CHECK(!r && same, "set %d type %d frame %d to %d: left as it is (returns %d, same %d)", s,
                                  g, f, want, r, same);
                            left++;
                        } else {
                            CHECK(r && shows(want, g, f), "set %d type %d frame %d to %d: moved (returns %d)", s, g,
                                  f, want, r);
                            moved++;
                        }
                    }
    printf("tips moved %ld, left as they were %ld\n", moved, left);

    // Moving to the set it shows writes nothing; the moved panes are marked for a new matrix
    show(3, 0, 2);
    static Pane before[MAX_PANES];
    memcpy(before, panes, sizeof panes);
    CHECK(tip_move(3) && !memcmp(before, panes, sizeof panes), "to the same set: nothing written");
    CHECK(tip_move(1) && (pane("N_T0Pos_05")->b[0x58] & 0x10), "a moved pane is marked dirty");

    // A tip it does not know: one position off by more than the tolerance
    show(1, 0, 3);
    put_f("N_T0Pos_07", 0, get_f("N_T0Pos_07", 0) + 1.0f);
    memcpy(before, panes, sizeof panes);
    CHECK(!tip_move(2) && !memcmp(before, panes, sizeof panes), "an unknown tip is left as it is");

    // Two panes of one name: not one tip's
    show(1, 0, 3);
    Pane *twin = &panes[n_panes++];
    *twin = *pane("N_T0Pos_03");
    memcpy(before, panes, sizeof panes);
    CHECK(!tip_move(2) && !memcmp(before, panes, sizeof panes), "a pane name found twice: left as it is");
    n_panes--;

    // The page closed: done, nothing written (the next tip opens from the new set)
    show(1, 0, 3);
    page_open = 0;
    memcpy(before, panes, sizeof panes);
    CHECK(tip_move(2) && !memcmp(before, panes, sizeof panes), "page closed: nothing written");
    page_open = 1;

    // ov_controls_poll on the game thread: a known tip moves at once and the request clears
    curves_read = 0;
    show(0, 0, 2);
    tip_want = 1 + 3;
    now_ns = 1000000000ull;
    ov_controls_poll();
    CHECK(!tip_want && shows(3, 0, 2), "poll: moved and cleared (want %d)", tip_want);
    // an unknown tip is tried again for TIP_TRY_MS, then given up with a log line, its panes untouched
    show(0, 2, 1);
    memcpy(before, panes, sizeof panes);
    tip_want = 1 + 1;
    int tries = 0;
    for (int ms = 0; ms <= TIP_TRY_MS + 100 && tip_want; ms += 10) now_ns = 2000000000ull + ms * 1000000ull, ov_controls_poll(), tries++;
    CHECK(!tip_want && !memcmp(before, panes, sizeof panes) && strstr(last_log, "not one this build knows"),
          "poll: an unknown tip is given up after %d ms (want %d, log \"%s\")", TIP_TRY_MS, tip_want, last_log);
    CHECK(tries * 10 >= TIP_TRY_MS, "poll: tried for %d ms", tries * 10);

    printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures != 0;
}
