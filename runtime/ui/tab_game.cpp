// Game tab: Language & System, Port Features (Quick Save, Save History, Exit to Desktop, Free Camera, Gameplay Tweaks),
// Profiles & Updates.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imgui.h"
#include "ui/binds_page.h"
#include "ui/menu.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"
#include "ui/updates.h"

extern "C" {
#include "cfg.h"
#include "fs.h"
#include "input.h"
#include "input_map.h"
#include "save_profiles.h"
#include "ui_text.h"
extern const int rt_game_version;
int playtime_get(uint64_t *total_s, uint64_t *session_s);
}

static const char *const kGameKeys[] = {
    "LANG", "MENU_LANG", "OPERATION_MODE", "ASSUME_FOCUS", "DISCORD_RPC",
    "QUICKSAVE", "QUICKSAVE_KEY", "QUICKLOAD_KEY", "MANUAL_SAVE_HISTORY", "NATIVE_SAVE_HISTORY",
    "EXIT_BUTTONS",
    "FREECAM_PATCH", "FREECAM_PAD", "FREECAM_KEY",
    "GAMEPLAY_TWEAKS_ENABLED", "GAMEPLAY_ULTRAHAND_ROTATE", "GAMEPLAY_ULTRAHAND_C_AXIS",
    "GAMEPLAY_ROTATION_SENSITIVITY", "GAMEPLAY_ULTRAHAND_DISTANCE", "GAMEPLAY_DISTANCE_SENSITIVITY",
    "GAMEPLAY_WEAPON_WHEEL", "GAMEPLAY_WEAPON_SENSITIVITY", "GAMEPLAY_ITEM_WHEEL",
    "GAMEPLAY_ITEM_SENSITIVITY", "GAMEPLAY_ITEM_AD", "GAMEPLAY_MAP_ZOOM", "GAMEPLAY_MAP_ZOOM_SENSITIVITY",
};

int tab_game_keys(const char *const **out) {
    *out = kGameKeys;
    return (int)(sizeof kGameKeys / sizeof *kGameKeys);
}

static void row_game_lang(void) {
    UiGameLang langs[16];
    int n = ui_text_game_langs(rt_game_version, langs, 16);
    const char *vals[17], *names[17];
    vals[0] = "";
    names[0] = menu_text(UI_MENU_GAME_LANG_AUTO);
    const char *now = cfg_value("TOTK_LANG");
    int cur = *now ? -1 : 0;
    for (int i = 1; i <= n; i++) {
        vals[i] = langs[i - 1].code;
        names[i] = menu_text(langs[i - 1].name);
        if (*now && !strcmp(now, vals[i])) cur = i;
    }
    for (int i = 1; i <= n && *now && cur < 0; i++)
        if (!strcmp(ui_text_lang(now), ui_text_lang(vals[i]))) cur = i;
    opt_choice_list("TOTK_LANG", UI_MENU_GAME_LANG, vals, names, n + 1, UI_MENU_GAME_LANG_DESC, cur);
}

static void row_quicksave_keys(void) {
    static char note[2][64];
    binds_key_row("TOTK_QUICKSAVE_KEY", UI_MENU_QUICKSAVE_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  menu_key_taken_note("TOTK_QUICKSAVE_KEY", note[0], sizeof note[0]) ? note[0] : nullptr);
    binds_key_row("TOTK_QUICKLOAD_KEY", UI_MENU_QUICKLOAD_KEY, UI_MENU_QUICKSAVE_KEY_DESC,
                  menu_key_taken_note("TOTK_QUICKLOAD_KEY", note[1], sizeof note[1]) ? note[1] : nullptr);
}

static SavePoint *g_points;   // the snapshot the popup shows
static int g_point_count, g_point = -1;
static bool g_open_history, g_history_busy;

