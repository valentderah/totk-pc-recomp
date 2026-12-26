// runtime/vk_mvid.h without the game: objects whose blocks take turns in a packed array, as the game lays them out.
//   clang -O2 -Wall -I runtime tests/mvid_check.c -o build/mvid_check.exe && build/mvid_check.exe
#include <stdio.h>
#include <stdlib.h>
#include "vk_mvid.h"

static Mvid M;
static int bad;
static uint64_t count[MVID_RESULTS], wrong, wrong_pair, sure;
#define CHECK(c, ...) do { if (!(c)) bad++, printf("FAIL %s:%d: ", __FILE__, __LINE__), printf(__VA_ARGS__), puts(""); } while (0)

typedef struct { uint64_t mesh, c5, c7, s5; int on, born; } Obj;
enum { S7 = 0x100 };

// one object's draw in frame f: its true last blocks are its other copies when it was drawn last frame
static int draw(Obj *o, uint32_t f, int was) {
    uint64_t p = f & 1, a[3] = {o->c5 ? o->c5 + p * o->s5 : 0, 0, o->c7 + p * S7}, st[3] = {o->s5, 0, S7}, pv[3] = {0};
    uint32_t turns;
    mvid_note(&M, f, o->mesh, a);
    int r = mvid_pick(&M, f, o->mesh, a, st, pv, &turns);
    count[r]++, sure += (r == MVID_PAIR && turns >= MVID_SURE) || r == MVID_SELF;
    if (r == MVID_ONLY || r == MVID_PAIR || r == MVID_SELF) {
        uint64_t q = !p;
        if (!was || (o->c5 && pv[0] != o->c5 + q * o->s5) || pv[2] != o->c7 + q * S7) wrong++, wrong_pair += turns >= MVID_SURE;
    }
    return r;
}

static void reset(void) { memset(&M, 0, sizeof M), memset(count, 0, sizeof count), wrong = wrong_pair = sure = 0; }

int main(void) {
    // one skinned object: new, then found, then a known pair, whatever its values
    reset();
    Obj h = {.mesh = 7, .c5 = 0x10000, .c7 = 0x90000, .s5 = 0xc00};
    CHECK(draw(&h, 10, 0) == MVID_NEW_DRAW, "first frame");
    CHECK(draw(&h, 11, 1) == MVID_ONLY, "second frame");
    CHECK(draw(&h, 12, 1) == MVID_PAIR, "third frame");
    CHECK(draw(&h, 20, 0) == MVID_NEW_DRAW, "back after a gap");
    CHECK(!wrong, "one object: %llu wrong", (unsigned long long)wrong);

    // another mesh spawns next to a block bound last frame: no match
    reset();
    Obj a = {.mesh = 1, .c7 = 0x1000}, b = {.mesh = 2, .c7 = 0x1200};
    for (uint32_t f = 100; f < 111; f++) draw(&a, f, f > 100);
    CHECK(draw(&b, 111, 0) == MVID_NEW_DRAW, "spawn of another mesh");
    CHECK(!wrong, "spawn: %llu wrong", (unsigned long long)wrong);

    // a block not written again stays where it is
    reset();
    uint64_t s[3] = {0, 0, 0x5000}, st[3] = {0, 0, S7}, pv[3];
    uint32_t turns;
    mvid_note(&M, 5, 9, s), mvid_note(&M, 6, 9, s);
    CHECK(mvid_pick(&M, 6, 9, s, st, pv, &turns) == MVID_SELF && pv[2] == s[2], "unmoved");

    // the frame counter wraps
    reset();
    for (uint32_t i = 0, f = 0xfffffffau; i < 12; i++, f++) draw(&h, f, i > 0);
    CHECK(!wrong && count[MVID_PAIR] == 10, "wrap: %llu wrong, %llu pairs", (unsigned long long)wrong, (unsigned long long)count[MVID_PAIR]);

    // a missing pair in an earlier bank (bucket full -> turns 0) must not be overwritten by a later bank's turns
    reset();
    uint64_t mb_prev[3] = {0x10000, 0, 0x90000}, mb_cur[3] = {0x10c00, 0, 0x90100}, mb_st[3] = {0xc00, 0, S7}, mb_out[3] = {0};
    mvid_note(&M, 50, 42, mb_prev);
    mvid_note(&M, 51, 42, mb_cur);
    // Fill bank 0's 8-entry probe window for mb_cur[0] with live entries
    uint32_t b0 = (uint32_t)(mvid_mix(0, mb_cur[0] | 1u) >> 20);
    for (uint32_t i = 0; i < MVID_PROBE; i++)
        M.pair[(b0 + i) & (MVID_PAIRS - 1)] = (MvidPair){.addr = (0x50000 + (uint64_t)i * 0x100) | 1u,
                                                         .partner = 0x60000 + (uint64_t)i * 0x100,
                                                         .frame = 51, .turns = 5};
    // Pre-populate bank 2 with a high turn count
    MvidPair *p2 = mvid_pair(&M, 2, mb_cur[2], 50, 1);
    *p2 = (MvidPair){.addr = mb_cur[2] | 3u, .partner = mb_prev[2], .frame = 50, .turns = 7};
    CHECK(mvid_pick(&M, 51, 42, mb_cur, mb_st, mb_out, &turns) == MVID_ONLY && turns == 0,
          "full bank 0 turns must stay 0, got %u", turns);

    // crowds: packed objects, few meshes, random spawns and despawns, drawn in a random order; with bones and without
    for (int bones = 0; bones < 2; bones++)
        for (int meshes = 1; meshes <= 16; meshes *= 4) {
            reset();
            srand(1234);
            enum { N = 300, FR = 4000 };
            static Obj o[N];
            for (int i = 0; i < N; i++)
                o[i] = (Obj){.mesh = 100 + (uint64_t)(rand() % meshes), .c7 = 0x100000 + (uint64_t)i * 2 * S7, .s5 = 0x300,
                             .c5 = bones ? 0x800000 + (uint64_t)((i * 7) % N) * 0x600 : 0, .on = rand() & 1};
            uint64_t draws = 0, could = 0;
            for (uint32_t f = 1000; f < 1000 + FR; f++) {
                int was[N], ord[N];
                for (int i = 0; i < N; i++) {
                    was[i] = o[i].on && f > 1000, ord[i] = i;
                    if (rand() % 200 == 0) o[i].on ^= 1;
                }
                for (int i = N - 1; i > 0; i--) { int j = rand() % (i + 1), t = ord[i]; ord[i] = ord[j], ord[j] = t; }
                for (int k = 0; k < N; k++) if (o[ord[k]].on) draws++, could += was[ord[k]], draw(&o[ord[k]], f, was[ord[k]]);
            }
            uint64_t got = count[MVID_ONLY] + count[MVID_PAIR] + count[MVID_SELF];
            printf("crowd bones %d meshes %2d: %llu draws, %.2f %% of the findable found (sure %.2f %%), ambiguous %llu, wrong %llu (%.4f %%; %llu of them sure), lost %llu\n",
                   bones, meshes, (unsigned long long)draws, 100.0 * got / could, 100.0 * sure / could,
                   (unsigned long long)count[MVID_AMBIG], (unsigned long long)wrong, 100.0 * wrong / draws, (unsigned long long)wrong_pair,
                   (unsigned long long)M.lost);
            CHECK(!wrong_pair, "%llu sure pairs wrong", (unsigned long long)wrong_pair);
        }
    printf("mvid_check: %s\n", bad ? "FAILED" : "passed");
    return bad != 0;
}
