// The remapping rows of the Controls tab (binds_page.h): edits a copy of the input tables (input_map.h), writes the TOTK_BIND_* lines that
// give the copy, and input_win.c applies them at its next poll; totk.ini follows a moment later (opt_save_soon). The
// gamepad cells show and change the table of the button layout in use (TOTK_PAD_LAYOUT).
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "imgui.h"
#include "ui/binds_page.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"
#include "ui_text.h"
// host.h pulls in cpu.h, which is C only: the one function needed from it, as declared there.
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

static_assert(UI_BIND_SHAKE - UI_BIND_A == ACTION_COUNT - 1 && B_SHAKE == ACTION_COUNT - 1, "UI_BIND_* follow the actions");
static_assert(UI_BIND_DESC_MINUS - UI_BIND_DESC_A == B_MINUS, "UI_BIND_DESC_* follow the actions");
static_assert(UI_KEY_PAGEDOWN - UI_KEY_SPACE == KEY_PAGEDOWN - KEY_SPACE, "UI_KEY_* follow the key ids");
static_assert(UI_PAD_TOUCHPAD_RIGHT - UI_PAD_SOUTH == PAD_TOUCHPAD_RIGHT - PAD_SOUTH && PAD_TOUCHPAD_RIGHT == PAD_COUNT - 1,
              "UI_PAD_* follow the pad ids");

enum { CAPTURE_SECONDS = 5 };
// The capture window stays this long after the press: the press and its click reach ImGui a frame or two later and must
// land on the window, not on a cell (a new capture), on Continue or as Esc closing the menu.
static const uint64_t kDoneNs = 350000000ull;

static const int kButtons[] = {B_A, B_B, B_X, B_Y, B_L, B_R, B_ZL, B_ZR, B_STICK_L, B_STICK_R, B_PLUS, B_MINUS,
                               B_UP, B_DOWN, B_LEFT, B_RIGHT};
static const int kMove[] = {B_SL_UP, B_SL_DOWN, B_SL_LEFT, B_SL_RIGHT};
static const int kCamera[] = {B_SR_UP, B_SR_DOWN, B_SR_LEFT, B_SR_RIGHT};

// A key setting's row (binds_key_row / binds_keys_row) waits as one of these actions.
enum { ACTION_SETTING = ACTION_COUNT, ACTION_SETTING_LIST = ACTION_COUNT + 1 };
enum { SETTING_KEYS_MAX = 8 };
static struct {
    int action = -1, cell;   // the cell waiting for a press (0, 1 keys, 2 the controller); action -1 none
    bool reset;              // the next capture poll takes what is held as the start
    uint64_t start, done;    // plat_now_ns of the start and of the press, timeout or Esc (0 still waiting)
    const char *setting;     // ACTION_SETTING: the TOTK_ name the key goes to
    UiTextId label;          // and its row's label
} g_cap;
static char g_note[160];     // what the last change took or swapped, after its row's description
static int g_note_action = -1;
static uint64_t g_note_until;

static const char *action_label(int a) {
    return a >= ACTION_SETTING ? menu_text(g_cap.label) : menu_text((UiTextId)(UI_BIND_A + a));
}

static UiTextId action_desc(int a) {
    if (a <= B_MINUS) return (UiTextId)(UI_BIND_DESC_A + a);
    if (a <= B_DOWN) return UI_BIND_DESC_DPAD;
    if (a == B_SHAKE) return UI_BIND_DESC_SHAKE;
    return a <= B_SL_DOWN ? UI_BIND_DESC_MOVE : UI_BIND_DESC_CAMERA;
}

static void utf8(uint32_t c, char *out, size_t n) {
    if (n < 5) { out[0] = 0; return; }
    if (c < 0x80) { out[0] = (char)c; out[1] = 0; }
    else if (c < 0x800) { out[0] = (char)(0xC0 | c >> 6); out[1] = (char)(0x80 | (c & 0x3F)); out[2] = 0; }
    else {
        out[0] = (char)(0xE0 | c >> 12); out[1] = (char)(0x80 | (c >> 6 & 0x3F)); out[2] = (char)(0x80 | (c & 0x3F));
        out[3] = 0;
    }
}