static void rows_save_history(void) {
    if (!history_supported()) return;
    opt_toggle("TOTK_MANUAL_SAVE_HISTORY", UI_KEEP_HISTORY, UI_KEEP_HISTORY_DESC);
    opt_toggle("TOTK_NATIVE_SAVE_HISTORY", UI_NATIVE_HISTORY, UI_NATIVE_HISTORY_DESC);
    if (menu_mode() == MENU_CONFIG) return;   // no game runs that could load a checkpoint
    if (opt_button("##history", UI_HISTORY, UI_HISTORY_DESC, fs_history_error() ? menu_text(UI_HISTORY_ERROR) : "")) {
        free(g_points);
        g_point_count = fs_history_list(&g_points);
        g_point = -1;
        g_history_busy = false;
        g_open_history = true;
    }
}

bool tab_game_after_page(void) {
    static bool focus_cancel;
    bool loading = false;
    if (g_open_history) {
        g_open_history = false;
        ImGui::OpenPopup("##checkpoints");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(.5f, .5f));
    if (!ImGui::BeginPopupModal("##checkpoints", nullptr,
                                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) return false;
    g_modal = true;
    ImGui::TextUnformatted(menu_text(UI_HISTORY));
    ImGui::Separator();
    if (fs_history_error()) ImGui::TextColored(ImVec4(1, .6f, .3f, 1), "%s", menu_text(UI_HISTORY_ERROR));
    if (focus_cancel) ImGui::SetKeyboardFocusHere(), focus_cancel = false;
    bool back = ImGui::Button(menu_text(UI_MENU_RESET_NO)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
    if (g_point < 0) {
        if (!g_point_count) ImGui::TextUnformatted(menu_text(UI_HISTORY_EMPTY));
        else if (ImGui::BeginListBox("##times", ImVec2(24 * ImGui::GetFontSize(), 10 * ImGui::GetTextLineHeightWithSpacing()))) {
            ImGuiListClipper clip;
            clip.Begin(g_point_count);
            while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                ImGui::PushID(i);
                char row[96];
                if (g_points[i].play_seconds >= 0) {
                    char play[48];
                    snprintf(play, sizeof play, menu_text(UI_MENU_PLAY_TIME_HM),
                             (unsigned long long)(g_points[i].play_seconds / 3600),
                             (unsigned)(g_points[i].play_seconds % 3600 / 60));
                    snprintf(row, sizeof row, "%s   %s", g_points[i].label, play);
                } else {
                    snprintf(row, sizeof row, "%s", g_points[i].label);
                }
                if (ImGui::Selectable(row)) {
                    g_point = i;
                    focus_cancel = true;
                }
                ImGui::PopID();
            }
            ImGui::EndListBox();
        }
        if (back) ImGui::CloseCurrentPopup();
    } else {
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_HISTORY_LOAD))) {
            g_history_busy = !history_load(g_points[g_point].name);
            if (!g_history_busy) {
                ImGui::CloseCurrentPopup();
                loading = true;
            }
        }
        ImGui::TextUnformatted(g_points[g_point].label);
        if (g_points[g_point].play_seconds >= 0) {
            char play[48];
            snprintf(play, sizeof play, menu_text(UI_MENU_PLAY_TIME_HM),
                     (unsigned long long)(g_points[g_point].play_seconds / 3600),
                     (unsigned)(g_points[g_point].play_seconds % 3600 / 60));
            ImGui::Text("%s: %s", menu_text(UI_MENU_PLAY_TIME), play);
        }
        ImGui::TextUnformatted(menu_text(UI_HISTORY_WARN));
        if (g_history_busy) ImGui::TextUnformatted(menu_text(UI_HISTORY_BUSY));
        if (back) g_point = -1, g_history_busy = false;
    }
    ImGui::EndPopup();
    return loading;
}

