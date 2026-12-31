// Controls tab: input settings only (Gamepad, Keyboard & Mouse, Button Remapping).
// Quick save, Exit to Desktop, Free Camera and Gameplay Tweaks moved to the Game tab.
#include <stdio.h>
#include <string.h>

#include "ui/binds_page.h"
#include "ui/menu.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#include "ui_text.h"
}

static const char *const kControlKeys[] = {
    "PAD_LAYOUT", "PROMPTS",
    "MENU_KEY", "MENU_ESC", "MENU_PAD", "PERF_OVERLAY_KEY", "PERF_OVERLAY_PAD",
    "MOTION", "GYRO_CALIBRATION", "GYRO_AUTO_BIAS",
    "GYRO_BIAS_X", "GYRO_BIAS_Y", "GYRO_BIAS_Z", "GYRO_BIAS_PAD",
    "RUMBLE_STRENGTH", "RUMBLE_CURVE", "RUMBLE_TRIGGERS",
    "STICK_DEADZONE", "LSTICK_DEADZONE", "RSTICK_DEADZONE", "STICK_SENS",
    "MOUSE_MODE", "MOUSE_SENS", "MOUSE_AIM_SCALE", "MOUSE_STRIP_VERTICAL", "COLOR_PRESET_KEY", "MENU_CURSOR", "MAP_CLICK", "DIALOGUE_CLICK", "POINTER_IMAGE",
    "TOGGLE_ZL", "WALK_KEY", "WALK_SCALE",
};

static char g_bind_names[ACTION_COUNT][BINDS_KEY_LEN];

int tab_controls_keys(const char **out, int max_out) {
    int n = 0;
    for (const char *k : kControlKeys)
        if (n < max_out) out[n++] = k;
    const char *bind_keys[ACTION_COUNT];
    binds_setting_keys(g_bind_names, bind_keys);
    for (int a = 0; a < ACTION_COUNT && n < max_out; a++) out[n++] = bind_keys[a];
    return n;
}

static const char *pad_layout_note(void) {
    int got = input_pad_layout();
    if (got < 0 || strcmp(cfg_value("TOTK_PAD_LAYOUT"), "auto")) return nullptr;
    static char note[96];
    snprintf(note, sizeof note, menu_text(UI_MENU_PAD_LAYOUT_IN_USE),
             menu_text(got == PAD_LAYOUT_XBOX ? UI_MENU_PAD_LAYOUT_XBOX : UI_MENU_PAD_LAYOUT_NINTENDO));
    return note;
}

static const char *prompts_note(bool *restart) {
    *restart = false;
    if (menu_mode() == MENU_CONFIG || romfs_prompts_live_loaded()) return nullptr;
    const char *layout = cfg_value("TOTK_PAD_LAYOUT"), *used = romfs_prompts();
    int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), layout);
    if (pick == PROMPTS_AUTO) pick = romfs_prompts_pick();
    const char *want = input_prompts_folder(pick, layout);
    if (want == used || (want && used && !strcmp(want, used))) return nullptr;
    int need = menu_folders_missing() & (ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS);
    int state = menu_folders_state(need);
    if (state > 0) return menu_text(UI_MENU_PROMPTS_PREPARING);
    if (state < 0) return menu_text(UI_MENU_SHAPE_PREPARE_FAILED);
    if (need & ROMFS_NEED_PROMPTS) return menu_text(UI_MENU_PROMPTS_MISSING);
    if (need) return menu_text(UI_MENU_PROMPTS_OFF_SHAPE);
    switch (romfs_prompts_off(want)) {
    case ROMFS_PROMPTS_FAILED: return menu_text(UI_MENU_PROMPTS_FAILED);
    case ROMFS_PROMPTS_MODS: return menu_text(UI_MENU_PROMPTS_OFF_MODS);
    case ROMFS_PROMPTS_PATCHES: return menu_text(UI_MENU_PROMPTS_OFF_PATCHES);
    default: *restart = true; return menu_text(UI_MENU_PROMPTS_RESTART);
    }
}

static int combo_index(const char *val, const char *const *values, int n, const char *def_alias) {
    if (!*val || !strcasecmp(val, "default") || (def_alias && !strcasecmp(val, def_alias))) return 0;
    if (!strcasecmp(val, "home")) val = "guide";
    for (int i = 1; i < n; i++)
        if (!strcasecmp(val, values[i])) return i;
    return -1;
}

