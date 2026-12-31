// The Win32 window's input seams: gfx_window_win.c's window procedure calls these first. Windows only.
#pragma once
#include <windows.h>

HWND gfx_window_handle(void);   // gfx_window_win.c; NULL before gfx_window_start
void input_config_window(HWND w);   // focused settings window for key remapping, NULL on focus loss
HWND input_config_window_get(void);
int input_window_msg(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res);
// Translates a Win32 key message (WM_KEYDOWN / WM_SYSKEYDOWN) to a KEY_* id (KEY_NONE if unmapped).
int ikb_key_from_vk(unsigned vk, uintptr_t lparam);
// The menu's Win32 adapter (ui/menu_win.cpp), called next: configured menu/overlay keys open or close the menu;
// while it is open, keys, mouse and focus go to it. Returns 1 with *res set when the message is fully handled.
int menu_window_msg(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT *res);