static void rows_freecam(void) {
    UiTextId why = rt_game_version != 143 ? UI_MENU_FREECAM_PAD_V143 : UI_MENU_FREECAM_OFF_NOTE;
    if (rt_game_version != 143) opt_disable_next(UI_MENU_FREECAM_PAD_V143);
    opt_toggle("TOTK_FREECAM_PATCH", UI_MENU_FREECAM, UI_MENU_FREECAM_DESC);
    if (!cfg_bool("TOTK_FREECAM_PATCH") && !opt_filter_active() && !opt_count_only()) return;
    opt_indent(1);
    static const char *const combos[] = {"zl+zr+lstick", "zl+zr+rstick", "l+r+lstick", "l+r+rstick", "none"};
    static const int pads[][3] = {{PAD_ZL, PAD_ZR, PAD_LSTICK}, {PAD_ZL, PAD_ZR, PAD_RSTICK},
                                  {PAD_L, PAD_R, PAD_LSTICK}, {PAD_L, PAD_R, PAD_RSTICK}};
    enum { N = sizeof combos / sizeof *combos };
    static char shown[N - 1][128];
    const char *names[N];
    for (int i = 0; i < N - 1; i++) {
        snprintf(shown[i], sizeof shown[i], "%s + %s + %s", binds_pad_label(pads[i][0]), binds_pad_label(pads[i][1]),
                 binds_pad_label(pads[i][2]));
        names[i] = shown[i];
    }
    names[N - 1] = menu_text(UI_MENU_OFF);
    if (rt_game_version != 143 || (!freecam_available() && menu_mode() == MENU_IN_GAME)) opt_disable_next(why);
    opt_choice_list("TOTK_FREECAM_PAD", UI_MENU_FREECAM_PAD, combos, names, N, UI_MENU_FREECAM_PAD_DESC);
    static char note[64];
    const char *knote = (freecam_available() || menu_mode() == MENU_CONFIG)
                            ? (menu_key_taken_note("TOTK_FREECAM_KEY", note, sizeof note) ? note : nullptr)
                            : menu_text(why);
    binds_key_row("TOTK_FREECAM_KEY", UI_MENU_FREECAM_KEY, UI_MENU_FREECAM_KEY_DESC, knote);
    opt_indent(0);
}