// A key as the player sees it: its catalog name, the numpad format, the character on a punctuation key in the keyboard
// layout in use, else its totk.ini name in capitals (letters, digits, F keys).
static const char *key_label(int k, char *buf, size_t n) {
    if (k == KEY_NONE) return "";
    if (k == KEY_ESCAPE) return "Esc";
    if (k >= KEY_SPACE && k <= KEY_PAGEDOWN) return menu_text((UiTextId)(UI_KEY_SPACE + (k - KEY_SPACE)));
    if (k >= KEY_NUM0 && k <= KEY_NUM_DECIMAL) {
        static const char *const ops[] = {"+", "-", "*", "/", "."};
        char d[4];
        if (k <= KEY_NUM9) snprintf(d, sizeof d, "%d", k - KEY_NUM0);
        else snprintf(d, sizeof d, "%s", ops[k - KEY_NUM_ADD]);
        snprintf(buf, n, menu_text(UI_KEY_NUM_FMT), d);
        return buf;
    }
    if (uint32_t c = input_key_char(k)) {
        utf8(c, buf, n);
        return buf;
    }
    snprintf(buf, n, "%s", input_key_name(k));
    for (char *p = buf; *p; p++)
        if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    return buf;
}

// A gamepad button: the label the open pad has on a face button, else its place on the pad. A PlayStation pad (its
// bottom button labelled Cross, DualSense and DualShock 4 alike) has its shoulder, stick and menu buttons named as
// printed on it, the names the PlayStation prompts draw (tools/button_icons.py playstation_icons: Share for Minus).
static const char *pad_label(int p) {
    if (p == PAD_NONE) return "";
    if (input_pad_label(PAD_SOUTH) == PAD_LABEL_CROSS) {
        switch (p) {
        case PAD_L: return "L1";
        case PAD_R: return "R1";
        case PAD_ZL: return "L2";
        case PAD_ZR: return "R2";
        case PAD_LSTICK: return "L3";
        case PAD_RSTICK: return "R3";
        case PAD_START: return "Options";
        case PAD_BACK: return "Share";
        }
    }
    switch (input_pad_label(p)) {
    case PAD_LABEL_A: return "A";
    case PAD_LABEL_B: return "B";
    case PAD_LABEL_X: return "X";
    case PAD_LABEL_Y: return "Y";
    case PAD_LABEL_CROSS: return menu_text(UI_PAD_CROSS);
    case PAD_LABEL_CIRCLE: return menu_text(UI_PAD_CIRCLE);
    case PAD_LABEL_SQUARE: return menu_text(UI_PAD_SQUARE);
    case PAD_LABEL_TRIANGLE: return menu_text(UI_PAD_TRIANGLE);
    }
    return menu_text((UiTextId)(UI_PAD_SOUTH + (p - PAD_SOUTH)));
}

const char *binds_pad_label(int pad) { return pad_label(pad); }

// The layout the gamepad cells show: the one in effect, or without a gamepad the one the setting names (Xbox for auto).
static int shown_layout(void) {
    int l = input_pad_layout();
    return l >= 0 ? l : input_pad_layout_pick(cfg_value("TOTK_PAD_LAYOUT"), 0);
}

// Writes the bind_ line of every action whose line for m differs from the one set; a line at the defaults goes away.
static void write_lines(const InputMap *m) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        char var[40], line[INPUT_BINDING_TEXT_MAX];
        snprintf(var, sizeof var, "TOTK_BIND_%s", input_action_name(a));
        input_map_line(m, a, line, sizeof line);
        const char *now = cfg_get(var);
        if (!strcmp(line, now ? now : "")) continue;
        if (line[0]) {
            cfg_set(var, line);
        } else {
            const char *k = var + 5;
            cfg_reset(&k, 1);
        }
        rt_log("menu: bind_%s = %s", input_action_name(a), line[0] ? line : "(default)");
    }
    opt_save_soon();
}

