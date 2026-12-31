// Controls tab: input settings only (Gamepad, Keyboard & Mouse, Button Remapping).
// Quick save, Exit to Desktop, Free Camera and Gameplay Tweaks moved to the Game tab.
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "ui/binds_page.h"
#include "ui/menu.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#if defined(_WIN32) || defined(__linux__)
#include "renhdrum_recomp_bridge.h"
#endif
#include "ui_text.h"
}

static const char *const kControlKeys[] = {
    "PAD_LAYOUT", "PROMPTS",
    "MENU_KEY", "MENU_ESC", "MENU_PAD", "PERF_OVERLAY_KEY", "PERF_OVERLAY_PAD",
    "MOTION", "GYRO_CALIBRATION", "GYRO_AUTO_BIAS",
    "GYRO_BIAS_X", "GYRO_BIAS_Y", "GYRO_BIAS_Z", "GYRO_BIAS_PAD",
    "HD_RUMBLE", "RUMBLE_STRENGTH", "RUMBLE_CURVE", "RUMBLE_TRIGGERS",
    "STICK_DEADZONE", "LSTICK_DEADZONE", "RSTICK_DEADZONE", "STICK_SENS",
    "MOUSE_MODE", "MOUSE_SENS", "MOUSE_AIM_SCALE", "MOUSE_STRIP_VERTICAL", "MENU_CURSOR", "MAP_CLICK", "DIALOGUE_CLICK", "POINTER_IMAGE",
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

static void rows_standard_rumble(void) {
    opt_slider("TOTK_RUMBLE_STRENGTH", UI_MENU_RUMBLE_STRENGTH, 0, 300, UI_MENU_RUMBLE_STRENGTH_DESC, 10, "%.0f %%");
    opt_slider("TOTK_RUMBLE_CURVE", UI_MENU_RUMBLE_CURVE, 0.2f, 1.5f, UI_MENU_RUMBLE_CURVE_DESC, 0.05f, "%.2f");
    opt_toggle("TOTK_RUMBLE_TRIGGERS", UI_MENU_RUMBLE_TRIGGERS, UI_MENU_RUMBLE_TRIGGERS_DESC);
}

#if defined(_WIN32) || defined(__linux__)
static void hd_rumble_opt_text(const char *key, UiTextId *label_id, UiTextId *desc_id, UiTextId *choices_id) {
    *label_id = UI_TEXT_COUNT;
    *desc_id = UI_TEXT_COUNT;
    *choices_id = UI_TEXT_COUNT;
    if (!key) return;
    static const struct { const char *key; UiTextId label, desc, choices; } map[] = {
        {"gain", UI_MENU_HD_OPT_GAIN, UI_MENU_HD_OPT_GAIN_DESC, UI_TEXT_COUNT},
        {"low_boost", UI_MENU_HD_OPT_LOW_BOOST, UI_MENU_HD_OPT_LOW_BOOST_DESC, UI_TEXT_COUNT},
        {"switch_bt_mode", UI_MENU_HD_OPT_SWITCH_BT_MODE, UI_MENU_HD_OPT_SWITCH_BT_MODE_DESC,
         UI_MENU_HD_OPT_SWITCH_BT_MODE_CHOICES},
        {"usb_no_queue", UI_MENU_HD_OPT_USB_NO_QUEUE, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"envelope_5ms", UI_MENU_HD_OPT_ENVELOPE_5MS, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"frequency_in_packet", UI_MENU_HD_OPT_FREQ_LOW, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"frequency_both_bands", UI_MENU_HD_OPT_FREQ_BOTH, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"bt_crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"dualsense_crisp_notes", UI_MENU_HD_OPT_CRISP_NOTES, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"usb_interval_ms", UI_MENU_HD_OPT_USB_INTERVAL, UI_MENU_HD_OPT_USB_INTERVAL_DESC, UI_TEXT_COUNT},
        {"usb_auto_slow", UI_MENU_HD_OPT_USB_AUTO_SLOW, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"bt_after_input", UI_MENU_HD_OPT_BT_AFTER_INPUT, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_mode", UI_MENU_HD_OPT_XBOX_MODE, UI_TEXT_COUNT, UI_MENU_HD_OPT_XBOX_MODE_CHOICES},
        {"xbox_detail", UI_MENU_HD_OPT_XBOX_DETAIL, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_accents", UI_MENU_HD_OPT_XBOX_ACCENTS, UI_TEXT_COUNT, UI_TEXT_COUNT},
        {"xbox_trigger_mix", UI_MENU_HD_OPT_XBOX_TRIGGER_MIX, UI_MENU_HD_OPT_XBOX_TRIGGER_MIX_DESC, UI_TEXT_COUNT},
        {"xbox_trigger_rumble", UI_MENU_HD_OPT_XBOX_TRIGGER_MIX, UI_MENU_HD_OPT_XBOX_TRIGGER_MIX_DESC, UI_TEXT_COUNT},
        {"dualsense_speaker_taps", UI_MENU_HD_OPT_DS_SPEAKER_TAPS, UI_MENU_HD_OPT_DS_SPEAKER_TAPS_DESC, UI_TEXT_COUNT},
        {"dualsense_speaker_taps_volume", UI_MENU_HD_OPT_DS_SPEAKER_TAPS_VOL, UI_MENU_HD_OPT_DS_SPEAKER_TAPS_VOL_DESC, UI_TEXT_COUNT},
        {"steam_pad_tones", UI_MENU_HD_OPT_STEAM_PAD_TONES, UI_MENU_HD_OPT_STEAM_PAD_TONES_DESC, UI_TEXT_COUNT},
        {"trigger_strength", UI_MENU_HD_OPT_TRIGGER_STRENGTH, UI_MENU_HD_OPT_TRIGGER_STRENGTH_DESC, UI_TEXT_COUNT},
        {"trigger_sensitivity", UI_MENU_HD_OPT_TRIGGER_SENSITIVITY, UI_MENU_HD_OPT_TRIGGER_SENSITIVITY_DESC,
         UI_MENU_HD_OPT_TRIGGER_SENSITIVITY_CHOICES},
    };
    for (const auto &m : map) {
        if (!strcmp(key, m.key)) {
            *label_id = m.label;
            *desc_id = m.desc;
            *choices_id = m.choices;
            return;
        }
    }
}

static const char *hd_rumble_localize_status(const char *raw, char *buf, size_t cap) {
    if (!raw || !*raw) return "";
    if (!strcmp(raw, "HD Rumble is off: using normal rumble")) return menu_text(UI_MENU_HD_STATUS_OFF);
    if (!strcmp(raw, "No controller HD Rumble supports: normal rumble")) return menu_text(UI_MENU_HD_STATUS_NO_PAD);
    if (!strcmp(raw, "renhdrum.dll not found beside exe: normal rumble") ||
        !strcmp(raw, "librenhdrum-linux-x64.so not found beside exe: normal rumble"))
        return menu_text(UI_MENU_HD_STATUS_MISSING_LIB);
    if (!strcmp(raw, "Connected: Pro Controller (Bluetooth), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "Pro Controller", menu_text(UI_MENU_HD_LINK_BT));
        return buf;
    }
    if (!strcmp(raw, "Connected: Pro Controller (USB), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "Pro Controller", menu_text(UI_MENU_HD_LINK_USB));
        return buf;
    }
    if (!strcmp(raw, "Connected: Switch 2 Pro Controller (USB, experimental), HD Rumble"))
        return menu_text(UI_MENU_HD_STATUS_SWITCH2_USB);
    if (!strcmp(raw, "Connected: DualSense (Bluetooth), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "DualSense", menu_text(UI_MENU_HD_LINK_BT));
        return buf;
    }
    if (!strcmp(raw, "Connected: DualSense (USB), HD Rumble")) {
        snprintf(buf, cap, menu_text(UI_MENU_HD_STATUS_CONNECTED_HD), "DualSense", menu_text(UI_MENU_HD_LINK_USB));
        return buf;
    }
    if (!strcmp(raw, "Connected: DualShock 4, HD Rumble (2 motors)")) return menu_text(UI_MENU_HD_STATUS_DS4);
    if (!strcmp(raw, "Connected: Xbox controller, HD Rumble (2 motors)")) return menu_text(UI_MENU_HD_STATUS_XBOX_2M);
    if (!strcmp(raw, "Connected: Xbox One S, HD Rumble (4 motors)")) return menu_text(UI_MENU_HD_STATUS_XBOX_4M);
    if (!strcmp(raw, "Steam Controller: HD Rumble (experimental)")) return menu_text(UI_MENU_HD_STATUS_STEAM);
    return raw;
}

static bool hd_rumble_opt_supported(const RenHdcOption *o) {
    if (!o || !o->key) return false;
    if (o->flags & (RENHDRUM_OPT_NEEDS_GAME_LAYER | RENHDRUM_OPT_NEEDS_GAME_AUDIO | RENHDRUM_OPT_LEGACY))
        return false;
    if (!strcmp(o->key, "xbox_enabled") || !strcmp(o->key, "ds4_enabled") ||
        !strcmp(o->key, "xbox_reactive_triggers") || !strcmp(o->key, "xbox_strength") ||
        !strcmp(o->key, "ds4_strength") || !strcmp(o->key, "dualsense_volume"))
        return false;
    return true;
}

static bool hd_rumble_is_global_trigger_opt(const char *key) {
    if (!key) return false;
    return !strcmp(key, "xbox_trigger_rumble") || !strcmp(key, "xbox_reactive_triggers") ||
           !strcmp(key, "trigger_strength") || !strcmp(key, "trigger_sensitivity");
}

static int hd_rumble_find_opt(int count, const char *key) {
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (o && o->key && !strcmp(o->key, key) && hd_rumble_opt_supported(o)) return i;
    }
    return -1;
}

static bool hd_rumble_hidden_by_state(const RenHdcOption *o) {
    if (!o || !o->key) return true;
    if (opt_filter_active() || opt_count_only()) return false;
    if (!strcmp(o->key, "usb_interval_ms")) {
        int env5 = 1;
        rh_option_get("envelope_5ms", &env5);
        if (env5 != 0) return true;
    }
    if (!strcmp(o->key, "xbox_trigger_mix")) {
        int xmode = 0;
        rh_option_get("xbox_mode", &xmode);
        if (xmode != 0) return true;
    }
    if (o->requires_row >= 0) {
        const RenHdcOption *req = rh_option_at(o->requires_row);
        int rval = 1;
        if (req && req->key) rh_option_get(req->key, &rval);
        if (rval == 0) return true;
    }
    return false;
}

static void hd_rumble_option_row(int idx, int scope_id, uint32_t row_dev, uint32_t active_dev, int active_link,
                                 bool master_off, const char *master_note) {
    const RenHdcOption *opt = rh_option_at(idx);
    if (!opt || !opt->key) return;
    if (hd_rumble_hidden_by_state(opt)) return;
    int val = opt->def;
    rh_option_get(opt->key, &val);

    UiTextId label_id = UI_TEXT_COUNT, desc_id = UI_TEXT_COUNT, choices_id = UI_TEXT_COUNT;
    hd_rumble_opt_text(opt->key, &label_id, &desc_id, &choices_id);

    bool disabled = master_off;
    const char *dnote = master_off ? master_note : nullptr;
    if (!disabled && active_dev != 0 && (opt->devices & active_dev) != 0 &&
        opt->link != 0 && opt->link != active_link) {
        disabled = true;
        dnote = menu_text(active_link == INPUT_HD_LINK_USB ? UI_MENU_HD_WRONG_LINK_USB : UI_MENU_HD_WRONG_LINK_BT);
    }

    char vbuf[96] = "";
    const char *choice_ptrs[16] = {};
    int n_choices = 0;
    char choice_buf[256] = "";
    if (opt->kind == 0) {
        snprintf(vbuf, sizeof vbuf, "%s", menu_text(val ? UI_MENU_ON : UI_MENU_OFF));
    } else if (opt->kind == 2 && opt->choices && *opt->choices) {
        const char *choices_src = choices_id < UI_TEXT_COUNT ? menu_text(choices_id) : opt->choices;
        snprintf(choice_buf, sizeof choice_buf, "%s", choices_src);
        for (char *p = choice_buf; *p && n_choices < 16;) {
            choice_ptrs[n_choices++] = p;
            char *bar = strchr(p, '|');
            if (!bar) break;
            *bar = 0;
            p = bar + 1;
        }
        int ci = (val >= 0 && val < n_choices) ? val : 0;
        snprintf(vbuf, sizeof vbuf, "%s", n_choices > 0 ? choice_ptrs[ci] : "");
    } else {
        snprintf(vbuf, sizeof vbuf, "%d %%", val);
    }

    char id[96];
    snprintf(id, sizeof id, "##rh_%d_%u_%s", scope_id, (unsigned)row_dev, opt->key);
    if (disabled) opt_disable_next_text(dnote ? dnote : menu_text(UI_MENU_OFF));
    bool arrows = (opt->kind != 0);
    bool is_def = (val == opt->def);
    bool held = false;
    const char *label = label_id < UI_TEXT_COUNT ? menu_text(label_id)
                                                 : ((opt->label && *opt->label) ? opt->label : opt->key);
    const char *desc = desc_id < UI_TEXT_COUNT ? menu_text(desc_id)
                                               : ((opt->help && *opt->help) ? opt->help : label);
    int step = opt_value_row(id, label, vbuf, nullptr, desc, arrows, is_def, &held);
    if (step == 0 || disabled) return;

    int nv = val;
    if (opt->kind == 0) {
        nv = val ? 0 : 1;
    } else if (opt->kind == 2 && n_choices > 0) {
        if (step == 2) nv = (val + 1) % n_choices;
        else if (step < 0) nv = val > 0 ? val - 1 : 0;
        else nv = val + 1 < n_choices ? val + 1 : n_choices - 1;
    } else {
        int inc = opt->step > 0 ? opt->step : 1;
        int mult = (held && (opt->max - opt->min) > 40 * inc) ? 10 : 1;
        if (step == 2) nv = val + inc > opt->max ? opt->min : val + inc;
        else nv = val + step * inc * mult;
        if (nv < opt->min) nv = opt->min;
        if (nv > opt->max) nv = opt->max;
    }
    if (nv != val) rh_option_set(opt->key, nv);
}

static void hd_rumble_draw_dualsense_basic(int count, int scope_id, uint32_t active_dev, int active_link,
                                           bool master_off, const char *master_note) {
    int haptics = 1, hd_plus = 1;
    rh_option_get("dualsense_haptics", &haptics);
    rh_option_get("dualsense_hd_haptics", &hd_plus);
    if (!haptics) {
        haptics = 1;
        rh_option_set("dualsense_haptics", 1);
    }
    int ds_type = hd_plus ? 1 : 0;
    static const UiTextId type_ids[2] = {
        UI_MENU_HD_TYPE_HD,
        UI_MENU_HD_TYPE_HD_PLUS,
    };
    char id[64];
    snprintf(id, sizeof id, "##rh_%d_ds_type", scope_id);
    if (master_off) opt_disable_next_text(master_note);
    bool held = false;
    int step = opt_value_row(id, menu_text(UI_MENU_HD_RUMBLE_TYPE), menu_text(type_ids[ds_type]), nullptr,
                             menu_text(UI_MENU_HD_RUMBLE_TYPE_DESC), true, ds_type == 1, &held);
    if (step != 0 && !master_off) {
        int nt = ds_type;
        if (step == 2) nt = (ds_type + 1) % 2;
        else if (step < 0) nt = 0;
        else nt = 1;
        if (nt != ds_type) {
            rh_option_set("dualsense_haptics", 1);
            rh_option_set("dualsense_hd_haptics", nt);
            hd_plus = nt;
        }
    }

    // HD Haptics+ sub-options: hide child rows when parent is off (matches Motion controls).
    int spk_taps_idx = hd_rumble_find_opt(count, "dualsense_speaker_taps");
    int spk_vol_idx = hd_rumble_find_opt(count, "dualsense_speaker_taps_volume");
    if (spk_taps_idx >= 0 && (hd_plus || opt_filter_active() || opt_count_only())) {
        int spk_taps_on = 1;
        rh_option_get("dualsense_speaker_taps", &spk_taps_on);
        opt_indent(1);
        hd_rumble_option_row(spk_taps_idx, scope_id, INPUT_HD_DEV_DUALSENSE, active_dev, active_link,
                             master_off, master_note);
        if (spk_vol_idx >= 0 && ((hd_plus && spk_taps_on) || opt_filter_active() || opt_count_only())) {
            opt_indent(2);
            hd_rumble_option_row(spk_vol_idx, scope_id, INPUT_HD_DEV_DUALSENSE, active_dev, active_link,
                                 master_off, master_note);
        }
        opt_indent(0);
    }

    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o)) continue;
        if (!strcmp(o->key, "enable_hd_rumble") || !strcmp(o->key, "dualsense_haptics") ||
            !strcmp(o->key, "dualsense_hd_haptics") || !strcmp(o->key, "dualsense_volume") ||
            !strcmp(o->key, "dualsense_speaker_taps") || !strcmp(o->key, "dualsense_speaker_taps_volume") ||
            hd_rumble_is_global_trigger_opt(o->key))
            continue;
        if (o->tier != 0 || (o->devices & INPUT_HD_DEV_DUALSENSE) == 0 || (o->devices & 15) == 15) continue;
        hd_rumble_option_row(i, scope_id, INPUT_HD_DEV_DUALSENSE, active_dev, active_link, master_off, master_note);
    }
}

static void hd_rumble_draw_dev_basic(int opt_n, uint32_t dev, int scope_id, uint32_t active_dev, int active_link,
                                     bool master_off, const char *master_note) {
    if (dev == INPUT_HD_DEV_STEAM) {
        int tones_idx = hd_rumble_find_opt(opt_n, "steam_pad_tones");
        if (tones_idx >= 0) {
            hd_rumble_option_row(tones_idx, scope_id, INPUT_HD_DEV_STEAM, active_dev, active_link,
                                 master_off, master_note);
        }
        opt_text(UI_MENU_HD_STEAM_GRIPS, false);
        opt_text(UI_MENU_HD_STEAM_GRIPS_DESC, false);
    } else if (dev == INPUT_HD_DEV_DUALSENSE) {
        hd_rumble_draw_dualsense_basic(opt_n, scope_id, active_dev, active_link, master_off, master_note);
    } else {
        for (int i = 0; i < opt_n; i++) {
            const RenHdcOption *o = rh_option_at(i);
            if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble") ||
                !strcmp(o->key, "switch_bt_mode") || hd_rumble_is_global_trigger_opt(o->key))
                continue;
            if (o->tier != 0 || (o->devices & dev) == 0 || (o->devices & 15) == 15) continue;
            hd_rumble_option_row(i, scope_id, dev, active_dev, active_link, master_off, master_note);
        }
    }
}

static bool hd_rumble_has_dev_basic(int opt_n, uint32_t dev) {
    if (dev == INPUT_HD_DEV_STEAM || dev == INPUT_HD_DEV_DUALSENSE) return true;
    for (int i = 0; i < opt_n; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble") ||
            !strcmp(o->key, "switch_bt_mode") || hd_rumble_is_global_trigger_opt(o->key))
            continue;
        if (o->tier == 0 && (o->devices & dev) != 0 && (o->devices & 15) != 15) return true;
    }
    return false;
}

static bool hd_rumble_match_dev(const RenHdcOption *o, uint32_t dev_mask, int exact_dev) {
    if (exact_dev == 2) return (o->devices & 15u) == 15u;   // global rows (15 in 0.8.x, 63 in 0.9.x)
    if (exact_dev == 1) return (o->devices & dev_mask) != 0 && (o->devices & 15u) != 15u;
    return (o->devices & dev_mask) != 0;
}

static bool hd_rumble_has_rows(int count, int tier, uint32_t dev_mask, int link_filter, int exact_dev) {
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
        if (exact_dev != 2 && (hd_rumble_is_global_trigger_opt(o->key) ||
                               !strcmp(o->key, "dualsense_speaker_taps") ||
                               !strcmp(o->key, "dualsense_speaker_taps_volume")))
            continue;
        if (o->tier != tier) continue;
        if (!hd_rumble_match_dev(o, dev_mask, exact_dev)) continue;
        if (link_filter >= 0 && o->link != link_filter) continue;
        if (hd_rumble_hidden_by_state(o)) continue;
        return true;
    }
    return false;
}