static void rows_gameplay_tweaks(void) {
    opt_toggle("TOTK_GAMEPLAY_TWEAKS_ENABLED", UI_MENU_GAMEPLAY_TWEAKS_ENABLED, UI_MENU_GAMEPLAY_TWEAKS_ENABLED_DESC);
    if (!cfg_bool("TOTK_GAMEPLAY_TWEAKS_ENABLED") && !opt_filter_active() && !opt_count_only()) return;
    opt_indent(1);
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_ROTATE", UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE, UI_MENU_GAMEPLAY_ULTRAHAND_ROTATE_DESC);
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_C_AXIS", UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS, UI_MENU_GAMEPLAY_ULTRAHAND_C_AXIS_DESC);
    opt_slider("TOTK_GAMEPLAY_ROTATION_SENSITIVITY", UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ROTATION_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ULTRAHAND_DISTANCE", UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE, UI_MENU_GAMEPLAY_ULTRAHAND_DISTANCE_DESC);
    opt_slider("TOTK_GAMEPLAY_DISTANCE_SENSITIVITY", UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_DISTANCE_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_WEAPON_WHEEL", UI_MENU_GAMEPLAY_WEAPON_WHEEL, UI_MENU_GAMEPLAY_WEAPON_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_WEAPON_SENSITIVITY", UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_WEAPON_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_WHEEL", UI_MENU_GAMEPLAY_ITEM_WHEEL, UI_MENU_GAMEPLAY_ITEM_WHEEL_DESC);
    opt_slider("TOTK_GAMEPLAY_ITEM_SENSITIVITY", UI_MENU_GAMEPLAY_ITEM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_ITEM_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_toggle("TOTK_GAMEPLAY_ITEM_AD", UI_MENU_GAMEPLAY_ITEM_AD, UI_MENU_GAMEPLAY_ITEM_AD_DESC);
    opt_toggle("TOTK_GAMEPLAY_MAP_ZOOM", UI_MENU_GAMEPLAY_MAP_ZOOM, UI_MENU_GAMEPLAY_MAP_ZOOM_DESC);
    opt_slider("TOTK_GAMEPLAY_MAP_ZOOM_SENSITIVITY", UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY, 0.25f, 4.0f,
               UI_MENU_GAMEPLAY_MAP_ZOOM_SENSITIVITY_DESC, 0.05f, "%.2fx");
    opt_indent(0);
}

static void row_play_time(void) {
    uint64_t total, session;
    if (!playtime_get(&total, &session)) return;
    char value[64], run[64], note[96];
    snprintf(value, sizeof value, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(total / 3600),
             (unsigned)(total / 60 % 60));
    snprintf(run, sizeof run, menu_text(UI_MENU_PLAY_TIME_HM), (unsigned long long)(session / 3600),
             (unsigned)(session / 60 % 60));
    snprintf(note, sizeof note, menu_text(UI_MENU_PLAY_TIME_SESSION), run);
    opt_text_row("##play_time", menu_text(UI_MENU_PLAY_TIME), value, note, menu_text(UI_MENU_PLAY_TIME_DESC), false);
}

static void update_card(const updates::State &u, float scale) {
    if (opt_filter_active() || opt_count_only() || u.phase == updates::Idle) return;
    bool available = u.phase == updates::Available;
    bool busy = u.phase == updates::Downloading || u.phase == updates::Ready;
    bool saving = available && fs_save_busy();
    char details[5120];
    if (available)
        snprintf(details, sizeof details, "%s\n\n%s%s%s", menu_text(UI_MENU_UPDATE_WARNING),
                 *u.notes ? menu_text(UI_MENU_UPDATE_NOTES) : "", *u.notes ? "\n\n" : "", u.notes);
    else
        snprintf(details, sizeof details, "%s", menu_text(u.phase == updates::Failed ? UI_MENU_UPDATE_FAILED :
                 u.phase == updates::Current ? UI_MENU_UPDATE_CURRENT : UI_MENU_UPDATE_DESC));

    const ImGuiStyle &style = ImGui::GetStyle();
    const float pad = 14 * scale, gap = style.ItemSpacing.x, fs = ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x, inner = width - 2 * pad;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    char status[256];
    if (available) snprintf(status, sizeof status, menu_text(UI_MENU_UPDATE_AVAILABLE), u.version);
    else snprintf(status, sizeof status, "%s", menu_text(busy ? UI_MENU_UPDATE_DOWNLOAD :
        u.phase == updates::Checking ? UI_MENU_UPDATE_CHECKING :
        u.phase == updates::Current ? UI_MENU_UPDATE_CURRENT : UI_MENU_UPDATES));
    const float title_h = ImGui::CalcTextSize(status, nullptr, false, inner).y;
    const float height = title_h + ImGui::GetFrameHeight() + 2 * pad;
    const ImVec2 q(p.x + width, p.y + height);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const ImU32 gold = IM_COL32(220, 184, 108, 255);
    dl->AddRectFilled(p, q, available ? IM_COL32(220, 184, 108, 20) : IM_COL32(255, 255, 255, 7), 9 * scale);
    dl->AddRect(p, q, available ? IM_COL32(220, 184, 108, 165) : IM_COL32(255, 255, 255, 32), 9 * scale);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(p.x + pad, p.y + pad * 0.7f),
                available ? gold : ImGui::GetColorU32(ImGuiCol_Text), status, nullptr, inner);
    ImGui::BeginGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x + pad, p.y + title_h + 1.3f * pad));
    if (busy) {
        ImGui::ProgressBar(u.percent / 100.f, ImVec2(inner, 0));
    } else {
        const char *action = menu_text(available ? UI_MENU_UPDATE_INSTALL : UI_MENU_UPDATE_CHECK);
        const float button = fminf(inner * 0.55f, fmaxf(fs * 6, ImGui::CalcTextSize(action).x + 2 * pad));
        const char *channels[] = {menu_text(UI_MENU_UPDATE_STABLE), menu_text(UI_MENU_UPDATE_PREVIEW)};
        int channel = u.preview;
        ImGui::BeginDisabled(u.phase == updates::Checking);
        ImGui::SetNextItemWidth(inner - button - gap);
        bool changed = ImGui::Combo("##channel", &channel, channels, 2);
        opt_custom_item("##channel", details);
        ImGui::SameLine();
        ImGui::BeginDisabled(saving);
        if (available) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.20f, 0.19f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.26f, 0.25f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.31f, 0.31f, 0.29f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.86f, 0.72f, 0.42f, 0.75f));
        }
        bool clicked = ImGui::Button(action, ImVec2(button, 0));
        if (available) ImGui::PopStyleColor(4);
        opt_custom_item("##install", saving ? menu_text(UI_MENU_RESTART_SAVING) : details);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (changed) updates::check(channel != 0);
        else if (clicked && !available) updates::check(u.preview);
        else if (clicked && cfg_save()) {
            menu_set_installing(true);
            updates::install();
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, q.y));
    ImGui::Dummy(ImVec2(width, 0));
    ImGui::EndGroup();
    opt_custom_item("##updates", details);
}