static void set_note(int action, UiTextId fmt, const char *a, const char *b) {
    snprintf(g_note, sizeof g_note, menu_text(fmt), a, b);
    g_note_action = action;
    g_note_until = plat_now_ns() + 5000000000ull;
}

// cell 0, 1: a key (KEY_NONE clears it); 2: a gamepad button (PAD_NONE clears it).
static void change(int action, int cell, int id) {
    InputMap m;
    input_map_snapshot(&m);
    char buf[48];
    if (cell < 2) {
        int lost = input_map_set_key(&m, action, cell, id);
        if (lost >= 0) set_note(action, UI_BINDS_TAKEN, key_label(id, buf, sizeof buf), action_label(lost));
    } else {
        int other = input_map_set_pad(&m, action, shown_layout(), id);
        if (other >= 0) set_note(action, UI_BINDS_SWAPPED, action_label(action), action_label(other));
    }
    write_lines(&m);
}

void binds_setting_keys(char names[ACTION_COUNT][BINDS_KEY_LEN], const char *keys[ACTION_COUNT]) {
    for (int a = 0; a < ACTION_COUNT; a++) {
        snprintf(names[a], BINDS_KEY_LEN, "BIND_%s", input_action_name(a));
        keys[a] = names[a];
    }
}

static void reset_binds(void) {
    char names[ACTION_COUNT][BINDS_KEY_LEN];
    const char *keys[ACTION_COUNT];
    binds_setting_keys(names, keys);
    int n = cfg_reset(keys, ACTION_COUNT);
    opt_save_soon();
    g_note_action = -1;
    rt_log("menu: reset %d button bindings", n);
}

static void row_action(int a, const InputMap &m, int layout) {
    uint8_t k[INPUT_BINDING_MAX], p[INPUT_PAD_BINDING_MAX];
    int nk = input_map_keys_of(&m, a, k, INPUT_BINDING_MAX);
    int np = a < B_SL_LEFT ? input_map_pads_of(&m, a, layout, p, INPUT_PAD_BINDING_MAX) : 0;
    char b0[48], b1[48];
    const char *cells[3] = {nk > 0 ? key_label(k[0], b0, sizeof b0) : "", nk > 1 ? key_label(k[1], b1, sizeof b1) : "",
                            a >= B_SL_LEFT ? menu_text(a <= B_SL_DOWN ? UI_PAD_LSTICK : UI_PAD_RSTICK)
                            : np           ? pad_label(p[0])
                                           : ""};
    const bool enabled[3] = {true, true, a < B_SL_LEFT};   // the sticks stay sticks (and the shake is the right stick's)
    char key[32];
    snprintf(key, sizeof key, "BIND_%s", input_action_name(a));
    const char *note = g_note_action == a && plat_now_ns() < g_note_until ? g_note : nullptr;
    int r = opt_bind_row(key, action_label(a), action_desc(a), cells, enabled, note);
    if (g_cap.action >= 0 || r < 0) return;
    if (r < 3) {
        __atomic_store_n(&g_cap.action, a, __ATOMIC_RELEASE);
        g_cap.cell = r;
        g_cap.reset = true;
        g_cap.start = plat_now_ns();
        g_cap.done = 0;
    } else {
        change(a, r - 10, 0);   // KEY_NONE / PAD_NONE
    }
}

