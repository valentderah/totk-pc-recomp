// Internal declarations shared by runtime/ui/menu.cpp and its per-tab files (tab_*.cpp, cheats_tab.cpp).
#pragma once
#include <stdint.h>

extern "C" {
#include "stats.h"
#include "ui_text.h"
}

namespace updates { struct State; }

// Tab order shown in the left vertical sidebar (TAB_CHEATS, TAB_AMIIBO and TAB_ACHIEVEMENTS are hidden in MENU_CONFIG).
enum {
    TAB_GAME,
    TAB_ACHIEVEMENTS,
    TAB_SCREEN,
    TAB_SOUND,
    TAB_CONTROLS,
    TAB_MODS,
    TAB_CHEATS,
    TAB_AMIIBO,
    TAB_ADVANCED,
    TAB_COUNT
};

// Shared state and helpers owned by menu.cpp
extern bool g_modal;
bool menu_save_busy(void);
bool menu_installing(void);
void menu_set_installing(bool on);
void menu_go_to(int tab, const char *key);
void menu_open_restart_popup(bool rebuild, bool footer = false, bool profiles = false);
void menu_request_reset_all(void);
const char *menu_present_name(const char *mode);
const char *menu_present_note(void);
int menu_gpu_count(void);
const char *menu_gpu_name(int i);
int menu_folders_missing(void);
int menu_folders_state(int need);
void menu_folders_retry(const char *id, int need);
void menu_action_done(uint64_t &until, int &result, bool ok);
const char *menu_action_value(uint64_t until, int result, UiTextId done_text);
int menu_key_taken_note(const char *setting, char *note, size_t size);   // returns 1 when note was filled

// Per-tab row renderers (called inside an outer opt_begin / opt_end frame; compatible with opt_set_filter and
// opt_set_count_only). Each tab that supports "Reset section" also exposes its TOTK_* key names without the prefix.
void tab_screen_rows(float scale);
int tab_screen_keys(const char *const **out);
void tab_screen_color_tick(void);

void tab_sound_rows(float scale);
int tab_sound_keys(const char *const **out);

void tab_controls_rows(float scale);
int tab_controls_keys(const char **out, int max_out);   // copies into caller buffer using binds_setting_keys

void tab_game_rows(float scale, const updates::State &u);
int tab_game_keys(const char *const **out);

void tab_mods_rows(float scale);
void tab_mods_after_page(void);

void tab_cheats_toolbar(float scale);
bool tab_cheats_rows(float scale);   // returns true when "Rebuild the game now" was pressed

void tab_advanced_rows(float scale);
int tab_advanced_keys(const char *const **out);

void tab_achievements(float scale);
int ach_title_text(const StatsView *s, const StatsAch *a, char *out, size_t n);