static void hd_rumble_draw_group(int count, int tier, int scope_id, uint32_t dev_mask, int link_filter,
                                 int exact_dev, uint32_t active_dev, int active_link,
                                 bool master_off, const char *master_note) {
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
        if (exact_dev != 2 && (hd_rumble_is_global_trigger_opt(o->key) ||
                               !strcmp(o->key, "dualsense_speaker_taps") ||
                               !strcmp(o->key, "dualsense_speaker_taps_volume")))
            continue;
        if (o->tier != tier) continue;
        if (!hd_rumble_match_dev(o, dev_mask, exact_dev)) continue;
        if (link_filter >= 0 && o->link != link_filter) continue;
        hd_rumble_option_row(i, scope_id, dev_mask, active_dev, active_link, master_off, master_note);
    }
}

static bool hd_rumble_is_recommended(int count, bool master_on) {
    if (!master_on) return false;
    for (int i = 0; i < count; i++) {
        const RenHdcOption *o = rh_option_at(i);
        if (!hd_rumble_opt_supported(o) || !strcmp(o->key, "enable_hd_rumble")) continue;
        int val = o->def;
        rh_option_get(o->key, &val);
        if (val != o->def) return false;
    }
    return true;
}

static void hd_rumble_draw_dev_advanced(int opt_n, uint32_t dev, uint32_t active_dev, int active_link,
                                        bool master_off, const char *master_note) {
    if (dev == INPUT_HD_DEV_SWITCH) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_SWITCH, 1, 1)) {
            opt_group(UI_MENU_HD_FAM_SWITCH_USB);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_SWITCH, 1, 1, active_dev, active_link,
                                 master_off, master_note);
        }
        int bt_mode_idx = hd_rumble_find_opt(opt_n, "switch_bt_mode");
        if (bt_mode_idx >= 0 || hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_SWITCH, 2, 1)) {
            opt_group(UI_MENU_HD_FAM_SWITCH_BT);
            if (bt_mode_idx >= 0) {
                hd_rumble_option_row(bt_mode_idx, 3, INPUT_HD_DEV_SWITCH, active_dev, active_link,
                                     master_off, master_note);
            }
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_SWITCH, 2, 1, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_DUALSENSE) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_DUALSENSE, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_DUALSENSE);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_DUALSENSE, -1, 1, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_XBOX) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_XBOX, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_XBOX);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_XBOX, -1, 1, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_DS4) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_DS4, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_DS4);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_DS4, -1, 1, active_dev, active_link,
                                 master_off, master_note);
        }
    } else if (dev == INPUT_HD_DEV_FLYDIGI) {
        if (hd_rumble_has_rows(opt_n, 1, INPUT_HD_DEV_FLYDIGI, -1, 1)) {
            opt_group(UI_MENU_HD_FAM_FLYDIGI);
            hd_rumble_draw_group(opt_n, 1, 3, INPUT_HD_DEV_FLYDIGI, -1, 1, active_dev, active_link,
                                 master_off, master_note);
        }
    }
}