static void row_menu_pad(void) {
    static const char *const values[] = {"default", "guide", "default,guide", "lstick+rstick", "l+r+start", "none"};
    static char def_lbl[96], both_lbl[144], sticks_lbl[96], lrs_lbl[128];
    snprintf(def_lbl, sizeof def_lbl, "%s + %s", binds_pad_label(PAD_BACK), binds_pad_label(PAD_START));
    snprintf(both_lbl, sizeof both_lbl, "%s, %s", def_lbl, menu_text(UI_MENU_PAD_GUIDE));
    snprintf(sticks_lbl, sizeof sticks_lbl, "%s + %s", binds_pad_label(PAD_LSTICK), binds_pad_label(PAD_RSTICK));
    snprintf(lrs_lbl, sizeof lrs_lbl, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
             binds_pad_label(PAD_START));
    const char *names[] = {def_lbl, menu_text(UI_MENU_PAD_GUIDE), both_lbl, sticks_lbl, lrs_lbl,
                           menu_text(UI_MENU_OFF)};
    int cur = combo_index(cfg_value("TOTK_MENU_PAD"), values, 6, "back+start");
    opt_choice_list("TOTK_MENU_PAD", UI_MENU_MENU_PAD, values, names, 6, UI_MENU_MENU_PAD_DESC, cur);
}

static void row_overlay_pad(void) {
    static const char *const values[] = {"default", "back+start", "guide", "l+r+lstick", "none"};
    static char def_lbl[96], menu_lbl[96], lrl_lbl[128];
    snprintf(def_lbl, sizeof def_lbl, "%s + %s", binds_pad_label(PAD_LSTICK), binds_pad_label(PAD_RSTICK));
    snprintf(menu_lbl, sizeof menu_lbl, "%s + %s", binds_pad_label(PAD_BACK), binds_pad_label(PAD_START));
    snprintf(lrl_lbl, sizeof lrl_lbl, "%s + %s + %s", binds_pad_label(PAD_L), binds_pad_label(PAD_R),
             binds_pad_label(PAD_LSTICK));
    const char *names[] = {def_lbl, menu_lbl, menu_text(UI_MENU_PAD_GUIDE), lrl_lbl, menu_text(UI_MENU_OFF)};
    int cur = combo_index(cfg_value("TOTK_PERF_OVERLAY_PAD"), values, 5, "lstick+rstick");
    opt_choice_list("TOTK_PERF_OVERLAY_PAD", UI_MENU_PERF_OVERLAY_PAD, values, names, 5,
                    UI_MENU_PERF_OVERLAY_PAD_DESC, cur);
}

static void rows_shortcuts(void) {
    static char note[2][64];
    opt_group(UI_MENU_GROUP_SHORTCUTS);
    binds_keys_row("TOTK_MENU_KEY", UI_MENU_MENU_KEY, UI_MENU_MENU_KEY_DESC,
                   menu_key_taken_note("TOTK_MENU_KEY", note[0], sizeof note[0]) ? note[0] : nullptr);
    opt_toggle("TOTK_MENU_ESC", UI_MENU_MENU_ESC, UI_MENU_MENU_ESC_DESC);
    row_menu_pad();
    binds_keys_row("TOTK_PERF_OVERLAY_KEY", UI_MENU_PERF_OVERLAY_KEY, UI_MENU_PERF_OVERLAY_KEY_DESC,
                   menu_key_taken_note("TOTK_PERF_OVERLAY_KEY", note[1], sizeof note[1]) ? note[1] : nullptr);
    row_overlay_pad();
}

static void row_walk_key(void) {
    static const char *const keys[] = {"none", "lshift", "lalt", "lctrl", "tab", "capslock"};
    const char *names[sizeof keys / sizeof *keys] = {menu_text(UI_MENU_OFF), "Shift", "Alt", "Ctrl", "Tab", "Caps Lock"};
    static char note[64];
    const char *taken = menu_key_taken_note("TOTK_WALK_KEY", note, sizeof note) ? note : nullptr;
    opt_choice_list("TOTK_WALK_KEY", UI_MENU_WALK_KEY, keys, names, sizeof keys / sizeof *keys, UI_MENU_WALK_KEY_DESC,
                    -1, taken);
}

