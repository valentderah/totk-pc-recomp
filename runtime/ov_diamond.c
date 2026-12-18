// The live prompts' action diamond follows the buttons the actions are bound to: with prompts = live
// (romfs-patches-live) and a pad style the live prompts draw, each of the two slot pairs of the diamond around the
// action prompt (DoCommand_00) trades places when its actions are bound to each other's corners (ov_font.c
// ov_diamond_swaps): A and B when A is on the south button and B on the east one, X and Y when X is on the west button
// and Y on the north one. The Xbox layout's defaults trade both (A at the bottom, B on the right, X on the left, Y at
// the top); the Nintendo layout's, a Nintendo pad and the keyboard keep the Switch's (A on the right, B at the bottom,
// X at the top, Y on the left). The letters around the diamond already follow the controller (ov_font.c); this moves
// the panes they and the buttons sit in.
//
// The moves are those tools/make_romfs_patches.py bflyt_xbox_diamond makes in the archive for prompts = xbox-label and
// playstation-xbox (its DIAMOND_* tables), made here on the live nn::ui2d::Pane tree of the open DoCommand_00 screen
// (menu_cursor.c menu_ui_panes), so a switch of device or layout shows on the prompt already on screen:
// - each button with its bar (N_Btn<K>_00, A's held and companion buttons) and the flashes of a repeated press
//   (P_Capture<K>_01..03) take the translation of their partner's piece (A's of B, X's of Y);
// - each letter around a diamond (T_<letter>_<n>) takes the place of its partner letter;
// - A's hold flashes (N_LoopA_03) move as A's repeated-press flashes do;
// - X's and Y's bar pieces (the flash, its capture source, the bar, the text) trade origin, translation, rotation
//   and scale, so the bar of the button on the left reaches left.
// A piece's values in either arrangement come from the panes themselves, held from the first time the screen is
// read (the Switch's, as the archive has them; an aspect overlay moves only the layout's root pane): a piece takes its
// partner's held values. A pane is written only while it holds one arrangement's values exactly; one that holds
// anything else (an animation or the game moved it) is left as it is.
//
// Not done here (the archive tool does both): the lit base pictures (P_Base<K>_00) keep the Switch's rotation, scale
// and texture, since nn::ui2d::Material's texture fields at run time are not known; the bar texts (T_Guide*,
// T_CaptureGuide*) keep their own text alignment, since nn::ui2d::TextBox's is not known either.
//
// nn::ui2d::Pane (1.4.3, as ov_controls.c tip_move writes it): translation (3 floats), rotation (3) and scale (2) from
// +0x30, the flags at +0x58 (0x10: rebuild the matrix), the origin byte at +0x5b (the BFLYT's pane +0x09: menu_cursor.c
// pane_box reads it), the name at +0xb0.
//
// Game thread (input.c input_poll), 1.4.3 only, no file I/O: at most every TICK_MS a scan of the open screens for
// DoCommand_00; the pane tree is walked only when the screen is new or opened again, the swaps changed
// (ov_diamond_swaps), or every RECHECK_MS while it stays open (a layout the game built again at the same address).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "platform/platform.h"


#define DIAMOND_LAYOUT "DoCommand_00"
enum { PANE_FLOATS = 0x30, PANE_FLAGS = 0x58, PANE_BASE = 0x5b, PANE_NAME = 0xb0, PANE_NAME_MAX = 24, PANE_DIRTY = 0x10 };
enum { TICK_MS = 50, RECHECK_MS = 250, RETRY_MS = 5000, MAX_LETTERS = 64 };
// What a piece takes from its partner: its translation x and y (K_XY), its origin, translation, rotation and scale
// (K_FULL), or its own translation moved as far as P_CaptureA_01 is from P_CaptureB_01 (K_SHIFT)
enum { K_XY, K_FULL, K_SHIFT };