void tab_game_rows(float scale, const updates::State &u) {
    // 1. Language & System
    opt_group(UI_MENU_GROUP_SYSTEM);
    row_game_lang();
    static const UiTextId langs[] = {UI_MENU_MENU_LANG_AUTO, UI_MENU_LANGNAME_EN, UI_MENU_LANGNAME_RU,
                                     UI_MENU_LANGNAME_PT_BR, UI_MENU_LANGNAME_ZH_HANS, UI_MENU_LANGNAME_DE,
                                     UI_MENU_LANGNAME_FR, UI_MENU_LANGNAME_ES, UI_MENU_LANGNAME_IT,
                                     UI_MENU_LANGNAME_NL, UI_MENU_LANGNAME_JA, UI_MENU_LANGNAME_KO,
                                     UI_MENU_LANGNAME_VI};
    opt_choice("TOTK_MENU_LANG", UI_MENU_MENU_LANG, langs, sizeof langs / sizeof *langs, UI_MENU_MENU_LANG_DESC);
    static const UiTextId mode[] = {UI_MENU_MODE_DOCKED, UI_MENU_MODE_HANDHELD};
    opt_choice("TOTK_OPERATION_MODE", UI_MENU_OPERATION_MODE, mode, 2, UI_MENU_OPERATION_MODE_DESC);
    opt_toggle("TOTK_ASSUME_FOCUS", UI_MENU_ASSUME_FOCUS, UI_MENU_ASSUME_FOCUS_DESC);
    opt_toggle("TOTK_DISCORD_RPC", UI_MENU_DISCORD_RPC, UI_MENU_DISCORD_RPC_DESC);

    // 2. Port Features (moved from Controls)
    opt_group(UI_MENU_GROUP_PORT_FEATURES);
    opt_toggle("TOTK_QUICKSAVE", UI_MENU_QUICKSAVE, UI_MENU_QUICKSAVE_DESC);
    if (cfg_bool("TOTK_QUICKSAVE") || opt_filter_active() || opt_count_only()) {
        opt_indent(1);
        row_quicksave_keys();
        opt_indent(0);
    }
    rows_save_history();
    if (rt_game_version != 143) opt_disable_next(UI_MENU_FREECAM_PAD_V143);
    opt_toggle("TOTK_EXIT_BUTTONS", UI_MENU_EXIT_BUTTONS, UI_MENU_EXIT_BUTTONS_DESC);
    rows_freecam();
    rows_gameplay_tweaks();

    // 3. Profiles & Updates (hide heading when empty)
    int active_profile = save_profile_active();
    uint64_t pt_total = 0, pt_session = 0;
    bool has_playtime = playtime_get(&pt_total, &pt_session) != 0;
    bool has_update = !opt_filter_active() && !opt_count_only() && u.phase != updates::Idle;
    if (active_profile || has_playtime || has_update) {
        opt_group(UI_MENU_GROUP_PROFILES_UPDATES);
        if (active_profile) {
            char player[64];
            snprintf(player, sizeof player, menu_text(UI_MENU_PLAYER), active_profile);
            if (opt_button("##profiles", UI_MENU_SAVE_PROFILE, UI_MENU_SAVE_PROFILE_DESC, player))
                menu_open_restart_popup(false, false, true);
        }
        if (has_playtime) row_play_time();
        if (has_update) update_card(u, scale);
    }
}
