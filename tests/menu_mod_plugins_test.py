"""Compile the Mods row description with short catalog strings and synthetic plugin results."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = r"""
#include <stdio.h>
#include <string.h>
#include "mods.h"
#include "ui_text.h"

const char *menu_text(UiTextId id) {
    switch (id) {
    case UI_MENU_MODS_PLUGIN_ON: return "hooks %d";
    case UI_MENU_MODS_PLUGIN_OFF: return "off: %s";
    case UI_MENU_MODS_PLUGIN_REFUSED: return "refused %s: %s";
    case UI_MENU_MODS_PLUGIN_STAYS_OFF: return "whole mod off";
    case UI_MENU_MODS_SUBSDK: return "generic";
    case UI_MENU_MODS_CODE_SKIPPED: return "skipped %s";
    default: return "";
    }
}

int check(const ModInfo *m, const char *expected) {
    const bool filtering = false;
    char desc[4096], over[] = "", other[] = "", cheat[] = "";
"""
CASES = r"""
    if (!strcmp(desc, expected)) return 0;
    fprintf(stderr, "Expected:%s\nGot:%s\n", expected, desc);
    return 1;
}

int main() {
    ModInfo m = {};
    m.nplugins = m.nsets = 1;
    m.plugin_hooks = 2;
    int failures = check(&m, "\n\nhooks 2");
    m.without_code = 1;
    strcpy(m.code, "subsdk9");
    strcpy(m.plugin_file, "subsdk9");
    strcpy(m.plugin_note, "unsupported call");
    failures += check(&m, "\n\nhooks 2\n\nrefused subsdk9: unsupported call\n\nskipped subsdk9");
    strcpy(m.plugin_off, "start changed");
    failures += check(&m, "\n\noff: start changed\n\nrefused subsdk9: unsupported call\n\nskipped subsdk9");
    m.plugin_off[0] = 0;
    m.without_code = 0;
    m.problem = MOD_PLUGIN;
    failures += check(&m, "\n\nrefused subsdk9: unsupported call whole mod off");
    m.plugin_file[0] = m.plugin_note[0] = 0;
    failures += check(&m, "\n\ngeneric");
    m.without_code = 1;
    m.problem = MOD_OK;
    failures += check(&m, "\n\nhooks 2\n\nskipped subsdk9");
    return failures;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="clang++", help="C++ compiler")
    args = parser.parse_args()
    menu = (ROOT / "runtime/ui/tab_mods.cpp").read_text(encoding="utf-8")
    start = menu.index("        char code[")
    end = menu.index("        const char *note = m->enabled", start)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "row.cpp"
        exe = path.with_suffix(".exe" if os.name == "nt" else "")
        path.write_text(STUBS + menu[start:end] + CASES, encoding="utf-8")
        subprocess.run([args.cc, "-std=c++17", "-I", str(ROOT / "runtime"), str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("Mods row plugin descriptions passed")


if __name__ == "__main__":
    main()