// make_romfs_patches.py DIAMOND_MOVES, N_LoopA_03 and DIAMOND_MIRROR (both ways): (pane, the pane whose place it takes)
static const struct { const char *name, *like; uint8_t kind; } fixed[] = {
    {"N_BtnA_00", "N_BtnB_00", K_XY}, {"N_BtnA_01", "N_BtnB_00", K_XY}, {"N_CompanionBtnA_00", "N_BtnB_00", K_XY},
    {"N_BtnB_00", "N_BtnA_00", K_XY}, {"N_BtnX_00", "N_BtnY_00", K_XY}, {"N_BtnY_00", "N_BtnX_00", K_XY},
    {"P_CaptureA_01", "P_CaptureB_01", K_XY}, {"P_CaptureA_02", "P_CaptureB_02", K_XY},
    {"P_CaptureA_03", "P_CaptureB_03", K_XY}, {"P_CaptureB_01", "P_CaptureA_01", K_XY},
    {"P_CaptureB_02", "P_CaptureA_02", K_XY}, {"P_CaptureB_03", "P_CaptureA_03", K_XY},
    {"P_CaptureX_01", "P_CaptureY_01", K_XY}, {"P_CaptureX_02", "P_CaptureY_02", K_XY},
    {"P_CaptureX_03", "P_CaptureY_03", K_XY}, {"P_CaptureY_01", "P_CaptureX_01", K_XY},
    {"P_CaptureY_02", "P_CaptureX_02", K_XY}, {"P_CaptureY_03", "P_CaptureX_03", K_XY},
    {"N_LoopA_03", "P_CaptureB_01", K_SHIFT},
    {"P_CaptureX_00", "P_CaptureY_00", K_FULL}, {"P_CaptureY_00", "P_CaptureX_00", K_FULL},
    {"N_CaptureX_00", "N_CaptureY_00", K_FULL}, {"N_CaptureY_00", "N_CaptureX_00", K_FULL},
    {"P_CaptureKeyX_00", "P_CaptureKeyY_00", K_FULL}, {"P_CaptureKeyY_00", "P_CaptureKeyX_00", K_FULL},
    {"W_BaseX_00", "W_BaseY_00", K_FULL}, {"W_BaseY_00", "W_BaseX_00", K_FULL},
    {"T_GuideX_00", "T_GuideY_00", K_FULL}, {"T_GuideY_00", "T_GuideX_00", K_FULL},
    {"T_GuideX_TW", "T_GuideY_TW", K_FULL}, {"T_GuideY_TW", "T_GuideX_TW", K_FULL},
    {"T_CaptureGuideX_00", "T_CaptureGuideY_00", K_FULL}, {"T_CaptureGuideY_00", "T_CaptureGuideX_00", K_FULL},
    {"T_CaptureGuideX_TW", "T_CaptureGuideY_TW", K_FULL}, {"T_CaptureGuideY_TW", "T_CaptureGuideX_TW", K_FULL},
};
enum { N_FIXED = sizeof fixed / sizeof *fixed };
static const char LETTERS[] = "ABXY", PARTNER[] = "BAYX";   // A's place on an Xbox pad is B's on a Switch, X's Y's
enum { SWAP_AB = 1, SWAP_XY = 2 };   // ov_diamond_swaps' bits

// The pair a fixed piece belongs to: the key letter just before the name's last '_' (N_BtnA_00, P_CaptureB_01,
// N_LoopA_03: A and B; W_BaseX_00, T_GuideY_TW: X and Y)
static int fixed_group(int i) {
    const char *u = strrchr(fixed[i].name, '_');
    return u && u > fixed[i].name && (u[-1] == 'A' || u[-1] == 'B') ? SWAP_AB : SWAP_XY;
}
// A letter's pair: A and B, or X and Y
static int letter_group(int l) { return l < 2 ? SWAP_AB : SWAP_XY; }

typedef struct { float v[8]; uint8_t base; } Look;   // translation, rotation, scale; origin
typedef struct { uint64_t pane; int found; } Seen;

static int have_home;                      // the Switch's values were read (once: every instance is the same archive's)
static Look home[N_FIXED], to[N_FIXED];    // each piece in the Switch's arrangement and in the Xbox pad's
static struct { char name[PANE_NAME_MAX + 1]; int letter; Look home, to; } letter[MAX_LETTERS];
static int n_letters, overflow;
static Seen seen_fixed[N_FIXED], seen_letter[MAX_LETTERS];
static int told;                           // the layout was not one this knows (logged once)

static int fixed_index(const char *name) {
    for (int i = 0; i < N_FIXED; i++)
        if (!strcmp(fixed[i].name, name)) return i;
    return -1;
}

// The _TW guide texts are the Traditional Chinese layout's own: a layout without them (or without the partner of one)
// is read all the same, the piece being left out
static int skipped(int i) {
    size_t n = strlen(fixed[i].name);
    if (n < 4 || strcmp(fixed[i].name + n - 3, "_TW")) return 0;
    int like = fixed_index(fixed[i].like);
    return !seen_fixed[i].found || like < 0 || !seen_fixed[like].found;
}

// T_<A|B|X|Y>_<digits>: the index of its letter in LETTERS, -1 for another name
static int letter_of(const char *s) {
    if (s[0] != 'T' || s[1] != '_' || !s[2] || s[3] != '_' || !s[4]) return -1;
    const char *k = strchr(LETTERS, s[2]);
    if (!k) return -1;
    for (const char *p = s + 4; *p; p++)
        if (*p < '0' || *p > '9') return -1;
    return (int)(k - LETTERS);
}

