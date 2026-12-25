"""Check mouse routing against the runtime screen cache with simulated guest UI screens."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
STUBS = r"""
#include <stdint.h>
#include <string.h>
#include <stdio.h>
enum { B_L, B_UP, B_LEFT, B_RIGHT, B_DOWN, SM_COUNT, SM_SCREENS, SCR_REQUEST, SCR_STATE, SCR_OPENED };
typedef struct { uint64_t screen; } Focus;
static int cursor = 1, opened, focused, stale;
static uint64_t millis = 100;
enum { WHEEL_NONE, WHEEL_MAP, WHEEL_CAMERA, WHEEL_MENU, WHEEL_STRIP };
static int32_t script_wheel, state, g_kbm_last;
#define ikb_wheel_take() 0
#define menu_is_open() 0
#define rec_wheel(v) ((void)0)
#define menu_cursor_strip() stale
#define menu_cursor_menu() 0
#define menu_cursor_camera() 0
#define menu_cursor_map() 0
#define gameplay_tweaks_map_zoom() 0
#define gameplay_tweaks_strip_wheel(b) 0
#define wheel_stick(v, where) ((where) == WHEEL_STRIP ? (v) : 0)
#define pick(x, y, a, b) (*(x) = (a), *(y) = (b))
static volatile uint64_t wheel_scr, strip_scr;
static int enabled(void) { return cursor; }
static Focus focus_now(void) { return (Focus){focused}; }
static uint64_t screen_mgr(void) { return 100; }
static uint64_t plat_now_ms(void) { return millis; }
static int rd32(uint64_t p) { return 2; }
static uint64_t rd64(uint64_t p) { return p == 100 + SM_SCREENS ? 200 : p == 200 ? 1000 : 2000; }
static int rd8(uint64_t p) { return p == opened + SCR_STATE ? SCR_OPENED : 0; }
static int game_object(uint64_t p, int n) { return p == 1000 || p == 2000; }
static int ok_at(uint64_t p, int n) { return p == 200 && n == 16; }
static void layout_name(uint64_t p, char *s, int n) {
    snprintf(s, n, "%s", p == 1000 ? "ShortCutMainItem_00" : "ShortCut_00");
}
"""
MAIN = r"""
int main(void) {
    int failures = 0;
    for (int mode = 0; mode < 4; ++mode) {
        cursor = mode != 0;
        opened = mode < 2 ? 0 : mode == 2 ? 1000 : 2000;
        for (int source = 0; source < 3; ++source) {
            focused = source == 2 ? opened : 0;
            for (unsigned b = 0; b < 16; ++b) {
                millis += 25;
                if (!source) wheel_scr = strip_scr = 0;
                int d = b & 2 ? 2 : b & 4 ? 3 : b & 8 ? 4 : 0;
                int expect = !cursor ? (b & 1 ? 1 : d) : opened == 1000 ? b & 1 : opened == 2000 ? d : 0;
                int kind = -2;
                int got = mouse_shortcut(b, &kind);
                if (got != expect) {
                    if (failures++ < 4) printf("screen=%d buttons=%u got %d expected %d\n", opened, b, got, expect);
                }
                if (menu_cursor_shortcut() != (!cursor ? -1 : !!opened)) return 2;
            }
        }
    }
    // Switch between cached screens with both keys down inside a single 20 ms scan interval.
    focused = 0;
    wheel_scr = 1000;
    strip_scr = 2000;
    int screens[] = {2000, 1000, 0, 2000};
    int expected[] = {2, 1, 0, 2};
    for (int i = 0; i < 4; i++) {
        opened = screens[i];
        stale = !i || i == 2;
        millis++;
        uint64_t buttons = 3;
        int kind = -2;
        if (mouse_shortcut(buttons, &kind) != expected[i]) failures++;
        opened = opened == 2000 ? 1000 : 2000;   // guest changes the screen before scroll routing
        if (scroll_strip(buttons, &kind) != (screens[i] == 2000)) failures++;
        if (scroll_strip(0, &kind) != stale) failures++;
    }
    printf("%d failures in 192 cases and four transitions\n", failures);
    return !!failures;
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()

    def read(name):
        return (ROOT / 'runtime' / name).read_text(encoding='utf-8')

    def function(source, name):
        start = source.index(name)
        return source[start:source.index('\n}', start) + 2]

    cursor, header = read('menu_cursor.c'), read('input.h')
    code = [STUBS, next(line for line in header.splitlines() if line.startswith('enum { SHORTCUT_WHEEL'))]
    for name in ('static int screen_listed(', 'static int screen_cached_open(', 'static int scan_shortcut_screens(',
                 'int menu_cursor_shortcut_kind(', 'int menu_cursor_shortcut('):
        code.append(function(cursor, name))
    code.extend([function(read('input.c'), 'static int mouse_shortcut('),
                 function(read('input.c'), 'static int scroll_strip('), MAIN])
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / 'route.c'
        path.write_text('\n'.join(code), encoding='utf-8')
        exe = path.with_suffix('.exe')
        subprocess.run([args.cc, '-std=c11', str(path), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
