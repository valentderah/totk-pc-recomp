// The Win32 back end of the keyboard and the mouse (input_wsys.h; input.c merges them with the gamepad): Win32 virtual
// keys to the key ids of input_map.h, the mouse camera's raw motion (raw input, WM_INPUT) and the cursor capture.
// Keys and their map: docs/controls.md.
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_win.h"
#include "input_map.h"
#include "input_wsys.h"
#include "gameplay_tweaks.h"
#include "nvn_api.h"
#include "ui/menu.h"
#include "vk.h"

// Win32 virtual key of a key id (the one place that knows them), 0 for an id without a key.
static int key_vk(int key) {
    if (key >= KEY_A && key <= KEY_Z) return 'A' + (key - KEY_A);
    if (key >= KEY_0 && key <= KEY_9) return '0' + (key - KEY_0);
    if (key >= KEY_NUM0 && key <= KEY_NUM9) return VK_NUMPAD0 + (key - KEY_NUM0);
    switch (key) {
    case KEY_SPACE: return VK_SPACE;
    case KEY_TAB: return VK_TAB;
    case KEY_LSHIFT: return VK_LSHIFT;
    case KEY_LCTRL: return VK_LCONTROL;
    case KEY_UP: return VK_UP;
    case KEY_DOWN: return VK_DOWN;
    case KEY_LEFT: return VK_LEFT;
    case KEY_RIGHT: return VK_RIGHT;
    case KEY_MOUSE_L: return VK_LBUTTON;
    case KEY_MOUSE_R: return VK_RBUTTON;
    case KEY_MOUSE_M: return VK_MBUTTON;
    case KEY_MOUSE_X1: return VK_XBUTTON1;
    case KEY_MOUSE_X2: return VK_XBUTTON2;
    case KEY_ENTER: return VK_RETURN;
    case KEY_BACKSPACE: return VK_BACK;
    case KEY_RSHIFT: return VK_RSHIFT;
    case KEY_RCTRL: return VK_RCONTROL;
    case KEY_LALT: return VK_LMENU;
    case KEY_CAPSLOCK: return VK_CAPITAL;
    case KEY_INSERT: return VK_INSERT;
    case KEY_DELETE: return VK_DELETE;
    case KEY_HOME: return VK_HOME;
    case KEY_END: return VK_END;
    case KEY_PAGEUP: return VK_PRIOR;
    case KEY_PAGEDOWN: return VK_NEXT;
    case KEY_F2: return VK_F2;
    case KEY_F3: return VK_F3;
    case KEY_F4: return VK_F4;
    case KEY_F5: return VK_F5;
    case KEY_F6: return VK_F6;
    case KEY_F7: return VK_F7;
    case KEY_F9: return VK_F9;
    case KEY_F12: return VK_F12;
    case KEY_NUM_ADD: return VK_ADD;
    case KEY_NUM_SUB: return VK_SUBTRACT;
    case KEY_NUM_MUL: return VK_MULTIPLY;
    case KEY_NUM_DIV: return VK_DIVIDE;
    case KEY_NUM_DECIMAL: return VK_DECIMAL;
    case KEY_MINUS: return VK_OEM_MINUS;
    case KEY_EQUALS: return VK_OEM_PLUS;
    case KEY_LBRACKET: return VK_OEM_4;
    case KEY_RBRACKET: return VK_OEM_6;
    case KEY_SEMICOLON: return VK_OEM_1;
    case KEY_APOSTROPHE: return VK_OEM_7;
    case KEY_COMMA: return VK_OEM_COMMA;
    case KEY_PERIOD: return VK_OEM_PERIOD;
    case KEY_SLASH: return VK_OEM_2;
    case KEY_BACKSLASH: return VK_OEM_5;
    case KEY_GRAVE: return VK_OEM_3;
    case KEY_F1: return VK_F1;
    case KEY_F10: return VK_F10;
    case KEY_ESCAPE: return VK_ESCAPE;
    }
    return 0;
}

