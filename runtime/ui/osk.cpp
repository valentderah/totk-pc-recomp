// On-screen keyboard for controllers (osk.h): supports Latin and Cyrillic lowercase layouts, full UTF-8 editing,
// physical keyboard passthrough while open, and live updates to the bound search buffer.
//
// Adapted from SavageWindRecomp's runtime/ui/osk.mm (https://github.com/Revivedx/SavageWindRecomp @
// bf6146c14c37fee8781a601e5a544b93dff6d75e, MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
// Copyright (c) 2026 Peiikai).
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <atomic>

#include "imgui.h"
#include "imgui_internal.h"
#include "ui/osk.h"

extern "C" {
#include "cfg.h"
#include "input.h"
#include "input_map.h"
#include "ui_text.h"
}

static struct {
    bool open;
    bool appearing;
    bool cyrillic;
    bool nav_kbd_off;
    bool confirmed;
    char *buf;
    size_t size;
    char prev[128];
    char text[128];
    char title[128];
} g_osk;

static std::atomic<bool> g_cancel_req{false};

bool osk_is_open(void) { return g_osk.open; }

bool osk_take_confirmed(void) {
    bool v = g_osk.confirmed;
    g_osk.confirmed = false;
    return v;
}

void osk_cancel(void) { g_cancel_req.store(true); }

static const char *osk_pad_short(int pad) {
    if (input_pad_label(PAD_SOUTH) == PAD_LABEL_CROSS) {
        switch (pad) {
        case PAD_SOUTH: return "Cross";
        case PAD_EAST: return "Circle";
        case PAD_START: return "Options";
        default: return "";
        }
    }
    int layout = input_pad_layout();
    if (layout < 0) layout = input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0);
    if (layout == PAD_LAYOUT_NINTENDO) {
        switch (pad) {
        case PAD_SOUTH: return "A";
        case PAD_EAST: return "B";
        case PAD_START: return "+";
        default: return "";
        }
    }
    switch (pad) {
    case PAD_SOUTH: return "A";
    case PAD_EAST: return "B";
    case PAD_START: return "Start";
    default: return "";
    }
}

static size_t encode_utf8(uint32_t cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp >= 0xD800 && cp <= 0xDFFF) return 0;   // reject UTF-16 surrogates
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (cp <= 0x10FFFF) {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        return 4;
    }
    return 0;
}

static void sync_buf(void) {
    if (g_osk.buf && g_osk.size) snprintf(g_osk.buf, g_osk.size, "%s", g_osk.text);
}

static void text_append(const char *utf8) {
    if (!utf8 || !utf8[0]) return;
    size_t max_len = g_osk.size < sizeof g_osk.text ? g_osk.size - 1 : sizeof g_osk.text - 1;
    size_t cur = strlen(g_osk.text);
    size_t add = strlen(utf8);
    if (cur + add > max_len) return;
    memcpy(g_osk.text + cur, utf8, add);
    g_osk.text[cur + add] = 0;
    sync_buf();
}

static bool text_backspace(void) {
    size_t cur = strlen(g_osk.text);
    if (!cur) return false;
    do {
        cur--;
    } while (cur > 0 && ((unsigned char)g_osk.text[cur] & 0xC0) == 0x80);
    g_osk.text[cur] = 0;
    sync_buf();
    return true;
}

static void text_clear(void) {
    g_osk.text[0] = 0;
    sync_buf();
}

void osk_open(char *buf, size_t size, const char *title) {
    if (!buf || size < 2) return;
    g_cancel_req.store(false);
    g_osk.open = true;
    g_osk.appearing = true;
    g_osk.confirmed = false;
    g_osk.cyrillic = !strcmp(menu_text_lang(), "ru");
    g_osk.buf = buf;
    g_osk.size = size;
    snprintf(g_osk.prev, sizeof g_osk.prev, "%s", buf);
    snprintf(g_osk.text, sizeof g_osk.text, "%s", buf);
    snprintf(g_osk.title, sizeof g_osk.title, "%s", title ? title : menu_text(UI_MENU_SEARCH_TITLE));
}