static void note(void *arg, uint64_t pane, const char *name) {
    (void)arg;
    if (!name[0] || name[1] != '_') return;
    int l = letter_of(name);
    if (l >= 0) {
        for (int i = 0; i < n_letters; i++)
            if (!strcmp(letter[i].name, name)) { seen_letter[i].pane = pane, seen_letter[i].found++; return; }
        if (have_home) return;   // (a letter the first layout did not have: left as it is)
        if (n_letters == MAX_LETTERS) { overflow = 1; return; }
        int i = n_letters++;
        snprintf(letter[i].name, sizeof letter[i].name, "%s", name);
        letter[i].letter = l;
        seen_letter[i] = (Seen){pane, 1};
        return;
    }
    int i = fixed_index(name);
    if (i >= 0) seen_fixed[i].pane = pane, seen_fixed[i].found++;
}

// A pane pointer as menu_cursor.c ok_at takes one: in the guest's range, aligned, readable through its name
static int pane_ok(uint64_t p) {
    return p >= 0x10000 && p < (1ull << 47) && !(p & 7) && mem_guest_readable(p, PANE_NAME + PANE_NAME_MAX);
}
static Look look_of(uint64_t p) {
    Look k;
    memcpy(k.v, (const void *)(uintptr_t)(p + PANE_FLOATS), sizeof k.v);
    k.base = *(const volatile uint8_t *)(uintptr_t)(p + PANE_BASE);
    return k;
}
static int sane(const Look *k) {
    for (int i = 0; i < 8; i++)
        if (!isfinite(k->v[i]) || fabsf(k->v[i]) > 100000.0f) return 0;
    return 1;
}
static int same(const Look *a, const Look *b, int kind) {
    for (int i = 0; i < (kind == K_FULL ? 8 : 2); i++)
        if (!(fabsf(a->v[i] - b->v[i]) < 0.01f)) return 0;
    return kind != K_FULL || a->base == b->base;
}
static void put(uint64_t p, const Look *k, int kind) {
    memcpy((void *)(uintptr_t)(p + PANE_FLOATS), k->v, kind == K_FULL ? sizeof k->v : 2 * sizeof(float));
    if (kind == K_FULL) *(volatile uint8_t *)(uintptr_t)(p + PANE_BASE) = k->base;
    *(volatile uint8_t *)(uintptr_t)(p + PANE_FLAGS) |= PANE_DIRTY;
}

static int give_up(const char *why, const char *name) {
    if (!told) {
        told = 1;
        rt_log("diamond: %s does not read as the layout this knows (%s%s%s): the action prompt's diamond keeps the "
               "Switch's arrangement", DIAMOND_LAYOUT, why, name ? " " : "", name ? name : "");
    }
    return -1;
}

// The Switch's values of every piece, from the panes just walked, and the Xbox pad's from them. The letters must sit
// as a Switch's face buttons do (A right, B below, X above, Y left), every letter's panes in one place.
static int capture_home(void) {
    for (int i = 0; i < N_FIXED; i++) {
        if (skipped(i)) continue;
        home[i] = look_of(seen_fixed[i].pane);
        if (!sane(&home[i])) return give_up("a pane's values", fixed[i].name);
    }
    float place[4][2] = {{0}}, n[4] = {0};
    for (int i = 0; i < n_letters; i++) {
        letter[i].home = look_of(seen_letter[i].pane);
        if (!sane(&letter[i].home)) return give_up("a letter's values", letter[i].name);
        place[letter[i].letter][0] += letter[i].home.v[0], place[letter[i].letter][1] += letter[i].home.v[1];
        n[letter[i].letter]++;
    }
    for (int l = 0; l < 4; l++) {
        char name[4] = {'T', '_', LETTERS[l], 0};
        if (!n[l]) return give_up("no letter", name);
        place[l][0] /= n[l], place[l][1] /= n[l];
    }
    for (int i = 0; i < n_letters; i++)
        if (fabsf(letter[i].home.v[0] - place[letter[i].letter][0]) > 2.0f ||
            fabsf(letter[i].home.v[1] - place[letter[i].letter][1]) > 2.0f)
            return give_up("letters of one button in different places", letter[i].name);
    const float *a = place[0], *b = place[1], *x = place[2], *y = place[3];
    if (!(a[0] > 20 && fabsf(a[1]) < 15 && b[1] < -20 && fabsf(b[0]) < 15 && x[1] > 20 && fabsf(x[0]) < 15 &&
          y[0] < -20 && fabsf(y[1]) < 15))
        return give_up("letters not around the diamond as on a Switch", NULL);
    int from = fixed_index("P_CaptureA_01");
    for (int i = 0; i < N_FIXED; i++) {
        int like = fixed_index(fixed[i].like);
        to[i] = fixed[i].kind == K_FULL ? home[like] : home[i];
        for (int k = 0; k < 2; k++)
            to[i].v[k] = fixed[i].kind == K_XY ? home[like].v[k]
                       : fixed[i].kind == K_SHIFT ? home[i].v[k] + home[like].v[k] - home[from].v[k] : to[i].v[k];
    }
    for (int i = 0; i < n_letters; i++) {
        int partner = (int)(strchr(LETTERS, PARTNER[letter[i].letter]) - LETTERS);
        letter[i].to = letter[i].home;
        letter[i].to.v[0] = place[partner][0], letter[i].to.v[1] = place[partner][1];
    }
    have_home = 1;
    rt_log("diamond: %s read: %d pieces and %d letters follow the pad layout", DIAMOND_LAYOUT, N_FIXED, n_letters);
    return 0;
}