int ikb_key_from_vk(unsigned vk, uintptr_t lparam) {
    if (vk == VK_SHIFT) {
        UINT ex = MapVirtualKeyW((UINT)((lparam >> 16) & 0xff), MAPVK_VSC_TO_VK_EX);
        return ex == VK_RSHIFT ? KEY_RSHIFT : KEY_LSHIFT;
    }
    if (vk == VK_CONTROL) return (lparam & (1u << 24)) ? KEY_RCTRL : KEY_LCTRL;
    if (vk == VK_MENU) return (lparam & (1u << 24)) ? KEY_NONE : KEY_LALT;
    for (int k = KEY_A; k < KEY_COUNT; k++) {
        if (k >= KEY_MOUSE_L && k <= KEY_MOUSE_X2) continue;
        if ((unsigned)key_vk(k) == vk) return k;
    }
    return KEY_NONE;
}

uint32_t input_key_char(int key) {
    if (key < KEY_MINUS || key > KEY_GRAVE) return 0;
    return MapVirtualKeyW((UINT)key_vk(key), MAPVK_VK_TO_CHAR) & 0x7fffffffu;   // the top bit marks a dead key
}

// ---- mouse camera: raw motion accumulated by the window thread, one stick sample per presented frame
static volatile LONG mouse_dx, mouse_dy;   // raw counts since the last frame sample
static volatile LONG mouse_travel;          // raw counts moved in total, captured or not (ikb_mouse_travel)
static volatile LONG mouse_wheel;           // wheel turned while captured or over the window, in WHEEL_DELTA units
                                           // (ikb_wheel_take)
static volatile LONG cur_captured;         // cursor hidden and confined to the client area
static volatile LONG capture_generation;   // a capture transition the input poll must see even after focus returns
static volatile LONG cur_active;           // WM_ACTIVATEAPP: the window's application is active
// Bits: CUR_REL, Esc or activation by a click on the title bar or border: until a client click; CUR_ESC, set with CUR_REL
// by Esc (not when it was already set): closing the menu gives the capture back. One word, changed by one CAS.
enum { CUR_REL = 1, CUR_ESC = 2 };
static volatile LONG cur_rel;
static void cur_rel_update(LONG (*f)(LONG)) {
    LONG o, n;
    do { o = cur_rel; n = f(o); } while (n != o && InterlockedCompareExchange(&cur_rel, n, o) != o);
}
static LONG rel_esc(LONG o) { return o & CUR_REL ? o : CUR_REL | CUR_ESC; }
static LONG rel_title(LONG o) { (void)o; return CUR_REL; }
static LONG rel_clear(LONG o) { (void)o; return 0; }
static LONG rel_menu_closed(LONG o) { return o & CUR_ESC ? 0 : o; }
static volatile LONG cur_suspend;          // F11 or a modal size or move loop under way
static SRWLOCK cur_lock = SRWLOCK_INIT;    // serialises cursor_update (window thread, input_block callers)
// Hide the cursor and confine it to the client area while the window is focused, not suspended, not behind a text entry
// or the menu, and the mouse camera is on; release it otherwise. Safe from any thread.
static void cursor_update(HWND h) {
    AcquireSRWLockExclusive(&cur_lock);
    int want = h && cur_active && !(cur_rel & CUR_REL) && !cur_suspend && input_cursor_allowed() &&
               GetForegroundWindow() == h && !IsIconic(h);
    RECT r;
    POINT tl = {0, 0};
    int clipped = 0;
    if (want && GetClientRect(h, &r) && ClientToScreen(h, &tl)) {
        RECT clip = {tl.x, tl.y, tl.x + r.right, tl.y + r.bottom};
        clipped = ClipCursor(&clip);
    }
    if (clipped) {
        if (!cur_captured) {
            InterlockedExchange(&mouse_dx, 0);
            InterlockedExchange(&mouse_dy, 0);
            InterlockedIncrement(&capture_generation);
        }
        InterlockedExchange(&cur_captured, 1);
    } else {
        if (cur_captured) ClipCursor(NULL);
        InterlockedExchange(&cur_captured, 0);
    }
    if (!cur_captured) gameplay_tweaks_reset();
    ReleaseSRWLockExclusive(&cur_lock);
}