static int parse_key_list(const char *cur, int out[SETTING_KEYS_MAX]) {
    int n = 0;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", cur ? cur : "");
    for (char *save = NULL, *tok = strtok_r(buf, ",", &save); tok && n < SETTING_KEYS_MAX;
         tok = strtok_r(NULL, ",", &save)) {
        while (*tok == ' ' || *tok == '\t') tok++;
        char *e = tok + strlen(tok);
        while (e > tok && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = 0;
        if (!*tok || !strcasecmp(tok, "none")) continue;
        int k = input_key_id(tok);
        if (k == KEY_NONE) continue;
        int dup = 0;
        for (int i = 0; i < n; i++)
            if (out[i] == k) dup = 1;
        if (!dup) out[n++] = k;
    }
    return n;
}

static void write_key_list(const char *setting, const int keys[], int n) {
    char buf[256];
    if (n <= 0) {
        snprintf(buf, sizeof buf, "none");
    } else {
        size_t pos = 0;
        buf[0] = 0;
        for (int i = 0; i < n && pos < sizeof buf; i++) {
            const char *name = input_key_name(keys[i]);
            if (!name) continue;
            pos += (size_t)snprintf(buf + pos, sizeof buf - pos, "%s%s", pos ? ", " : "", name);
        }
        if (!buf[0]) snprintf(buf, sizeof buf, "none");
    }
    cfg_set(setting, buf);
    opt_save_soon();
    rt_log("menu: %s = %s", setting + 5, buf);
}

static void set_key_list_slot(const char *setting, int slot, int key_id) {
    int keys[SETTING_KEYS_MAX];
    int n = parse_key_list(cfg_value(setting), keys);
    if (key_id == KEY_NONE) {
        if (slot < 0 || slot >= n) return;
        for (int i = slot; i + 1 < n; i++) keys[i] = keys[i + 1];
        n--;
    } else {
        if (slot >= 0 && slot < n) keys[slot] = key_id;
        else if (n < SETTING_KEYS_MAX) keys[n++] = key_id;
        int w = 0;
        for (int i = 0; i < n; i++) {
            int dup = 0;
            for (int j = 0; j < w; j++)
                if (keys[j] == keys[i]) dup = 1;
            if (!dup) keys[w++] = keys[i];
        }
        n = w;
    }
    write_key_list(setting, keys, n);
}

// The window over the page while a cell waits: the press is polled from the devices (input_capture), so the menu's own
// keys (Enter, arrows, Q / E) bind like any other. Esc or the timeout cancels; a controller button cancels a key cell.
static void capture_window(void) {
    if (g_cap.action < 0) return;
    if (!ImGui::IsPopupOpen("##bind_capture")) ImGui::OpenPopup("##bind_capture");
    uint64_t now = plat_now_ns();
    bool pad_cell = g_cap.cell == 2;
    if (!g_cap.done) {
        int id = 0, got = input_capture(g_cap.reset, &id);
        g_cap.reset = false;
        if (got == INPUT_CAPTURE_KEY && g_cap.action == ACTION_SETTING) {
            cfg_set(g_cap.setting, input_key_name(id));
            opt_save_soon();
            rt_log("menu: %s = %s", g_cap.setting + 5, input_key_name(id));
        } else if (got == INPUT_CAPTURE_KEY && g_cap.action == ACTION_SETTING_LIST) {
            set_key_list_slot(g_cap.setting, g_cap.cell, id);
        } else if (got == INPUT_CAPTURE_KEY && !pad_cell) change(g_cap.action, g_cap.cell, id);
        if (got == INPUT_CAPTURE_PAD && pad_cell) change(g_cap.action, g_cap.cell, id);
        if (got != INPUT_CAPTURE_NONE && !(got == INPUT_CAPTURE_KEY && pad_cell)) g_cap.done = now;
        if (now - g_cap.start > CAPTURE_SECONDS * 1000000000ull) g_cap.done = now;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##bind_capture", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        char t[256];
        snprintf(t, sizeof t, menu_text(pad_cell ? UI_BINDS_PRESS_PAD : UI_BINDS_PRESS_KEY), action_label(g_cap.action));
        ImGui::TextUnformatted(t);
        int left = CAPTURE_SECONDS - (int)((now - g_cap.start) / 1000000000ull);
        snprintf(t, sizeof t, menu_text(UI_BINDS_CANCEL_HINT), left < 1 ? 1 : left);
        ImGui::TextDisabled("%s", t);
        if (g_cap.done && now - g_cap.done > kDoneNs) {
            ImGui::CloseCurrentPopup();
            char id[48];
            if (g_cap.action >= ACTION_SETTING) snprintf(id, sizeof id, "%s#%d", g_cap.setting + 5, g_cap.cell);
            else snprintf(id, sizeof id, "BIND_%s#%d", input_action_name(g_cap.action), g_cap.cell);
            opt_focus_key(id);   // back on the cell it came from
            __atomic_store_n(&g_cap.action, -1, __ATOMIC_RELEASE);
        }
        ImGui::EndPopup();
    }
}

bool binds_modal(void) { return __atomic_load_n(&g_cap.action, __ATOMIC_ACQUIRE) >= 0; }

// A key setting (quick save's keys): its key in the first cell, taken by the same capture window as a binding's key;
// Delete, Backspace or X sets it to none. The other two cells stay empty (no controller button for it). note: e.g. the
// binding that also uses the key.
void binds_key_row(const char *setting, UiTextId label, UiTextId desc, const char *note) {
    const char *cur = cfg_value(setting);
    int key = KEY_NONE;
    for (int k = KEY_A; k < KEY_COUNT && key == KEY_NONE; k++)
        if (input_key_name(k) && !strcasecmp(input_key_name(k), cur)) key = k;
    char b[48];
    const char *cells[3] = {key != KEY_NONE ? key_label(key, b, sizeof b) : strcasecmp(cur, "none") ? cur : "", "", ""};
    const bool enabled[3] = {true, false, false};
    int r = opt_bind_row(setting + 5, menu_text(label), desc, cells, enabled, note);
    if (g_cap.action >= 0 || r < 0) return;
    if (r == 0) {
        __atomic_store_n(&g_cap.action, ACTION_SETTING, __ATOMIC_RELEASE), g_cap.cell = 0, g_cap.setting = setting,
            g_cap.label = label;
        g_cap.reset = true, g_cap.start = plat_now_ns(), g_cap.done = 0;
    } else if (r == 10) {
        cfg_set(setting, "none");
        opt_save_soon();
        rt_log("menu: %s = none", setting + 5);
    }
}

void binds_keys_row(const char *setting, UiTextId label, UiTextId desc, const char *note) {
    int keys[SETTING_KEYS_MAX];
    int n = parse_key_list(cfg_value(setting), keys);
    char b0[48], b1[48];
    const char *cells[3] = {n > 0 ? key_label(keys[0], b0, sizeof b0) : "",
                            n > 1 ? key_label(keys[1], b1, sizeof b1) : "", ""};
    const bool enabled[3] = {true, true, false};
    int r = opt_bind_row(setting + 5, menu_text(label), desc, cells, enabled, note);
    if (g_cap.action >= 0 || r < 0) return;
    if (r == 0 || r == 1) {
        __atomic_store_n(&g_cap.action, ACTION_SETTING_LIST, __ATOMIC_RELEASE), g_cap.cell = r, g_cap.setting = setting,
            g_cap.label = label;
        g_cap.reset = true, g_cap.start = plat_now_ns(), g_cap.done = 0;
    } else if (r == 10 || r == 11) {
        set_key_list_slot(setting, r - 10, KEY_NONE);
    }
}

static bool g_reset_asked;   // the reset row was chosen this frame (acted on after the page)

void binds_rows(float scale) {
    InputMap m;
    input_map_snapshot(&m);
    int layout = shown_layout();
    opt_group(UI_BINDS_GROUP_BUTTONS);
    opt_text(UI_BINDS_HELP);
    opt_bind_header(UI_BINDS_COL_KEY1, UI_BINDS_COL_KEY2, UI_BINDS_COL_PAD);
    for (int a : kButtons) row_action(a, m, layout);
    opt_group(UI_BINDS_GROUP_MOVE);
    for (int a : kMove) row_action(a, m, layout);
    opt_group(UI_BINDS_GROUP_CAMERA);
    for (int a : kCamera) row_action(a, m, layout);
    row_action(B_SHAKE, m, layout);   // keys only; its controller cell shows the right stick, which the pad shakes itself
    if (!opt_count_only()) ImGui::Dummy(ImVec2(0, 6 * scale));
    if (opt_button("##binds_reset", UI_BINDS_RESET, UI_BINDS_RESET_DESC)) g_reset_asked = true;
}

void binds_after_page(void) {
    if (g_reset_asked && g_cap.action < 0) reset_binds();
    g_reset_asked = false;
    capture_window();
}
