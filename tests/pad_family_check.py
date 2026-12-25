"""Check which live prompt set each controller gets: runtime/pad_family.h's table (SDL type, vendor and product ids,
name -> PAD_FAMILY_*) and runtime/prompts_live.c prompts_live_variant_for (style, pad layout, family -> PL_VAR_*),
compiled into a harness with the given compiler. No game files, no SDL.

The cases that matter most: the Steam Deck (28de:1205) and the handhelds that present their controls as a Deck
(28de:12f0..12ff, #1720) get the Deck's set; the Steam Controllers (28de:1102, 1142, 1106, 1302) their own; Steam's
virtual gamepad and a controller streamed with Steam Link (28de:11ff) are never taken for either, whatever their name.

Usage: python tests/pad_family_check.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "input_map.h"
#include "pad_family.h"
#include "prompts_live.h"
static int fails;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); fails++; } } while (0)
@VARIANT_FOR@
int main(void) {
    const int X = PAD_KIND_XBOX, O = PAD_KIND_OTHER, PS = PAD_KIND_PLAYSTATION, NS = PAD_KIND_NINTENDO;
    // The Steam Deck's controls and the handhelds that present theirs as a Deck
    CHECK(pad_family_for(O, 0x28de, 0x1205, "Steam Deck Controller") == PAD_FAMILY_DECK);
    CHECK(pad_family_for(X, 0x28de, 0x1205, "") == PAD_FAMILY_DECK);
    for (unsigned p = 0x12f0; p <= 0x12ff; p++) CHECK(pad_family_for(O, 0x28de, p, "InputPlumber") == PAD_FAMILY_DECK);
    CHECK(pad_family_for(X, 0x28de, 0x12fe, NULL) == PAD_FAMILY_DECK);
    CHECK(pad_family_for(O, 0x28de, 0x1234, "Steam Deck") == PAD_FAMILY_DECK);
    // Just outside the handhelds' range
    CHECK(pad_family_for(O, 0x28de, 0x12ef, "") == PAD_FAMILY_XBOX);
    CHECK(pad_family_for(O, 0x28de, 0x1300, "") == PAD_FAMILY_XBOX);
    // The Steam Controllers: never the Deck's set
    CHECK(pad_family_for(O, 0x28de, 0x1102, "Steam Controller") == PAD_FAMILY_STEAM);
    CHECK(pad_family_for(O, 0x28de, 0x1142, "") == PAD_FAMILY_STEAM);
    CHECK(pad_family_for(O, 0x28de, 0x1106, NULL) == PAD_FAMILY_STEAM);
    CHECK(pad_family_for(X, 0x28de, 0x1302, "") == PAD_FAMILY_STEAM);
    CHECK(pad_family_for(O, 0x28de, 0x1201, "Steam Controller") == PAD_FAMILY_STEAM);
    // Steam's virtual gamepad / a controller streamed with Steam Link: Xbox, whatever its name says
    CHECK(pad_family_for(X, 0x28de, 0x11ff, "Steam Virtual Gamepad") == PAD_FAMILY_XBOX);
    CHECK(pad_family_for(X, 0x28de, 0x11ff, "Steam Controller") == PAD_FAMILY_XBOX);
    CHECK(pad_family_for(X, 0x28de, 0x11ff, "Steam Deck") == PAD_FAMILY_XBOX);
    // Behind Steam Input a PlayStation or Nintendo pad keeps its type's set; another Valve id stays Xbox
    CHECK(pad_family_for(PS, 0x28de, 0x11ff, "Steam Virtual Gamepad") == PAD_FAMILY_PLAYSTATION);
    CHECK(pad_family_for(PS, 0x054c, 0x0ce6, "DualSense Wireless Controller") == PAD_FAMILY_PLAYSTATION);
    CHECK(pad_family_for(NS, 0x057e, 0x2009, "Pro Controller") == PAD_FAMILY_NINTENDO);
    CHECK(pad_family_for(X, 0x045e, 0x0b12, "Xbox Series X Controller") == PAD_FAMILY_XBOX);
    CHECK(pad_family_for(O, 0x28de, 0x1001, "") == PAD_FAMILY_XBOX);
    // A pad of another vendor named like a Valve one is not taken for it
    CHECK(pad_family_for(O, 0x045e, 0x0b12, "Steam Deck") == PAD_FAMILY_XBOX);
    // The variant: the family picks the Deck's or the Steam Controller's set under the Xbox style, by position for
    // the Nintendo layout and by label for the Xbox layout; other styles ignore it
    const int N = PAD_LAYOUT_NINTENDO, XL = PAD_LAYOUT_XBOX;
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, N, PAD_FAMILY_DECK) == PL_VAR_DECK);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, XL, PAD_FAMILY_DECK) == PL_VAR_DECK_LABEL);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, N, PAD_FAMILY_STEAM) == PL_VAR_STEAM);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, XL, PAD_FAMILY_STEAM) == PL_VAR_STEAM_LABEL);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, N, PAD_FAMILY_XBOX) == PL_VAR_XBOX);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, XL, PAD_FAMILY_XBOX) == PL_VAR_XBOX_LABEL);
    CHECK(prompts_live_variant_for(PROMPTS_XBOX, XL, PAD_FAMILY_NONE) == PL_VAR_XBOX_LABEL);
    CHECK(prompts_live_variant_for(PROMPTS_PLAYSTATION, N, PAD_FAMILY_DECK) == PL_VAR_PS);
    CHECK(prompts_live_variant_for(PROMPTS_PLAYSTATION, XL, PAD_FAMILY_PLAYSTATION) == PL_VAR_PS_XBOX);
    CHECK(prompts_live_variant_for(PROMPTS_PC, XL, PAD_FAMILY_DECK) == PL_VAR_PC);
    CHECK(prompts_live_variant_for(PROMPTS_NINTENDO, N, PAD_FAMILY_STEAM) == PL_VAR_NINTENDO);
    if (!fails) printf("pad_family_check: all cases pass\n");
    return fails != 0;
}
"""


def function(source, signature):
    pos = source.index(signature)
    return source[pos:source.index('\n}', pos) + 2]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default='clang')
    args = ap.parse_args()
    live = (ROOT / 'runtime' / 'prompts_live.c').read_text(encoding='utf-8')
    code = HARNESS.replace('@VARIANT_FOR@', function(live, 'int prompts_live_variant_for(int style, int layout, int family) {'))
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'pad_family_check.c'
        exe = Path(tmp) / ('pad_family_check.exe' if os.name == 'nt' else 'pad_family_check')
        src.write_text(code, encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu17', '-Wall', '-Werror', '-I', str(ROOT / 'runtime'), str(src), '-o', str(exe)],
                       check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == '__main__':
    raise SystemExit(main())
