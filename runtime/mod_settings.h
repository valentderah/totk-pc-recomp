// Settings a mod's plugin declares (mod_settings.c): <mod>/settings.ini names them, the Mods tab of the menu shows a
// row for each under the mod's own, totk.ini [mod_settings] keeps the player's choice (modset_<id>), and the plugin
// reads it from its exported 32-bit word totk_setting_<id>. docs/mods.md has the file's format for mod authors.
#pragma once
#include <stdint.h>

#include "mods.h"

#define MOD_SETTING_VALUES 16
#define MOD_SETTING_LANGS 16
typedef struct {
    const char *lang;    // a catalog language (ui_text.h); "" for the text without one, which every setting has
    const char *label, *desc;                // NULL: not translated
    const char *names[MOD_SETTING_VALUES];   // of a choice; names[0] NULL: not translated
} ModSettingText;
typedef struct {
    char key[64];        // its totk.ini key with the prefix, "TOTK_MODSET_<ID>"
    ModSettingText text[MOD_SETTING_LANGS];
    int ntext;
    int mod;             // ModInfo.id
    int toggle;          // off / on; otherwise a choice of names[]
    int n, def, now;     // number of values; the default's and the current value's index
    int32_t values[MOD_SETTING_VALUES];
} ModSetting;

// Reads the settings of the mods in use and stores their values into the plugins' words. After mods_exefs_switch:
// the plugins are loaded and relocated, and no game or plugin code has run.
void mod_settings_init(void);
// The same without the plugins, which --config does not load: the settings of the mods switched on, for the menu to show
// and write to totk.ini. Again after mods_rescan and after a mod's switch; earlier ModSetting pointers end with it.
void mod_settings_list(void);
int mod_settings_count(void);
// 1 when the mod says that its settings switch it off (has_disabled_state = 1) and has settings in use: the menu then needs
// no switch for the mod itself.
int mod_settings_can_disable(const ModInfo *m);
const ModSetting *mod_settings_at(int i);
// In lang, or the setting's own text where it has none for lang. name: of a choice's value, by its index.
const char *mod_setting_label(const ModSetting *s, const char *lang);
const char *mod_setting_desc(const ModSetting *s, const char *lang);
const char *mod_setting_name(const ModSetting *s, int value, const char *lang);
void mod_settings_set(int i, int value);   // the menu: value is an index; it reaches the plugin at once
// --probe-mods: as mod_settings_init, with find naming the word of a mod's setting (0: its plugin has none). find NULL:
// mod_settings_list.
void mod_settings_load(uint64_t (*find)(const ModInfo *m, const char *symbol));