// The pointer shown over the client area while the cursor is not captured (cursor_art.c), 32 pixels at 96 DPI and
// larger with the window's DPI; made again when the DPI changes. Window thread. NULL when Windows refuses it: the
// window class's arrow stays.
static HCURSOR art_cursor(HWND h) {
    static HCURSOR cur;
    static UINT made_dpi;
    UINT dpi = GetDpiForWindow(h);
    if (!dpi) dpi = USER_DEFAULT_SCREEN_DPI;
    if (cur && dpi == made_dpi) return cur;
    int size = MulDiv(32, (int)dpi, USER_DEFAULT_SCREEN_DPI), hot;
    size = size < 32 ? 32 : size > 128 ? 128 : size;
    BITMAPV5HEADER bh = {.bV5Size = sizeof bh, .bV5Width = size, .bV5Height = -size, .bV5Planes = 1, .bV5BitCount = 32,
                         .bV5Compression = BI_BITFIELDS, .bV5RedMask = 0xff0000, .bV5GreenMask = 0xff00,
                         .bV5BlueMask = 0xff, .bV5AlphaMask = 0xff000000u};
    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bh, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, NULL);
    HCURSOR made = NULL;
    if (color && mask && bits) {
        cursor_art(bits, size, &hot);
        ICONINFO ii = {.fIcon = FALSE, .xHotspot = (DWORD)hot, .yHotspot = (DWORD)hot, .hbmMask = mask,
                       .hbmColor = color};
        made = (HCURSOR)CreateIconIndirect(&ii);
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    if (!made) return cur;   // the old size, or NULL
    cur = made, made_dpi = dpi;   // the old one may still be on screen: kept (a DPI change is rare)
    return cur;
}

int input_cursor_released(void) { return (cur_rel & CUR_REL) != 0; }

void input_cursor_suspend(int on) {
    InterlockedExchange(&cur_suspend, on != 0);
    cursor_update(gfx_window_handle());
}

// Window procedure hook (gfx_window_win.c calls it first). Returns 1 with *res set when the message is fully handled.
int input_window_msg(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res) {
    switch (m) {
    case WM_CREATE: {
        RAWINPUTDEVICE rid = {.usUsagePage = 1, .usUsage = 2, .dwFlags = 0, .hwndTarget = h};   // generic mouse
        if (!RegisterRawInputDevices(&rid, 1, sizeof rid)) rt_log("input: raw mouse registration failed (%lu)", GetLastError());
        break;
    }
    case WM_INPUT: {
        RAWINPUT ri;
        UINT sz = sizeof ri;
        // With a buffer given, GetRawInputData returns the bytes it copied ((UINT)-1 on failure) and leaves sz alone.
        UINT got = GetRawInputData((HRAWINPUT)l, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER));
        if (got == (UINT)-1 || got < offsetof(RAWINPUT, data.mouse) + sizeof ri.data.mouse ||
            ri.header.dwType != RIM_TYPEMOUSE)
            break;   // DefWindowProc must see WM_INPUT for cleanup
        if (!(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            LONG x = ri.data.mouse.lLastX, y = ri.data.mouse.lLastY;
            InterlockedAdd(&mouse_travel, (x < 0 ? -x : x) + (y < 0 ? -y : y));
            if (cur_captured) {
                InterlockedAdd(&mouse_dx, x);
                InterlockedAdd(&mouse_dy, y);
            }
        }
        // The wheel comes in the same message (usButtonData, signed, + away from the player). It counts while the
        // cursor is captured, or released over the client area: a game menu with the pointer (menu_cursor.c) takes it
        // as steps of its focus. input.c drops the notches where nothing takes them.
        float px, py;
        if ((ri.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) && (cur_captured || ikb_pointer(&px, &py)))
            InterlockedAdd(&mouse_wheel, (SHORT)ri.data.mouse.usButtonData);
        break;   // DefWindowProc must see WM_INPUT for cleanup
    }
    case WM_MOUSEWHEEL:
        if (input_gameplay_active())
            gameplay_tweaks_wheel(-(double)(short)HIWORD(w) / WHEEL_DELTA,
                                  ikb_down(KEY_C), ikb_down(KEY_MOUSE_R));
        break;
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            // pointer_image = 1: the pointer of cursor_art.c in place of the window class's arrow (0, the default:
            // the arrow, left to DefWindowProc)
            HCURSOR c = cur_captured || !cfg_bool("TOTK_POINTER_IMAGE") ? NULL : art_cursor(h);
            if (cur_captured || c) { SetCursor(c); *res = TRUE; return 1; }
        }
        break;
    case WM_SYSCOMMAND:   // Alt pressed alone would enter the window menu loop, which stalls the game: Alt is a game key
        if ((w & 0xFFF0) == SC_KEYMENU && l == 0) { *res = 0; return 1; }
        break;
    case WM_KEYDOWN:   // Esc releases the cursor and opens the menu (menu_window_msg) when menu_esc is on
        if (w == VK_ESCAPE && cfg_bool("TOTK_MENU_ESC") && !(cur_rel & CUR_REL)) {
            cur_rel_update(rel_esc);
            cursor_update(h);
        }
        break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:   // client area only; poll_merged drops the click
        if (cur_rel & CUR_REL) { cur_rel_update(rel_clear); cursor_update(h); }
        break;
    case WM_MOUSEACTIVATE:   // sent before WM_ACTIVATEAPP: a title bar or border click must not capture
        if (LOWORD(l) != HTCLIENT) cur_rel_update(rel_title);
        break;
    case WM_ACTIVATEAPP:
        if (!w) cur_rel_update(rel_clear);   // Alt+Tab back in captures again
        InterlockedExchange(&cur_active, w != 0);
        cursor_update(h);
        break;
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_SIZE: case WM_MOVE:
        cursor_update(h);
        break;
    case WM_ENTERSIZEMOVE:
        input_cursor_suspend(1);
        break;
    case WM_EXITSIZEMOVE:
        input_cursor_suspend(0);
        break;
    case WM_CLOSE:
        InterlockedExchange(&cur_active, 0);
        cursor_update(h);
        break;
    }
    return 0;
}

