"""Exercise the menu's colour profile cycle without the game or a window."""
import argparse
from pathlib import Path
import subprocess
import tempfile

HARNESS = r'''
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>

enum UiTextId { UI_MENU_COLOR_DEFAULT, UI_MENU_COLOR_VIVID, UI_MENU_COLOR_CLARITY, UI_MENU_COLOR_CUSTOM };
std::map<std::string, const char *> config;
std::deque<std::string> values;
int toast = -1, saves = 0;
const char *blocked = "";
const char *cfg_value(const char *key) { return config.at(key); }
double cfg_double(const char *key) { return strtod(cfg_value(key), nullptr); }
void cfg_set(const char *key, const char *value) {
    values.emplace_back(value);
    config[key] = values.back().c_str();
}
void cfg_save() { saves++; }
void opt_save_soon() { saves++; }
bool cfg_from_env(const char *key) { return !strcmp(key, blocked); }
void menu_toast(int id, int ms) { assert(ms > 0); toast = id; }

PROFILE_CODE

void check(int id, const char *b, const char *c, const char *s, const char *g) {
    assert(toast == id && !strcmp(cfg_value("TOTK_COLOR_PRESET"), color_profiles[id]));
    const char *want[] = {b, c, s, g};
    for (int k = 0; k < 4; k++) assert(!strcmp(cfg_value(color_keys[k]), want[k]));
}
void press() { menu_cycle_color(); tab_screen_color_tick(); }
int main() {
    cfg_set("TOTK_COLOR_PRESET", "default");
    const char *initial[] = {"0", "100.0", "100", "1.00"};
    for (int i = 0; i < 4; i++) cfg_set(color_keys[i], initial[i]);
    tab_screen_color_tick();
    assert(!saves);
    press(); check(1, "0", "115", "135", "0.95");
    press(); check(2, "2", "110", "115", "1");
    press(); check(0, "0", "100", "100", "1");
    menu_cycle_color();
    press(); check(2, "2", "110", "115", "1");
    blocked = "TOTK_COLOR_PRESET";
    press();
    blocked = color_keys[3];
    press();
    assert(saves == 4);
    blocked = "";
    press();
    // A hand-edited ini can change the rendered mix without setting the profile name.
    cfg_set(color_keys[0], "-5");
    cfg_set(color_keys[3], "0.9730");
    press(); check(0, "0", "100", "100", "1");
    press(); press(); press();
    check(3, "-5", "100", "100", "0.9730");
    cfg_set(color_keys[1], "121");
    press(); press(); press(); press();
    check(3, "-5", "121", "100", "0.9730");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    menu = (Path(__file__).resolve().parents[1] / 'runtime/ui/tab_screen.cpp').read_text(encoding='utf-8')
    code = menu[menu.index('static const UiTextId color_names'):menu.index('static void rows_color(')]
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / 'cycle.exe'
        subprocess.run([args.cc, '--driver-mode=g++', '-std=c++17', '-Wall', '-Wextra', '-Werror',
                        '-x', 'c++', '-', '-o', exe], input=HARNESS.replace('PROFILE_CODE', code),
                       text=True, check=True)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