// One piece toward its arrangement: 1 written, 0 already there, -1 neither arrangement's values (left as it is)
static int settle(uint64_t pane, const Look *from, const Look *goal, int kind) {
    Look now = look_of(pane);
    int at_from = same(&now, from, kind), at_goal = same(&now, goal, kind);
    if (at_goal) return 0;
    if (!at_from) return -1;
    put(pane, goal, kind);
    return 1;
}

// Walks the open screen's panes and puts each piece of a pair whose bit is set in swaps in its partner's place, the
// others in their own: the panes written, -1 when the screen did not read as the layout this knows (nothing written
// then); *other: panes left as they are
static int arrange(int swaps, int *other) {
    *other = 0;
    overflow = 0;
    memset(seen_fixed, 0, sizeof seen_fixed);
    memset(seen_letter, 0, sizeof seen_letter);
    if (!have_home) n_letters = 0;
    if (!menu_ui_panes(DIAMOND_LAYOUT, note, NULL)) return give_up("its pane tree did not read", NULL);
    if (overflow) return give_up("too many letters", NULL);
    for (int i = 0; i < N_FIXED; i++)
        if (!skipped(i) && (seen_fixed[i].found != 1 || !pane_ok(seen_fixed[i].pane)))
            return give_up(seen_fixed[i].found > 1 ? "a pane found twice" : seen_fixed[i].found ? "a pane unreadable"
                           : "a pane missing", fixed[i].name);
    for (int i = 0; i < n_letters; i++)
        if (seen_letter[i].found > 1 || (seen_letter[i].found && !pane_ok(seen_letter[i].pane)))
            return give_up(seen_letter[i].found > 1 ? "a letter found twice" : "a letter unreadable", letter[i].name);
    if (!have_home && capture_home() < 0) return -1;
    int written = 0;
    for (int i = 0; i < N_FIXED; i++) {
        if (skipped(i)) continue;
        int want = (swaps & fixed_group(i)) != 0;
        int r = settle(seen_fixed[i].pane, want ? &home[i] : &to[i], want ? &to[i] : &home[i], fixed[i].kind);
        if (r > 0) written++;
        else if (r < 0) ++*other;
    }
    for (int i = 0; i < n_letters; i++) {
        if (!seen_letter[i].found) continue;
        const Look *h = &letter[i].home, *t = &letter[i].to;
        int want = (swaps & letter_group(letter[i].letter)) != 0;
        int r = settle(seen_letter[i].pane, want ? h : t, want ? t : h, K_XY);
        if (r > 0) written++;
        else if (r < 0) ++*other;
    }
    return written;
}

void ov_diamond_poll(void) {
    static int ticked, last_want = -1, failed, other_told, relaid;
    static uint64_t last_tick, last_walk, last_root;
    if (rt_game_version != 143 || !ov_prompts_live()) return;   // (menu_cursor.c's screen manager is 1.4.3's)
    uint64_t now = plat_now_ms();
    if (ticked && now - last_tick < TICK_MS) return;
    ticked = 1, last_tick = now;
    uint64_t root = menu_ui_root(DIAMOND_LAYOUT);
    if (!root) { last_root = 0; return; }
    int want = ov_diamond_swaps() & (SWAP_AB | SWAP_XY);
    if (root == last_root && want == last_want && now - last_walk < (uint64_t)(failed ? RETRY_MS : RECHECK_MS)) return;
    int changed = want != last_want;
    last_root = root, last_want = want, last_walk = now;
    int other, n = arrange(want, &other);
    failed = n < 0;
    if (n > 0 && (changed || relaid++ < 3))   // (a screen the game builds again: its first few times only)
        rt_log("diamond: the action prompt's diamond: A and B %s, X and Y %s: %d pane(s) moved",
               want & SWAP_AB ? "swapped" : "in the Switch's places", want & SWAP_XY ? "swapped" : "in the Switch's places",
               n);
    if (n >= 0 && other && (changed || n > 0) && !other_told) {
        other_told = 1;
        rt_log("diamond: %d pane(s) of the diamond hold other values than either arrangement (an animation or the "
               "game moved them): left as they are", other);
    }
}