void tab_controls_rows(float scale) {
    // 1. Gamepad
    opt_group(UI_MENU_GROUP_GAMEPAD);
    static const UiTextId layout[] = {UI_MENU_PAD_LAYOUT_AUTO, UI_MENU_PAD_LAYOUT_NINTENDO, UI_MENU_PAD_LAYOUT_XBOX};
    opt_choice("TOTK_PAD_LAYOUT", UI_MENU_PAD_LAYOUT, layout, 3, UI_MENU_PAD_LAYOUT_DESC, pad_layout_note());
    static const UiTextId prompts[] = {UI_MENU_PROMPTS_NINTENDO, UI_MENU_PROMPTS_XBOX, UI_MENU_PROMPTS_PLAYSTATION,
                                       UI_MENU_PROMPTS_PC, UI_MENU_PROMPTS_AUTO, UI_MENU_PROMPTS_LIVE};
    bool restart = false;
    const char *note = prompts_note(&restart);
    opt_choice("TOTK_PROMPTS", UI_MENU_PROMPTS, prompts, input_prompts_live_ok() ? 6 : 5, UI_MENU_PROMPTS_DESC, note);
    menu_folders_retry("##prompts_prepare", ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS);
    if (restart && opt_button("##restart", UI_MENU_RESTART, UI_MENU_RESTART_DESC))
        menu_open_restart_popup(false);
    opt_toggle("TOTK_MOTION", UI_MENU_MOTION, UI_MENU_MOTION_DESC);
    if (cfg_bool("TOTK_MOTION") || opt_filter_active() || opt_count_only()) {
        opt_indent(1);
        opt_toggle("TOTK_GYRO_CALIBRATION", UI_MENU_GYRO_CALIBRATION, UI_MENU_GYRO_CALIBRATION_DESC);
        if (input_gyro_calibration_enabled()) {
            char pad[128] = "";
            int st = input_motion_calib_state(pad, sizeof pad);
            char status[192] = "";
            if (st == MOTION_CALIB_COLLECTING)
                snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_WAIT));
            else if (st == MOTION_CALIB_DONE)
                snprintf(status, sizeof status, menu_text(UI_MENU_GYRO_CALIBRATED), pad);
            else if (st == MOTION_CALIB_FAILED)
                snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_FAILED));
            else if (st == MOTION_CALIB_MOVED)
                snprintf(status, sizeof status, "%s", menu_text(UI_MENU_GYRO_CALIBRATE_MOVED));
            if (opt_button("##gyro_calib", UI_MENU_GYRO_CALIBRATE, UI_MENU_GYRO_CALIBRATE_DESC, status))
                input_motion_calibrate();
        }
        opt_toggle("TOTK_GYRO_AUTO_BIAS", UI_MENU_GYRO_AUTO_BIAS, UI_MENU_GYRO_AUTO_BIAS_DESC);
        opt_indent(0);
    }
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);

    opt_group(UI_MENU_GROUP_STICKS);
    double now[2] = {};
    bool pad = menu_mode() == MENU_IN_GAME && input_pad_stick_percent(now) != 0;
    char stick_note[2][64];
    for (int s = 0; s < 2; s++)
        snprintf(stick_note[s], sizeof stick_note[s], menu_text(UI_MENU_STICK_DEADZONE_NOW), now[s]);
    opt_slider("TOTK_LSTICK_DEADZONE", UI_MENU_LSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[0] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_RSTICK_DEADZONE", UI_MENU_RSTICK_DEADZONE, 0, 50, UI_MENU_STICK_DEADZONE_DESC, 1, "%.0f %%",
               pad ? stick_note[1] : nullptr, "TOTK_STICK_DEADZONE");
    opt_slider("TOTK_STICK_SENS", UI_MENU_STICK_SENS, 0.1f, 3, UI_MENU_STICK_SENS_DESC, 0.05f, "%.2f");

    // 2. Keyboard & Mouse
    opt_group(UI_MENU_GROUP_KBM);
    static const UiTextId mouse_modes[] = {UI_MENU_MOUSE_STICK, UI_MENU_MOUSE_DIRECT};
    opt_choice("TOTK_MOUSE_MODE", UI_MENU_MOUSE_MODE, mouse_modes, 2, UI_MENU_MOUSE_MODE_DESC);
    opt_slider("TOTK_MOUSE_SENS", UI_MENU_MOUSE_SENS, 0, 10, UI_MENU_MOUSE_SENS_DESC, 0.1f, "%.1f");
    opt_slider("TOTK_MOUSE_AIM_SCALE", UI_MENU_MOUSE_AIM_SCALE, 0.1f, 3.0f, UI_MENU_MOUSE_AIM_SCALE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_MOUSE_STRIP_VERTICAL", UI_MENU_MOUSE_STRIP_VERTICAL, UI_MENU_MOUSE_STRIP_VERTICAL_DESC);
    opt_toggle("TOTK_MENU_CURSOR", UI_MENU_MENU_CURSOR, UI_MENU_MENU_CURSOR_DESC);
    opt_toggle("TOTK_MAP_CLICK", UI_MENU_MAP_CLICK, UI_MENU_MAP_CLICK_DESC);
    opt_toggle("TOTK_DIALOGUE_CLICK", UI_MENU_DIALOGUE_CLICK, UI_MENU_DIALOGUE_CLICK_DESC);
    opt_toggle("TOTK_POINTER_IMAGE", UI_MENU_POINTER_IMAGE, UI_MENU_POINTER_IMAGE_DESC);
    opt_toggle("TOTK_TOGGLE_ZL", UI_MENU_TOGGLE_ZL, UI_MENU_TOGGLE_ZL_DESC);
    static char color_note[192];
    binds_key_row("TOTK_COLOR_PRESET_KEY", UI_MENU_COLOR_PRESET_KEY, UI_MENU_COLOR_PRESET_KEY_DESC,
                  menu_key_taken_note("TOTK_COLOR_PRESET_KEY", color_note, sizeof color_note) ? color_note : nullptr);
    row_walk_key();
    opt_indent(1);
    opt_slider("TOTK_WALK_SCALE", UI_MENU_WALK_SCALE, 0.2f, 0.9f, UI_MENU_WALK_SCALE_DESC, 0.01f, "%.2f");
    opt_indent(0);

    // 3. Shortcuts
    rows_shortcuts();

    // 4. Button Remapping
    binds_rows(scale);
}