static int key_down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

int input_flight_key(void) {
    HWND w = gfx_window_handle();
    return w && w == GetForegroundWindow() && key_down(VK_F8);
}

// ---- input_wsys.h
static HWND config_window;

void input_config_window(HWND w) { __atomic_store_n(&config_window, w, __ATOMIC_RELEASE); }

HWND input_config_window_get(void) { return __atomic_load_n(&config_window, __ATOMIC_ACQUIRE); }

int ikb_foreground(void) {
    HWND w = gfx_window_handle();
    if (!w) w = __atomic_load_n(&config_window, __ATOMIC_ACQUIRE);
    return w && w == GetForegroundWindow();
}

// Windows of our own do not count: the text entry (swkbd_win.c) takes the focus from the game window and reads the
// gamepad itself. No window in front (while the focus moves) is not another program either.
int ikb_other_program(void) {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid && pid != GetCurrentProcessId();
}

int ikb_down(int key) {
    int vk = key_vk(key);
    return vk && key_down(vk);
}

int ikb_sample(int key, int taps) { (void)taps; return ikb_down(key); }

int ikb_escape(void) { return key_down(VK_ESCAPE); }

int ikb_captured(void) { return __atomic_load_n(&cur_captured, __ATOMIC_ACQUIRE) != 0; }
unsigned ikb_capture_generation(void) { return (unsigned)__atomic_load_n(&capture_generation, __ATOMIC_ACQUIRE); }

int ikb_pointer(float *nx, float *ny) {
    HWND h = gfx_window_handle();
    RECT r;
    POINT p;
    if (!h || GetForegroundWindow() != h || !GetClientRect(h, &r) || r.right < 1 || r.bottom < 1 || !GetCursorPos(&p) ||
        !ScreenToClient(h, &p))
        return 0;
    *nx = (float)p.x / (float)r.right, *ny = (float)p.y / (float)r.bottom;
    return p.x >= 0 && p.y >= 0 && p.x < r.right && p.y < r.bottom;
}

void ikb_pointer_set(float nx, float ny) {
    HWND h = gfx_window_handle();
    RECT r;
    if (!h || GetForegroundWindow() != h || !GetClientRect(h, &r)) return;
    POINT p = {(LONG)(nx * r.right), (LONG)(ny * r.bottom)};
    if (ClientToScreen(h, &p)) SetCursorPos(p.x, p.y);
}

uint32_t ikb_mouse_travel(void) { return (uint32_t)mouse_travel; }

void ikb_mouse_take(int32_t *dx, int32_t *dy) {
    *dx = InterlockedExchange(&mouse_dx, 0);
    *dy = InterlockedExchange(&mouse_dy, 0);
}

int32_t ikb_wheel_take(void) {
    LONG o, n;
    do {
        o = mouse_wheel;
        n = o % WHEEL_DELTA;   // the part of a notch stays for the next call
    } while (InterlockedCompareExchange(&mouse_wheel, n, o) != o);
    return (int32_t)(o / WHEEL_DELTA);
}

void ikb_cursor_update(void) { cursor_update(gfx_window_handle()); }

void ikb_menu_closed(void) { cur_rel_update(rel_menu_closed); }
