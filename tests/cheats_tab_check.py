"""The Cheats tab's rows (runtime/ui/cheats_tab.cpp), without game files.

Compiled into a harness with stubs for the cheat list and the option rows: which cheats become one < value > row, what
it shows, and that stepping it leaves at most one of its cheats on. Cheats not named for it keep a switch each.

Run with .venv: python tests/cheats_tab_check.py [--cc <clang.exe>]
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "imgui.h"
#include "ui/option_rows.h"
extern "C" {
#include "cheats.h"
bool tab_cheats(float scale);
}

static CheatInfo g_list[16];
static int g_on[16], g_n, g_row, g_act, g_step, g_failed;
static char g_drawn[1024];

static void draw(const char *fmt, ...) {
    size_t n = strlen(g_drawn);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_drawn + n, sizeof g_drawn - n, fmt, ap);
    va_end(ap);
}

extern "C" {
int cheats_count(void) { return g_n; }
int cheats_rebuild_pending(void) { return 0; }
const CheatInfo *cheats_info(int i) { return i >= 0 && i < g_n ? &g_list[i] : NULL; }
int cheats_on(int i) { return g_on[i]; }
void cheats_set(int i, int on) { g_on[i] = on; }
const char *cheats_file(void) { return "id.txt"; }
const char *cheats_buttons(uint32_t, char *buf, int n) { snprintf(buf, n, "A"); return buf; }
const char *menu_text(UiTextId id) { return id == UI_MENU_OFF ? "Off" : id == UI_MENU_CHEATS_MOD ? "%s %d" : "text"; }
}
void opt_begin(const char *, float) {}
void opt_end(void) {}
void opt_save_soon(void) {}
void opt_disable_next(UiTextId) {}
void opt_group_text(const char *) {}
bool opt_button(const char *, UiTextId, UiTextId, const char *) { return false; }
void opt_text_str(const char *text, bool) { draw("%s|", text); }
bool opt_toggle_text(const char *, const char *label, const char *, bool on, const char *) {
    draw("%s=%d|", label, on);
    return g_row++ == g_act && g_step;
}
int opt_text_row(const char *, const char *label, const char *value, const char *, const char *, bool, bool arrows) {
    draw(arrows ? "%s<%s>|" : "%s %s|", label, value);
    return g_row++ == g_act ? g_step : 0;
}

static void add(const char *name, CheatKind kind, int on = 0, const char *mod = "Mod") {
    CheatInfo *c = &g_list[g_n];
    c->name = name, c->mod = mod, c->note = "", c->kind = kind;
    snprintf(c->key, sizeof c->key, "K%d", g_n);
    g_on[g_n++] = on;
}

// One frame in which row act got step (2: A or a click, -1 / +1: left / right), then one that shows the result.
static void expect(int line, int act, int step, const char *want) {
    for (int k = 0; k < 2; k++) {
        g_act = act, g_step = k ? 0 : step, g_row = 0, g_drawn[0] = 0;
        tab_cheats(1);
    }
    if (strcmp(g_drawn, want)) g_failed++, printf("line %d: drawn %s\n         want  %s\n", line, g_drawn, want);
}
#define EXPECT(act, step, want) expect(__LINE__, act, step, want)

int main(void) {
    add("Run Speed", CHEAT_HEADING);
    add("Run Speed (2x)", CHEAT_CODE);
    add("Run Speed (3x)", CHEAT_KEY);
    add("Run Speedy (4x)", CHEAT_CODE, 1);
    EXPECT(0, 0, "Run Speed<Off>|Run Speedy (4x)=1|");
    EXPECT(0, -1, "Run Speed<Off>|Run Speedy (4x)=1|");   // left and right stop at the ends
    EXPECT(0, 1, "Run Speed<2x>|Run Speedy (4x)=1|");
    EXPECT(0, 1, "Run Speed<3x>|Run Speedy (4x)=1|");
    g_failed += g_on[1] || !g_on[2];
    EXPECT(0, 1, "Run Speed<3x>|Run Speedy (4x)=1|");
    EXPECT(0, 2, "Run Speed<Off>|Run Speedy (4x)=1|");   // A goes round
    g_failed += g_on[1] || g_on[2];
    g_on[1] = g_on[2] = 1;   // both on from before they were a group: the first code cheat acts
    EXPECT(0, 0, "Run Speed<2x>|Run Speedy (4x)=1|");
    EXPECT(0, 1, "Run Speed<3x>|Run Speedy (4x)=1|");
    g_failed += g_on[1] || !g_on[2];
    g_list[1].kind = CHEAT_REBUILD;   // one cannot be switched: a row each, with the reason
    EXPECT(0, 0, "Run Speed|Run Speed (2x)=0|Run Speed (3x)=1|Run Speedy (4x)=1|");

    g_n = 0;   // a Breeze folder, its closing line not drawn; data cheats: the last one on acts
    add("Weather", CHEAT_HEADING);
    add("Weather: Rain", CHEAT_DATA, 1);
    add("Weather: Snow", CHEAT_DATA, 1);
    add("Weather", CHEAT_HEADING);
    add("Misc", CHEAT_HEADING);
    EXPECT(0, 0, "Weather<Snow>|Misc|");

    g_n = 0;
    add("Glider", CHEAT_HEADING);
    add("Glider (2x) (hold A)", CHEAT_DATA, 1);
    add("Glider (3x) (hold A)", CHEAT_DATA);
    EXPECT(0, 0, "Glider<(2x) (hold A)>|");

    g_n = 0;   // not groups: another heading, one cheat alone, the next mod's cheat
    add("Damage - only one", CHEAT_HEADING);
    add("Damage (2x)", CHEAT_CODE);
    add("Damage (4x)", CHEAT_CODE);
    add("Bow", CHEAT_HEADING);
    add("Bow (3 arrows)", CHEAT_CODE);
    add("Bow (5 arrows)", CHEAT_CODE, 0, "Other");
    EXPECT(0, 1, "Damage - only one|Damage (2x)=1|Damage (4x)=0|Bow|Bow (3 arrows)=0|Bow (5 arrows)=0|");

    if (!g_failed) puts("cheats_tab_check: runtime/ui/cheats_tab.cpp ok");
    return g_failed != 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        src, exe = Path(d) / 'check.cpp', Path(d) / ('check.exe' if os.name == 'nt' else 'check')
        src.write_text(HARNESS, encoding='utf-8')
        subprocess.run([args.cc, '-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-Wno-format-security',
                        '-Wno-missing-field-initializers', '-fno-exceptions', '-fno-rtti',
                        '-I', str(ROOT / 'runtime'), '-I', str(ROOT / 'runtime' / 'third_party' / 'imgui'),
                        str(src), str(ROOT / 'runtime' / 'ui' / 'cheats_tab.cpp'), '-o', str(exe)], check=True)
        sys.exit(subprocess.run([str(exe)]).returncode)


if __name__ == '__main__':
    main()