bool osk_input_text(const char *label, const char *hint, char *buf, size_t size, const char *title) {
    ImGuiContext &g = *GImGui;
    bool changed = ImGui::InputTextWithHint(label, hint, buf, size);
    ImGuiID id = ImGui::GetItemID();
    bool by_nav = g.NavActivateId == id || (ImGui::IsItemActivated() && g.ActiveIdSource != ImGuiInputSource_Mouse);
    if (by_nav && g.NavInputSource == ImGuiInputSource_Gamepad && !g_osk.open) {
        if (g.ActiveId == id) ImGui::ClearActiveID();
        osk_open(buf, size, title);
        return false;
    }
    return changed;
}

static void finish(int result) {
    if (result < 0 && g_osk.buf && g_osk.size) snprintf(g_osk.buf, g_osk.size, "%s", g_osk.prev);
    else if (result > 0) g_osk.confirmed = true;
    g_osk.open = false;
    g_osk.appearing = false;
    g_osk.buf = nullptr;
    g_osk.size = 0;
    if (g_osk.nav_kbd_off) {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        g_osk.nav_kbd_off = false;
    }
}

void osk_draw(float scale) {
    bool cancel = g_cancel_req.exchange(false);
    if (!g_osk.open) return;
    if (cancel) {
        if (ImGui::IsPopupOpen("##osk")) ImGui::ClosePopupToLevel(0, false);
        finish(-1);
        return;
    }
    ImGuiIO &io = ImGui::GetIO();
    ImGuiContext &g = *GImGui;
    if (!ImGui::IsPopupOpen("##osk")) {
        ImGui::OpenPopup("##osk");
        g_osk.appearing = true;
        if (io.ConfigFlags & ImGuiConfigFlags_NavEnableKeyboard) {
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
            g_osk.nav_kbd_off = true;
        }
    }
    g.WantTextInputNextFrame = 1;
    ImVec2 center(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * scale, 20 * scale));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.071f, 0.067f, 0.063f, 0.98f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.24f, 0.24f, 0.23f, 0.85f));
    if (!ImGui::BeginPopupModal("##osk", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        finish(-1);
        return;
    }

    // Own B so ImGui nav cancel doesn't drop focus while deleting characters
    ImGuiID own = ImGui::GetID("##oskkeys");
    ImGui::SetKeyOwner(ImGuiKey_GamepadFaceRight, own);

    int r = 0;
    for (ImWchar c : io.InputQueueCharacters) {
        if (c >= 0x20 && c != 0x7F) {
            char u[5] = {};
            size_t n = encode_utf8((uint32_t)c, u);
            if (n) {
                u[n] = 0;
                text_append(u);
            }
        }
    }
    io.InputQueueCharacters.resize(0);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) text_backspace();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) r = 1;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) r = -1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) r = 1;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, ImGuiInputFlags_Repeat, own)) {
        ImGuiKeyData *kd = ImGui::GetKeyData(ImGuiKey_GamepadFaceRight);
        if (!text_backspace() && kd && kd->DownDuration == 0.0f) r = -1;
    }

    ImGui::TextColored(ImVec4(0.86f, 0.72f, 0.42f, 1.0f), "%s", g_osk.title);
    ImGui::Spacing();

    static const char *const kLatin[4][10] = {
        {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"},
        {"a", "s", "d", "f", "g", "h", "j", "k", "l", "-"},
        {"z", "x", "c", "v", "b", "n", "m", ".", "_", "/"},
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"},
    };
    static const char *const kCyrillic[4][12] = {
        {"й", "ц", "у", "к", "е", "н", "г", "ш", "щ", "з", "х", "ъ"},
        {"ф", "ы", "в", "а", "п", "р", "о", "л", "д", "ж", "э", "-"},
        {"я", "ч", "с", "м", "и", "т", "ь", "б", "ю", "ё", ".", "_"},
        {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "/", ":"},
    };

    const int cols = g_osk.cyrillic ? 12 : 10;
    const float kw = floorf(56 * scale);
    const float kh = floorf(52 * scale);
    const float gap = floorf(6 * scale);
    const float grid_w = cols * kw + (cols - 1) * gap;

    // Preview box
    ImVec2 pp = ImGui::GetCursorScreenPos();
    float ph = floorf(ImGui::GetFontSize() * 1.85f);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pp, ImVec2(pp.x + grid_w, pp.y + ph), IM_COL32(12, 12, 11, 220), 8 * scale);
    dl->AddRect(pp, ImVec2(pp.x + grid_w, pp.y + ph), IM_COL32(255, 255, 255, 36), 8 * scale, 0, 1.0f);
    char shown[132];
    snprintf(shown, sizeof shown, "%s_", g_osk.text);
    ImVec4 clip(pp.x + 12 * scale, pp.y, pp.x + grid_w - 12 * scale, pp.y + ph);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                ImVec2(pp.x + 14 * scale, pp.y + (ph - ImGui::GetFontSize()) * 0.5f),
                IM_COL32(250, 245, 230, 255), shown, nullptr, 0, &clip);
    ImGui::Dummy(ImVec2(grid_w, ph + 8 * scale));

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < cols; col++) {
            if (col > 0) ImGui::SameLine();
            const char *ch = g_osk.cyrillic ? kCyrillic[row][col] : kLatin[row][col];
            if (g_osk.appearing && row == 0 && col == 0) {
                ImGui::SetKeyboardFocusHere();
                ImGui::SetNavCursorVisible(true);
            }
            if (ImGui::Button(ch, ImVec2(kw, kh))) text_append(ch);
        }
    }

    ImGui::Dummy(ImVec2(0, 4 * scale));
    // Bottom action bar matching grid_w
    const char *lbl_lang = g_osk.cyrillic ? "EN" : "РУ";
    const char *lbl_space = menu_text(UI_MENU_OSK_SPACE);
    const char *lbl_del = menu_text(UI_MENU_OSK_DELETE);
    const char *lbl_clr = menu_text(UI_MENU_OSK_CLEAR);
    const char *lbl_cancel = menu_text(UI_MENU_OSK_CANCEL);
    const char *lbl_ok = menu_text(UI_MENU_OSK_OK);
    const float bar_avail = grid_w - 5 * gap;
    const float w_lang = floorf(bar_avail * 0.11f);
    const float w_space = floorf(bar_avail * 0.25f);
    const float w_del = floorf(bar_avail * 0.17f);
    const float w_clr = floorf(bar_avail * 0.16f);
    const float w_cancel = floorf(bar_avail * 0.16f);
    const float w_ok = bar_avail - (w_lang + w_space + w_del + w_clr + w_cancel);
    if (ImGui::Button(lbl_lang, ImVec2(w_lang, kh))) g_osk.cyrillic = !g_osk.cyrillic;
    ImGui::SameLine();
    if (ImGui::Button(lbl_space, ImVec2(w_space, kh))) {
        if (g_osk.text[0]) text_append(" ");
    }
    ImGui::SameLine();
    if (ImGui::Button(lbl_del, ImVec2(w_del, kh))) text_backspace();
    ImGui::SameLine();
    if (ImGui::Button(lbl_clr, ImVec2(w_clr, kh))) text_clear();
    ImGui::SameLine();
    if (ImGui::Button(lbl_cancel, ImVec2(w_cancel, kh))) r = -1;
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.20f, 0.19f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.26f, 0.25f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.31f, 0.31f, 0.29f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.86f, 0.72f, 0.42f, 0.75f));
    if (ImGui::Button(lbl_ok, ImVec2(w_ok, kh))) r = 1;
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();

    ImGui::Spacing();
    ImGui::TextDisabled(menu_text(UI_MENU_OSK_HINT), osk_pad_short(PAD_SOUTH), osk_pad_short(PAD_EAST),
                        osk_pad_short(PAD_START));

    g_osk.appearing = false;
    if (r) {
        ImGui::CloseCurrentPopup();
        finish(r);
    }
    ImGui::EndPopup();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
}
