// The Cheats tab of the in-game menu: the cheats of the mods' cheat files (cheats.c), a heading per mod in the Mods
// tab's order, then a row per cheat in file order and a line per group label of the file; a cheat that cannot be
// switched here is greyed out with the reason. While code cheats wait for a rebuild, a row on top restarts the game
// into it.
#include <stdio.h>
#include <string.h>

#include "imgui.h"
#include "ui/option_rows.h"

extern "C" {
#include "cheats.h"
#include "ui_text.h"
}

// The value a cheat's name adds to the heading above it: "2x" of "Run Speed (2x)" under "Run Speed", "Rain" of
// "Weather: Rain" under "Weather". false when the name is not of that form.
static bool choice_value(const char *heading, const char *name, char *out, size_t cap) {
    size_t k = strlen(heading);
    if (!k || strncmp(name, heading, k)) return false;
    const char *v = name + k, *close = strchr(v, ')');
    if (!strncmp(v, ": ", 2) && v[2]) snprintf(out, cap, "%s", v + 2);
    else if (strncmp(v, " (", 2) || !close || name[strlen(name) - 1] != ')') return false;
    else if (!close[1]) snprintf(out, cap, "%.*s", (int)(close - v - 2), v + 2);
    else snprintf(out, cap, "%s", v + 1);   // "(2x) (hold A)": more than one bracket stays as written
    return true;
}

// A heading followed by two or more cheats named "<heading> (<value>)" or "<heading>: <value>" is one setting: a row
// < Off / value / ... > that keeps at most one of them on. Returns how many cheats it took, 0 when heading i is plain
// text or one of them cannot be switched (their own rows then say why).
static int choice_row(int i) {
    static char value[256], desc[768], buttons[192];
    const CheatInfo *h = cheats_info(i);
    int n = 0, cur = 0;   // cur: 0 off, else the cheat i + cur
    for (const CheatInfo *c; (c = cheats_info(i + n + 1)) && !strcmp(c->mod, h->mod) && c->kind != CHEAT_HEADING &&
                             choice_value(h->name, c->name, value, sizeof value); n++) {
        if (c->kind != CHEAT_CODE && c->kind != CHEAT_KEY && c->kind != CHEAT_DATA) return 0;
        // several on (switched on before they were a group): the first code cheat acts, the last data cheat
        if (cheats_on(i + n + 1) && (!cur || c->kind == CHEAT_DATA)) cur = n + 1;
    }
    if (n < 2) return 0;
    const CheatInfo *c = cheats_info(i + (cur ? cur : 1));
    snprintf(desc, sizeof desc, menu_text(c->kind == CHEAT_KEY    ? UI_MENU_CHEAT_KEY_DESC
                                          : c->kind == CHEAT_DATA ? UI_MENU_CHEAT_DATA_DESC
                                                                  : UI_MENU_CHEAT_CODE_DESC),
             cheats_buttons(c->buttons, buttons, sizeof buttons));
    if (cur) choice_value(h->name, c->name, value, sizeof value);
    else snprintf(value, sizeof value, "%s", menu_text(UI_MENU_OFF));
    int step = opt_text_row(cheats_info(i + 1)->key, h->name, value, NULL, desc, false, true);
    int to = step == 2 ? (cur + 1) % (n + 1) : cur + step;   // A / click goes round, left / right stop at the ends
    if (step && to >= 0 && to <= n) {
        for (int k = 1; k <= n; k++)
            if (k != to && cheats_on(i + k)) cheats_set(i + k, 0);
        if (to) cheats_set(i + to, 1);
        opt_save_soon();
    }
    return n;
}

// Returns true when "Rebuild the game now" was chosen: the menu then asks to restart (ui/menu.cpp restart_confirm).
bool tab_cheats_rows(float scale) {
    (void)scale;
    static char line[512], desc[768], buttons[192];
    int n = cheats_count();
    if (!n) {
        snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_NONE), cheats_file()[0] ? cheats_file() : "<build id>.txt");
        opt_text_str(line);
        return false;
    }
    bool rebuild =
        cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC);
    for (int i = 0; i < n; i++) {
        const CheatInfo *c = cheats_info(i);
        if (!i || strcmp(c->mod, cheats_info(i - 1)->mod)) {
            int listed = 0;
            for (int j = i; j < n && !strcmp(cheats_info(j)->mod, c->mod); j++)
                listed += cheats_info(j)->kind != CHEAT_HEADING;
            snprintf(line, sizeof line, menu_text(UI_MENU_CHEATS_MOD), c->mod, listed);
            opt_group_text(line);
        }
        UiTextId text = UI_MENU_CHEAT_CODE_DESC;
        switch (c->kind) {
        case CHEAT_HEADING:
            if (int took = choice_row(i)) {
                i += took;
                const CheatInfo *end = cheats_info(i + 1);   // a folder's closing line repeats its name
                if (end && end->kind == CHEAT_HEADING && !strcmp(end->name, c->name)) i++;
                continue;
            }
            if (!strstr(c->name, "TID=")) opt_text_str(c->name);   // the file's title line only names the game
            continue;
        case CHEAT_CODE: break;
        case CHEAT_KEY: text = UI_MENU_CHEAT_KEY_DESC; break;
        case CHEAT_DATA: text = UI_MENU_CHEAT_DATA_DESC; break;
        case CHEAT_MASTER: text = UI_MENU_CHEAT_MASTER_DESC, opt_disable_next(UI_MENU_CHEAT_MASTER); break;
        case CHEAT_RESTORE: text = UI_MENU_CHEAT_RESTORE_DESC, opt_disable_next(UI_MENU_CHEAT_RESTORE); break;
        case CHEAT_REBUILD: text = UI_MENU_CHEAT_REBUILD_DESC, opt_disable_next(UI_MENU_CHEAT_REBUILD); break;
        case CHEAT_UNSUPPORTED:
            text = UI_MENU_CHEAT_UNSUPPORTED_DESC, opt_disable_next(UI_MENU_CHEAT_UNSUPPORTED);
            break;
        }
        if (c->kind == CHEAT_KEY)
            snprintf(desc, sizeof desc, menu_text(text), cheats_buttons(c->buttons, buttons, sizeof buttons));
        else if (c->kind == CHEAT_UNSUPPORTED)
            snprintf(desc, sizeof desc, "%s %s", menu_text(text), c->note);
        else
            snprintf(desc, sizeof desc, "%s", menu_text(text));
        if (opt_toggle_text(c->key, c->name, desc, cheats_on(i) != 0)) {
            cheats_set(i, !cheats_on(i));
            opt_save_soon();
        }
    }
    return rebuild;
}

extern "C" bool tab_cheats(float scale) {
    opt_begin("##cheats", scale);
    bool rebuild = tab_cheats_rows(scale);
    opt_end();
    return rebuild;
}
