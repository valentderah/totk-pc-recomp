"""Compile both F1 size rows against a simulated screen and capture their actual choices."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = r"""
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
using Choices = std::vector<std::string>;
Choices window, game;
int width, height;
const char *current;
const char *cfg_value(const char *) { return current; }
int cfg_display_size(const char *, unsigned out[2]) { return sscanf(current, "%ux%u", &out[0], &out[1]) == 2; }
int gfx_window_monitor_size(int *w, int *h) { *w=width; *h=height; return width>0; }
enum { UI_MENU_WINDOW_SIZE, UI_MENU_WINDOW_SIZE_DESC, UI_MENU_OUTPUT_RES, UI_MENU_OUTPUT_RES_DESC,
       UI_MENU_OUTPUT_RES_PREPARING, UI_MENU_SHAPE_PREPARE_FAILED, UI_MENU_OUTPUT_RES_NO_LAYOUT, UI_MENU_MONITOR_HINT,
       ROMFS_NEED_LAYOUT=1, ROMFS_NEED_SHAPED_PROMPTS=2 };
struct { int missing; } g_folders;
int menu_folders_state(int) { return 0; }
int menu_folders_missing() { return 0; }
const char *menu_text(int) { return ""; }
void menu_folders_retry(const char *, int) {}
void row_startup_monitor() {}
void opt_choice_list(const char *key, int, const char *const *vals, const char *const *labels, int n, int,
                     int=-1, const char * = nullptr) {
    auto &list = !strcmp(key,"TOTK_WINDOW_SIZE") ? window : game;
    list.clear();
    for (int i=0;i<n;i++) {
        assert(labels[i] && *labels[i]);
        assert(std::find(list.begin(),list.end(),vals[i])==list.end());
        list.emplace_back(vals[i]);
    }
}
"""
CASES = r"""
bool has(const Choices &list, const char *value) {
    return std::find(list.begin(),list.end(),value)!=list.end();
}
int main() {
    screen(0,0,"1920x1080");
    const auto presets = game;
    assert(window.size()==7 && has(game,"3840x1600"));
    screen(3840,1600,"1920x1080");
    assert(has(window,"3840x1600") && !has(window,"3200x1800") && game==presets);
    screen(2880,1800,"2880x1800");
    assert(has(window,"2880x1800") && game.back()=="2880x1800" && game.size()==presets.size()+1);
    screen(7680,4320,"4000x2200");
    assert(window.size()==9 && window.back()=="7680x4320" && has(window,"4000x2200"));
    assert(game.back()=="7680x4320");
    screen(1280,800,"4000x2200");
    assert(has(window,"1920x1080") && has(window,"4000x2200") && has(window,"1280x800"));
    assert(!has(window,"7680x4320") && game==presets);
    screen(1440,2560,"1920x1080");
    assert(has(window,"1440x2560") && game==presets);
    screen(5120,1080,"1920x1080");
    assert(has(window,"5120x1080") && game==presets);
    screen(1920,1440,"1920x1080");
    assert(game.back()=="1920x1440");
    screen(6400,1800,"1920x1080");
    assert(game.back()=="6400x1800");
    screen(1365,767,"1920x1080");
    assert(has(window,"1365x767") && game==presets);
    screen(8000,4500,"1920x1080");
    assert(window.size()==7 && game==presets);
    screen(2560,1440,"2560x1440");
    assert(window.size()==5 && game==presets);
    puts("F1 size rows: ultrawide, monitor changes, custom size, duplicates and bounds passed");
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True, help='C++ compiler, e.g. clang++')
    args = parser.parse_args()
    menu = (ROOT / 'runtime/ui/tab_screen.cpp').read_text(encoding='utf-8')
    start = menu.index('static const int kSizes')
    window = menu[start:menu.index('\n}', menu.index('static void row_window_size(', start))+2]
    start = menu.index('static void row_output_res(')
    game = menu[start:menu.index('\n}', start)+2]
    start = menu.index('UI_MENU_FULLSCREEN_DESC);') + len('UI_MENU_FULLSCREEN_DESC);')
    calls = menu[start:menu.index('    static const UiTextId present', start)]
    calls += next(line for line in menu.splitlines() if line.startswith('    row_output_res('))
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'sizes.cpp'
        exe = path.with_suffix('.exe' if os.name == 'nt' else '')
        path.write_text(STUBS + window + '\n' + game +
                        '\nvoid screen(int w,int h,const char *v) { width=w; height=h; current=v;\n' +
                        calls + '\n}\n' + CASES, encoding='utf-8')
        subprocess.run([args.cc, '-std=c++17', str(path), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