static void rows_hd_rumble(float scale) {
    bool dll_ok = input_hd_available() != 0;
    int opt_n = dll_ok ? rh_option_count() : 0;
    dll_ok = (dll_ok && opt_n > 0);
    const char *hd_status_raw = input_hd_status();
    char hd_status_loc[192];
    const char *hd_status = hd_rumble_localize_status(hd_status_raw, hd_status_loc, sizeof hd_status_loc);
    bool master_on = dll_ok && cfg_bool("TOTK_HD_RUMBLE") != 0;
    const char *master_note = menu_text(UI_MENU_OFF);

    if (!dll_ok) opt_disable_next_text(hd_status);
    if (opt_toggle("TOTK_HD_RUMBLE", UI_MENU_HD_RUMBLE, UI_MENU_HD_RUMBLE_DESC)) {
        input_hd_set_enabled(cfg_bool("TOTK_HD_RUMBLE"));
        opt_focus_key("TOTK_HD_RUMBLE");
    }
    if (opt_button("##hd_test_rumble", UI_MENU_HD_TEST, UI_MENU_HD_TEST_DESC)) {
        input_hd_test_rumble();
    }

    if (!master_on) {
        rows_standard_rumble();
        opt_text_str(hd_status, false);
        return;
    }

    uint32_t active_dev = 0;
    int active_link = INPUT_HD_LINK_NONE;
    char pad_name[128] = "";
    input_hd_pad_info(&active_dev, &active_link, pad_name, sizeof pad_name);
    uint32_t connected_devs = input_hd_connected_devs() | active_dev;

    // RenHDrum's global Intensity & Lift weak rumble sliders act as the primary strength/lift controls at the top.
    if (hd_rumble_has_rows(opt_n, 1, 15, -1, 2)) {
        hd_rumble_draw_group(opt_n, 1, 0, 15, -1, 2, active_dev, active_link, false, master_note);
    }

    // Global Trigger rumble + hidden-when-off Trigger strength / Trigger sensitivity directly below Lift weak rumble.
    int trig_rumble_idx = hd_rumble_find_opt(opt_n, "xbox_trigger_rumble");
    int trig_str_idx = hd_rumble_find_opt(opt_n, "trigger_strength");
    int trig_sens_idx = hd_rumble_find_opt(opt_n, "trigger_sensitivity");
    int trig_rumble_on = 1;
    if (trig_rumble_idx >= 0) {
        rh_option_get("xbox_trigger_rumble", &trig_rumble_on);
        hd_rumble_option_row(trig_rumble_idx, 0, 0, active_dev, active_link, false, master_note);
    }
    if ((trig_str_idx >= 0 || trig_sens_idx >= 0) && (trig_rumble_on || opt_filter_active() || opt_count_only())) {
        int trig_str_val = 100;
        if (trig_str_idx >= 0) rh_option_get("trigger_strength", &trig_str_val);
        opt_indent(1);
        if (trig_str_idx >= 0) {
            hd_rumble_option_row(trig_str_idx, 0, 0, active_dev, active_link, false, master_note);
        }
        if (trig_sens_idx >= 0 && ((trig_rumble_on && trig_str_val > 0) || opt_filter_active() || opt_count_only())) {
            hd_rumble_option_row(trig_sens_idx, 0, 0, active_dev, active_link, false, master_note);
        }
        opt_indent(0);
    }

    char status_buf[192];
    if (active_dev != 0 && !input_hd_active() &&
        !strcmp(hd_status_raw, "No controller HD Rumble supports: normal rumble")) {
        snprintf(status_buf, sizeof status_buf, menu_text(UI_MENU_HD_STATUS_CONNECTED_STD),
                 pad_name[0] ? pad_name : "Controller",
                 menu_text(active_link == INPUT_HD_LINK_BT ? UI_MENU_HD_LINK_BT : UI_MENU_HD_LINK_USB));
        hd_status = status_buf;
    }
    opt_text_str(hd_status, false);
    opt_text(UI_MENU_HD_CREDIT, false);

    // Normal Controls UI: show only the currently active controller section.
    static const struct { uint32_t dev; UiTextId title; } families[] = {
        {INPUT_HD_DEV_DUALSENSE, UI_MENU_HD_FAM_DUALSENSE},
        {INPUT_HD_DEV_SWITCH, UI_MENU_HD_FAM_SWITCH},
        {INPUT_HD_DEV_XBOX, UI_MENU_HD_FAM_XBOX},
        {INPUT_HD_DEV_DS4, UI_MENU_HD_FAM_DS4},
        {INPUT_HD_DEV_FLYDIGI, UI_MENU_HD_FAM_FLYDIGI},
        {INPUT_HD_DEV_STEAM, UI_MENU_HD_FAM_STEAM},
    };
    if (active_dev != 0 && hd_rumble_has_dev_basic(opt_n, active_dev)) {
        char card_hdr[192];
        snprintf(card_hdr, sizeof card_hdr, "%s (%s)", pad_name[0] ? pad_name : "Controller",
                 menu_text(active_link == INPUT_HD_LINK_BT ? UI_MENU_HD_LINK_BT : UI_MENU_HD_LINK_USB));
        opt_group_text(card_hdr);
        hd_rumble_draw_dev_basic(opt_n, active_dev, 1, active_dev, active_link, false, master_note);
    } else if (active_dev == 0) {
        opt_text(UI_MENU_HD_NO_CONTROLLER, false);
    }

    ImGui::Dummy(ImVec2(0, 4 * scale));
    const ImGuiStyle &st = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_Header, st.Colors[ImGuiCol_Button]);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, st.Colors[ImGuiCol_ButtonHovered]);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, st.Colors[ImGuiCol_ButtonActive]);

    if (ImGui::CollapsingHeader(menu_text(UI_MENU_HD_OTHER))) {
        for (int pass = 0; pass < 2; pass++) {
            for (const auto &f : families) {
                if (f.dev == active_dev) continue;
                bool is_conn = (connected_devs & f.dev) != 0;
                if ((pass == 0) != is_conn) continue;
                if (!hd_rumble_has_dev_basic(opt_n, f.dev)) continue;
                opt_group(f.title);
                hd_rumble_draw_dev_basic(opt_n, f.dev, 2, 0, INPUT_HD_LINK_NONE, false, master_note);
            }
        }
    }

    if (ImGui::CollapsingHeader(menu_text(UI_MENU_HD_ADVANCED))) {
        bool rec = hd_rumble_is_recommended(opt_n, true);
        if (opt_button("##hd_reset", UI_MENU_HD_RESET, UI_MENU_HD_RESET_DESC,
                       menu_text(rec ? UI_MENU_HD_RECOMMENDED : UI_MENU_HD_CUSTOM))) {
            rh_option_reset();
            cfg_set("TOTK_HD_RUMBLE", "1");
            opt_save_soon();
        }
        if (active_dev != 0) {
            hd_rumble_draw_dev_advanced(opt_n, active_dev, active_dev, active_link, false, master_note);
        }
        for (int pass = 0; pass < 2; pass++) {
            for (const auto &f : families) {
                if (f.dev == active_dev) continue;
                bool is_conn = (connected_devs & f.dev) != 0;
                if ((pass == 0) != is_conn) continue;
                hd_rumble_draw_dev_advanced(opt_n, f.dev, 0, INPUT_HD_LINK_NONE, false, master_note);
            }
        }
    }

    ImGui::PopStyleColor(3);
}
#else
static void rows_hd_rumble(float) { rows_standard_rumble(); }
#endif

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

    opt_group(UI_MENU_GROUP_HD_RUMBLE);
    rows_hd_rumble(scale);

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
    row_walk_key();
    opt_indent(1);
    opt_slider("TOTK_WALK_SCALE", UI_MENU_WALK_SCALE, 0.2f, 0.9f, UI_MENU_WALK_SCALE_DESC, 0.01f, "%.2f");
    opt_indent(0);

    // 3. Shortcuts
    rows_shortcuts();

    // 4. Button Remapping
    binds_rows(scale);
}
