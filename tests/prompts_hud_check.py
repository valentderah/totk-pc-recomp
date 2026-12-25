"""Check the live button guide's images (runtime/prompts_hud.c prompts_hud_load and prompts_hud_draw) against a
synthetic hud_glyphs.bin written here in the layout tools/button_icons.py live_hud_glyphs writes (no fontTools, no game
files): each image is filled with a value of its own, so a draw names the image it copied.

What it checks: the game's own image stays (draw returns 0) for the Switch style as bound by default, for a pad's stick
images and for a key without a drawing; a remapped button shows the image of the button it is bound to; the Steam Deck
and the Steam Controller get their own variant's images, and their Xbox counterparts' with a file of six variants (an
older setup); the keyboard shows the bound key's keycap, the movement image its four keys; a damaged file, one of
another size or a missing one is refused (the Roboto drawing then).

Usage: python tests/prompts_hud_check.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIDE = 108
CODES = (0xE040, 0xE041, 0xE042, 0xE043, 0xE044, 0xE045, 0xE046, 0xE047, 0xE04B, 0xE04C, 0xE056, 0xE057,
         0xE060, 0xE061, 0xE062, 0xE063)   # button_icons.LIVE_HUD_CODES
NKEYS = 90
NONE, OWN = 0xFFFF, 0x10000


def fnv1a64(data):
    h = 0xcbf29ce484222325
    for b in data:
        h = ((h ^ b) * 0x100000001b3) & 0xffffffffffffffff
    return h


def hud_file(variants, keys_with_image, side=SIDE):
    """Image of (variant v, code index c) filled with (v * len(CODES) + c) mod 251 + 1; variant 0's entries are the
    game's own glyph of their code (OWN); key k's image, after those, with (200 + k) mod 251 + 1."""
    entries, images = [], []
    for v in range(variants):
        for c in range(len(CODES)):
            entries.append(len(images) | (OWN if v == 0 else 0))
            images.append(bytes([(v * len(CODES) + c) % 251 + 1]) * side * side)
    keys = []
    for k in range(NKEYS):
        if k in keys_with_image:
            keys.append(len(images))
            images.append(bytes([(200 + k) % 251 + 1]) * side * side)
        else:
            keys.append(NONE)
    out = bytearray(b'TKHG') + struct.pack('<6I', 1, side, variants, len(CODES), NKEYS, len(images))
    out += struct.pack(f'<{len(CODES)}H', *CODES) + struct.pack(f'<{len(entries)}I', *entries)
    out += struct.pack(f'<{NKEYS}I', *keys)
    for image in images:
        out += image
    return bytes(out + struct.pack('<Q', fnv1a64(out)))


HARNESS = r"""
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "input.h"
#include "input_map.h"
#include "pad_family.h"
#include "platform/platform.h"
#include "prompts_hud.h"
#include "prompts_live.h"
static int g_style, g_layout, g_family;
static InputMap g_map;
static volatile int32_t pl_variants = PL_VAR_DECK;
int input_prompts_active_style(void) { return g_style; }
int input_prompts_pad_layout(void) { return g_layout; }
int input_prompts_pad_family(void) { return g_family; }
void input_map_snapshot(InputMap *m) { *m = g_map; }
const char *input_key_name(int key) { (void)key; return "k"; }
void plat_once(PlatOnce *o, void (*fn)(void *arg), void *arg) { if (!o->state) { o->state = 1; fn(arg); } }
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n + 1);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return NULL; }
    fclose(f); d[n] = 0; *size = (uint64_t)n;
    return d;
}
void rt_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vfprintf(stdout, fmt, a); va_end(a); putchar('\n'); }
@LIVE_FUNCTIONS@
static int fails;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed (line %d): %s\n", __LINE__, #expr); fails++; } } while (0)
static uint8_t img[108 * 108];
// The value a draw left: the image's fill (1..251), 0 for the game's own image, -1 for a mixed image
static int draw(int id) {
    memset(img, 0xee, sizeof img);
    if (!prompts_hud_draw(id, 108, 108, img)) return 0;
    for (int i = 1; i < 108 * 108; i++) if (img[i] != img[0]) return -1;
    return img[0];
}
static int code_image(int v, int c) { return (v * 16 + c) % 251 + 1; }
static int key_image(int k) { return (200 + k) % 251 + 1; }
static void bind_pad(int layout, int pad, int action) {
    g_map.pads[layout][g_map.npads[layout]].pad = (uint8_t)pad;
    g_map.pads[layout][g_map.npads[layout]++].action = (uint8_t)action;
}
static void bind_key(int key, int action) {
    g_map.keys[g_map.nkeys].key = (uint8_t)key;
    g_map.keys[g_map.nkeys++].action = (uint8_t)action;
}
enum { A = 1, B, X, Y, L, ZL, LST_UP, LST_FULL };
int main(int argc, char **argv) {
    (void)argc;
    const char *dir = argv[1];
    int expect_variants = atoi(argv[2]);
    int got = prompts_hud_load(dir, 108);
    if (expect_variants <= 0) {   // a file the runtime must refuse
        CHECK(got == 0);
        return fails != 0;
    }
    CHECK(got == expect_variants);
    if (got >= PL_VAR_COUNT) pl_variants = PL_VAR_COUNT;
    // The Switch style as bound by default: the game's own images, both layouts
    g_style = PROMPTS_NINTENDO, g_family = PAD_FAMILY_XBOX;
    for (g_layout = 0; g_layout < 2; g_layout++) {
        memset(&g_map, 0, sizeof g_map);
        for (int id = A; id <= LST_FULL; id++) CHECK(draw(id) == 0);
    }
    // ... but A bound to the bottom button on the Nintendo layout shows the game's B glyph (variant 0, code E041)
    g_layout = PAD_LAYOUT_NINTENDO;
    bind_pad(PAD_LAYOUT_NINTENDO, PAD_SOUTH, B_A);
    CHECK(draw(A) == code_image(0, 1));
    // Xbox by label: L is LB (variant 2, code E044); A on the bottom button by default: variant 2's E040
    memset(&g_map, 0, sizeof g_map);
    g_style = PROMPTS_XBOX, g_layout = PAD_LAYOUT_XBOX;
    CHECK(draw(L) == code_image(PL_VAR_XBOX_LABEL, 4));
    CHECK(draw(A) == code_image(PL_VAR_XBOX_LABEL, 0));
    CHECK(draw(ZL) == code_image(PL_VAR_XBOX_LABEL, 6));
    // L bound to R shows the R image; ZL bound to Plus shows Plus (E04B, index 8)
    bind_pad(PAD_LAYOUT_XBOX, PAD_R, B_L);
    bind_pad(PAD_LAYOUT_XBOX, PAD_START, B_ZL);
    CHECK(draw(L) == code_image(PL_VAR_XBOX_LABEL, 5));
    CHECK(draw(ZL) == code_image(PL_VAR_XBOX_LABEL, 8));
    // A on a paddle: no glyph, the game's own image
    memset(&g_map, 0, sizeof g_map);
    bind_pad(PAD_LAYOUT_XBOX, PAD_LPADDLE1, B_A);
    CHECK(draw(A) == 0);
    memset(&g_map, 0, sizeof g_map);
    // A pad's stick images: the game's own
    CHECK(draw(LST_UP) == 0 && draw(LST_FULL) == 0);
    // The Steam Deck and the Steam Controller: their own variants, or Xbox's with an older file
    int full = got >= PL_VAR_COUNT;
    g_family = PAD_FAMILY_DECK;
    CHECK(draw(L) == code_image(full ? PL_VAR_DECK_LABEL : PL_VAR_XBOX_LABEL, 4));
    g_layout = PAD_LAYOUT_NINTENDO;
    CHECK(draw(ZL) == code_image(full ? PL_VAR_DECK : PL_VAR_XBOX, 6));
    g_family = PAD_FAMILY_STEAM;
    CHECK(draw(L) == code_image(full ? PL_VAR_STEAM : PL_VAR_XBOX, 4));
    g_layout = PAD_LAYOUT_XBOX;
    CHECK(draw(L) == code_image(full ? PL_VAR_STEAM_LABEL : PL_VAR_XBOX_LABEL, 4));
    // PlayStation by position: A on the right button is the PS variant's E040
    g_style = PROMPTS_PLAYSTATION, g_layout = PAD_LAYOUT_NINTENDO, g_family = PAD_FAMILY_PLAYSTATION;
    CHECK(draw(A) == code_image(PL_VAR_PS, 0));
    CHECK(draw(B) == code_image(PL_VAR_PS, 1));
    // The keyboard: the bound key's keycap; without a binding the defaults (E, left shift, ...)
    g_style = PROMPTS_PC;
    CHECK(draw(A) == key_image(KEY_E));
    CHECK(draw(B) == key_image(KEY_LSHIFT));
    bind_key(KEY_F, B_A);
    CHECK(draw(A) == key_image(KEY_F));
    bind_key(KEY_INSERT, B_X);   // no image for that key in this file: the game's own
    CHECK(draw(X) == 0);
    // The stick: W alone for the up image, W A S D for the movement image (a picture of four cells)
    CHECK(draw(LST_UP) == key_image(KEY_W));
    bind_key(KEY_UP, B_SL_UP);
    CHECK(draw(LST_UP) == key_image(KEY_UP));
    CHECK(draw(LST_FULL) == -1);
    int lit = 0;
    for (int i = 0; i < 108 * 108; i++) lit += img[i] != 0;
    CHECK(lit > 108 * 108 / 8 && lit < 108 * 108 / 2);
    if (!fails) printf("prompts_hud_check: all cases pass (%d variants)\n", got);
    return fails != 0;
}
"""


def function(source, signature):
    pos = source.index(signature)
    return source[pos:source.index('\n}', pos) + 2]


def key_id(name):
    """The KEY_* id of name (runtime/input_map.h's enum order)."""
    enum = (ROOT / 'runtime' / 'input_map.h').read_text(encoding='utf-8')
    enum = enum[enum.index('KEY_NONE = 0,'):enum.index('KEY_COUNT')]
    import re
    return re.findall(r'\b(KEY_\w+)', enum).index(name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default='clang')
    args = ap.parse_args()
    live = (ROOT / 'runtime' / 'prompts_live.c').read_text(encoding='utf-8')
    functions = '\n'.join(function(live, s) for s in (
        'int prompts_live_variant_usable(int v) {', 'int prompts_live_variant_for(int style, int layout, int family) {',
        'uint32_t prompts_live_cp_for_pad(int pad, int layout) {'))
    rt = ROOT / 'runtime'
    keys = set(range(1, NKEYS)) - {key_id('KEY_INSERT')}   # every key but Insert, which the harness checks
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        src = tmp / 'harness.c'
        exe = tmp / ('prompts_hud_check.exe' if os.name == 'nt' else 'prompts_hud_check')
        src.write_text(HARNESS.replace('@LIVE_FUNCTIONS@', functions), encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu23', '-Wall', '-Wno-c23-extensions', '-I', str(rt), '-I',
                        str(rt / 'third_party' / 'imgui'), str(src), str(rt / 'prompts_hud.c'), '-o', str(exe), '-lm'],
                       check=True)
        bad = bytearray(hud_file(10, keys))
        bad[100] ^= 1
        cases = [('full', hud_file(10, keys), '10'), ('older', hud_file(6, keys), '6'), ('damaged', bytes(bad), '0'),
                 ('other-size', hud_file(10, keys, side=72), '0'), ('missing', None, '0')]
        failed = 0
        for name, data, expect in cases:
            d = tmp / name
            d.mkdir()
            if data is not None:
                (d / 'hud_glyphs.bin').write_bytes(data)
            r = subprocess.run([str(exe), str(d), expect], capture_output=True, text=True)
            print(f'{name}: {"pass" if r.returncode == 0 else "FAIL"}')
            if r.returncode:
                failed += 1
                print(r.stdout, r.stderr)
        return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
