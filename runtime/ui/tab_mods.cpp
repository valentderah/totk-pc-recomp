// Mods tab (user mods only; built-in high-FPS fixes live in Advanced).
// Shows a conflict banner when RomFS mods overlap, action bar (+ Add mod dropdown, Open mods/),
// search-compatible mod rows (reordering disabled while searching), async mod install with overwrite confirmation,
// mod deletion in --config, and a tip callout with GameBanana and TKMM links.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "imgui.h"
#include "ui/menu.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "cheats.h"
#include "folder_pick.h"
#include "mod_install.h"
#include "mods.h"
#include "platform/platform.h"
#include "ui_text.h"
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
}

static struct {
    PlatMutex lock;
    bool busy;                 // dialog open or worker running
    char pick_path[2048];
    bool need_overwrite_ask;   // open overwrite modal on main thread
    ModInstallPlan plan;
    char status_text[512];
    bool status_is_err;
    uint64_t status_until;
    bool need_rescan;
} g_inst = {PLAT_MUTEX_INIT};

static char g_delete_name[256];
static bool g_open_delete_modal;
static bool g_open_overwrite_modal;

static void set_status(const char *msg, bool err, uint64_t ms = 6000) {
    plat_mutex_lock(&g_inst.lock);
    snprintf(g_inst.status_text, sizeof g_inst.status_text, "%s", msg);
    g_inst.status_is_err = err;
    g_inst.status_until = plat_now_ns() + ms * 1000000ull;
    plat_mutex_unlock(&g_inst.lock);
}

static const char *status_error_text(ModInstallStatus st) {
    switch (st) {
    case MOD_INST_UNSUPPORTED_ARCHIVE: return menu_text(UI_MENU_MODS_ERR_ARCHIVE);
    case MOD_INST_NEEDS_TKMM: return menu_text(UI_MENU_MODS_ERR_TKMM);
    case MOD_INST_EMPTY: return menu_text(UI_MENU_MODS_ERR_EMPTY);
    case MOD_INST_UNSAFE: return menu_text(UI_MENU_MODS_ERR_UNSAFE);
    default: return menu_text(UI_MENU_MODS_ERR_FAILED);
    }
}

struct ApplyReq {
    char src[2048];
    char root[2048];
    int overwrite;
};

static void apply_worker(void *arg) {
    ApplyReq *r = (ApplyReq *)arg;
    ModInstallResult res;
    ModInstallStatus st = mod_install_apply(r->src, r->root, r->overwrite, &res);
    plat_mutex_lock(&g_inst.lock);
    if (st == MOD_INST_OK && res.installed > 0) {
        snprintf(g_inst.status_text, sizeof g_inst.status_text,
                 menu_text(menu_mode() == MENU_CONFIG ? UI_MENU_MODS_INSTALL_OK : UI_MENU_MODS_INSTALL_RESTART),
                 res.installed);
        g_inst.status_is_err = false;
        if (menu_mode() == MENU_CONFIG) g_inst.need_rescan = true;
    } else if (st == MOD_INST_OK) {
        snprintf(g_inst.status_text, sizeof g_inst.status_text, "%s", menu_text(UI_MENU_MODS_ERR_FAILED));
        g_inst.status_is_err = true;
    } else {
        snprintf(g_inst.status_text, sizeof g_inst.status_text, "%s", status_error_text(st));
        g_inst.status_is_err = true;
    }
    g_inst.status_until = plat_now_ns() + 6000000000ull;
    g_inst.busy = false;
    plat_mutex_unlock(&g_inst.lock);
    delete r;
}

static void start_apply(const char *src, int overwrite) {
    const char *root = mods_dir();
    if (!root || !root[0]) {
        set_status(menu_text(UI_MENU_MODS_ERR_FAILED), true);
        return;
    }
    ApplyReq *r = new ApplyReq{};
    snprintf(r->src, sizeof r->src, "%s", src);
    snprintf(r->root, sizeof r->root, "%s", root);
    r->overwrite = overwrite;
    plat_mutex_lock(&g_inst.lock);
    g_inst.busy = true;
    snprintf(g_inst.status_text, sizeof g_inst.status_text, "%s", menu_text(UI_MENU_MODS_INSTALLING));
    g_inst.status_is_err = false;
    g_inst.status_until = plat_now_ns() + 60000000000ull;
    plat_mutex_unlock(&g_inst.lock);
    if (!plat_thread_spawn(apply_worker, r, "mod-install", 0)) {
        delete r;
        plat_mutex_lock(&g_inst.lock);
        g_inst.busy = false;
        plat_mutex_unlock(&g_inst.lock);
        set_status(menu_text(UI_MENU_MODS_ERR_FAILED), true);
    }
}

static void probe_worker(void *arg) {
    char *src = (char *)arg;
    ModInstallPlan plan;
    ModInstallStatus st = mod_install_probe(src, mods_dir(), &plan);
    if (st != MOD_INST_OK) {
        plat_mutex_lock(&g_inst.lock);
        g_inst.busy = false;
        plat_mutex_unlock(&g_inst.lock);
        set_status(status_error_text(st), true);
        free(src);
        return;
    }
    if (plan.overwrites > 0) {
        plat_mutex_lock(&g_inst.lock);
        g_inst.plan = plan;
        snprintf(g_inst.pick_path, sizeof g_inst.pick_path, "%s", src);
        g_inst.need_overwrite_ask = true;
        g_inst.busy = false;
        plat_mutex_unlock(&g_inst.lock);
        free(src);
        return;
    }
    ApplyReq *r = new ApplyReq{};
    snprintf(r->src, sizeof r->src, "%s", src);
    snprintf(r->root, sizeof r->root, "%s", mods_dir());
    r->overwrite = 0;
    free(src);
    apply_worker(r);
}

static void on_source_picked(const char *path, void *) {
    if (!path || !path[0]) {
        plat_mutex_lock(&g_inst.lock);
        g_inst.busy = false;
        plat_mutex_unlock(&g_inst.lock);
        return;
    }
    char *copy = strdup(path);
    if (!copy || !plat_thread_spawn(probe_worker, copy, "mod-probe", 0)) {
        free(copy);
        plat_mutex_lock(&g_inst.lock);
        g_inst.busy = false;
        plat_mutex_unlock(&g_inst.lock);
        set_status(menu_text(UI_MENU_MODS_ERR_FAILED), true);
    }
}

static void refresh_mods_list(void) {
    mods_rescan();
    mods_scan();
    if (menu_mode() == MENU_CONFIG) mods_scan_romfs_conflicts();
}

static int count_file_conflicts(void) {
    int count = 0;
    for (int i = 0; i < mods_conflict_count(); i++) {
        const ModConflict *c = mods_conflict_at(i);
        if (c && c->part == MOD_PART_FILES) count++;
    }
    return count;
}

static void build_tags(const ModInfo *m, char *out, size_t cap) {
    out[0] = 0;
    auto add = [&](const char *t) {
        size_t k = strlen(out);
        snprintf(out + k, cap - k, "%s[%s]", k ? " " : "", t);
    };
    if (m->kind & MOD_ROMFS) add("RomFS");
    if (m->kind & MOD_EXEFS) add("ExeFS");
    if (m->kind & MOD_SUBSDK) add("Plugin");
    if (m->kind & MOD_CHEATS) add("Cheats");
    if (m->enabled && (m->overridden || m->problem != MOD_OK)) add("!");
}

struct CalloutLink {
    const char *id;
    const char *label;
    const char *url;
    const char *desc;
};

static void draw_callout(float scale, const char *text, bool warn, const CalloutLink *links = nullptr, int nlinks = 0) {
    const float pad_y = 10 * scale, pad_l = 16 * scale, pad_r = 12 * scale;
    const float stripe_w = 3 * scale;
    const float width = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);

    ImGui::SetCursorScreenPos(ImVec2(p.x + pad_l, p.y + pad_y));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(p.x + width - pad_r);
    ImGui::PushStyleColor(ImGuiCol_Text,
                          warn ? ImVec4(243 / 255.f, 226 / 255.f, 182 / 255.f, 1.f)
                               : ImVec4(205 / 255.f, 203 / 255.f, 196 / 255.f, 1.f));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();

    if (links && nlinks > 0) {
        ImGui::Dummy(ImVec2(0, 4 * scale));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.72f, 0.42f, 0.10f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.72f, 0.42f, 0.22f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.86f, 0.72f, 0.42f, 0.30f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.86f, 0.72f, 0.42f, 0.40f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.92f, 0.80f, 0.52f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10 * scale, 4 * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6 * scale);
        for (int i = 0; i < nlinks; i++) {
            if (i > 0) ImGui::SameLine(0, 8 * scale);
            char blab[192];
            snprintf(blab, sizeof blab, "%s###%s", links[i].label, links[i].id);
            if (ImGui::Button(blab)) plat_open_url(links[i].url);
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            opt_custom_item(links[i].id, links[i].desc);
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(5);
    }

    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    float h = (ImGui::GetItemRectMax().y - p.y) + pad_y;
    ImVec2 q(p.x + width, p.y + h);
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(p, q, warn ? IM_COL32(220, 184, 108, 18) : IM_COL32(255, 255, 255, 7), 8 * scale);
    dl->AddRect(p, q, warn ? IM_COL32(220, 184, 108, 140) : IM_COL32(255, 255, 255, 26), 8 * scale, 0, 1.0f);
    dl->AddRectFilled(ImVec2(p.x + 1, p.y + 6 * scale), ImVec2(p.x + 1 + stripe_w, q.y - 6 * scale),
                      IM_COL32(220, 184, 108, warn ? 235 : 150), 2 * scale);
    dl->ChannelsMerge();

    ImGui::SetCursorScreenPos(ImVec2(p.x, q.y + 4 * scale));
    ImGui::Dummy(ImVec2(0, 0));
}

void tab_mods_rows(float scale) {
    bool counting = opt_count_only() != 0;
    bool filtering = opt_filter_active() != 0;
    bool is_cfg = menu_mode() == MENU_CONFIG;

    bool busy = false, need_rescan = false, need_ask = false;
    char status[512] = "";
    bool status_err = false;
    uint64_t status_until = 0;
    if (!counting) {
        plat_mutex_lock(&g_inst.lock);
        busy = g_inst.busy;
        need_rescan = g_inst.need_rescan;
        g_inst.need_rescan = false;
        need_ask = g_inst.need_overwrite_ask;
        g_inst.need_overwrite_ask = false;
        status_until = g_inst.status_until;
        status_err = g_inst.status_is_err;
        if (plat_now_ns() < status_until) snprintf(status, sizeof status, "%s", g_inst.status_text);
        plat_mutex_unlock(&g_inst.lock);
        if (need_rescan) refresh_mods_list();
        if (need_ask) g_open_overwrite_modal = true;
    }

    int file_conflicts = count_file_conflicts();
    if (!counting && !filtering) {
        if (file_conflicts > 0) {
            char ctext[512];
            snprintf(ctext, sizeof ctext, menu_text(UI_MENU_MODS_TKMM_CONFLICT), file_conflicts);
            const CalloutLink warn_links[1] = {
                {"##tip_tkmm_warn", menu_text(UI_MENU_MODS_TKMM), "https://tkmm.org", menu_text(UI_MENU_MODS_TKMM_DESC)},
            };
            draw_callout(scale, ctext, true, warn_links, 1);
        }

        static uint64_t open_failed;
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(menu_text(UI_MENU_MODS_ADD))) ImGui::OpenPopup("##add_mod_menu");
        if (ImGui::BeginPopup("##add_mod_menu")) {
            if (ImGui::MenuItem(menu_text(UI_MENU_MODS_ADD_ZIP))) {
                plat_mutex_lock(&g_inst.lock);
                g_inst.busy = true;
                plat_mutex_unlock(&g_inst.lock);
                file_pick(mods_dir(), "ZIP archives", "*.zip", on_source_picked, nullptr);
            }
            if (ImGui::MenuItem(menu_text(UI_MENU_MODS_ADD_FOLDER))) {
                plat_mutex_lock(&g_inst.lock);
                g_inst.busy = true;
                plat_mutex_unlock(&g_inst.lock);
                folder_pick(mods_dir(), on_source_picked, nullptr);
            }
            if (is_cfg) {
                ImGui::Separator();
                if (ImGui::MenuItem(menu_text(UI_MENU_MODS_REFRESH))) refresh_mods_list();
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_MODS_OPEN))) {
            bool ok = mods_dir()[0] != 0;
            if (ok) plat_file_mkdir_p(mods_dir());
            if (!ok || !plat_open_folder(mods_dir())) open_failed = plat_now_ns() + 3000000000ull;
        }
        ImGui::EndDisabled();
        if (status[0]) {
            ImGui::TextColored(status_err ? ImVec4(0.95f, 0.45f, 0.35f, 1) : ImVec4(0.86f, 0.72f, 0.42f, 1), "%s",
                               status);
        } else if (plat_now_ns() < open_failed) {
            ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s", menu_text(UI_MENU_ACTION_FAILED));
        }
        ImGui::Dummy(ImVec2(0, 4 * scale));
    }

    opt_group(UI_MENU_MODS_INSTALLED);
    int n = mods_count();
    if (!n) opt_text(UI_MENU_MODS_NONE);
    const char *after = !is_cfg && mods_changed() ? menu_text(UI_MENU_AFTER_RESTART) : nullptr;
    for (int i = 0; i < n; i++) {
        const ModInfo *m = mods_at(i);
        char id[32], label[384], tags[96], desc[4096];
        snprintf(id, sizeof id, "##mod%d", i);
        build_tags(m, tags, sizeof tags);
        snprintf(label, sizeof label, "%s  %s", m->name, tags);

        char over[2048] = "", other[512] = "";
        static const UiTextId lost[MOD_PARTS] = {UI_MENU_MODS_OVERRIDDEN, UI_MENU_MODS_DATA_OVERRIDDEN,
                                                 UI_MENU_MODS_CODE_OVERRIDDEN},
                              won[MOD_PARTS] = {UI_MENU_MODS_OVERRIDES_FILES, UI_MENU_MODS_OVERRIDES_DATA,
                                                UI_MENU_MODS_OVERRIDES_CODE};
        for (int c = 0; c < mods_conflict_count(); c++) {
            const ModConflict *e = mods_conflict_at(c);
            bool lose = e->loser == m->id;
            if (!lose && e->winner != m->id) continue;
            const ModInfo *them = mods_by_id(lose ? e->winner : e->loser);
            if (!them) continue;
            size_t at = strlen(over);
            if (at) at += (size_t)snprintf(over + at, sizeof over - at, "\n\n");
            if (at < sizeof over)
                snprintf(over + at, sizeof over - at, menu_text(lose ? lost[e->part] : won[e->part]), e->count,
                         them->name);
        }
        if (m->other_version) snprintf(other, sizeof other, menu_text(UI_MENU_MODS_OTHER_VERSION), m->other_version);
        char cheat[256] = "";
        if (m->kind & MOD_CHEATS) {
            int count = 0;
            for (int j = 0; j < cheats_count(); j++)
                count += !strcmp(cheats_info(j)->mod, m->name) && cheats_info(j)->kind != CHEAT_HEADING;
            if (count) snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS), count);
            else snprintf(cheat, sizeof cheat, menu_text(UI_MENU_MODS_CHEATS_FILE), cheats_file());
        }
        char code[512] = "", problem[768] = "", skipped[512] = "", left[512] = "", plugin[512] = "";
        if (m->plugin_off[0])
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_OFF), m->plugin_off);
        else if (m->plugin_hooks && m->problem == MOD_OK)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_ON), m->plugin_hooks);
        else if (m->plugin_note[0] && m->problem != MOD_PLUGIN)
            snprintf(plugin, sizeof plugin, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file, m->plugin_note);
        if (m->code[0] && m->problem != MOD_PLUGIN)
            snprintf(skipped, sizeof skipped, menu_text(UI_MENU_MODS_CODE_SKIPPED), m->code);
        if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
            snprintf(left, sizeof left, menu_text(UI_MENU_MODS_EXEFS_SKIPPED), m->unsupported, m->note);
        if (m->nsets && m->overrides[0])
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_REPLACES_BUILTIN), m->nsets, m->overrides);
        else if (m->nsets || m->ndata)
            snprintf(code, sizeof code, menu_text(UI_MENU_MODS_EXEFS_ON), m->nsets + m->ndata);
        switch (m->problem) {
        case MOD_EMPTY: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EMPTY)); break;
        case MOD_PLUGIN:
            if (m->plugin_note[0]) {
                int k = snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_PLUGIN_REFUSED), m->plugin_file,
                                 m->plugin_note);
                if (k >= 0 && k < (int)sizeof problem)
                    snprintf(problem + k, sizeof problem - k, " %s", menu_text(UI_MENU_MODS_PLUGIN_STAYS_OFF));
            } else {
                snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_SUBSDK));
            }
            break;
        case MOD_EXEFS_LATER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_LATER)); break;
        case MOD_EXEFS_UNSUPPORTED:
            snprintf(problem, sizeof problem, menu_text(UI_MENU_MODS_EXEFS_UNSUPPORTED), m->note);
            break;
        case MOD_EXEFS_OTHER: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_EXEFS_OTHER)); break;
        case MOD_BAD_NAME: snprintf(problem, sizeof problem, "%s", menu_text(UI_MENU_MODS_BAD_NAME)); break;
        default: break;
        }
        int k = snprintf(desc, sizeof desc, menu_text(UI_MENU_MODS_ROW_DESC), m->replaced, m->added);
        const char *parts[] = {over, other, cheat, code, plugin, skipped, left, problem,
                               filtering ? menu_text(UI_MENU_MODS_MOVE_LOCKED) : menu_text(UI_MENU_MODS_MOVE_HINT)};
        for (const char *part : parts)
            if (*part && k >= 0 && k < (int)sizeof desc) k += snprintf(desc + k, sizeof desc - k, "\n\n%s", part);
        const char *note = m->enabled && m->problem != MOD_OK ? menu_text(UI_MENU_MODS_UNUSED) : after;
        int s = opt_text_row(id, label, menu_text(m->enabled ? UI_MENU_ON : UI_MENU_OFF), note, desc, !filtering);
        if (s == 2 || s == -1 || s == 1) {
            mods_set_enabled(i, !m->enabled);
            if (is_cfg) mods_scan_romfs_conflicts();
            opt_save_soon();
        } else if (!filtering && ((s == 3 && i > 0) || (s == 4 && i + 1 < n))) {
            int to = s == 3 ? i - 1 : i + 1;
            mods_move(i, to - i);
            if (is_cfg) mods_scan_romfs_conflicts();
            snprintf(id, sizeof id, "##mod%d", to);
            opt_focus_key(id);
            opt_save_soon();
            continue;
        }
        if (m->code[0] || m->unsupported) {
            char nid[32], nlabel[320];
            snprintf(nid, sizeof nid, "##modnc%d", i);
            snprintf(nlabel, sizeof nlabel, menu_text(UI_MENU_MODS_WITHOUT_CODE), m->name);
            bool all = cfg_bool("TOTK_MODS_WITHOUT_CODE") != 0;
            opt_indent(1);
            if (all) opt_disable_next(UI_MENU_MODS_WITHOUT_CODE_ALL);
            if (opt_toggle_text(nid, nlabel, menu_text(UI_MENU_MODS_WITHOUT_CODE_DESC), all || m->no_code) && !all) {
                mods_set_no_code(i, !m->no_code);
                opt_save_soon();
            }
            opt_indent(0);
        }
        if (is_cfg && !counting && !filtering) {
            char did[40], dlabel[320], ddesc[512];
            snprintf(did, sizeof did, "##moddel%d", i);
            snprintf(dlabel, sizeof dlabel, "%s: %s", menu_text(UI_MENU_MODS_DELETE), m->name);
            snprintf(ddesc, sizeof ddesc, menu_text(UI_MENU_MODS_DELETE_CONFIRM), m->name);
            opt_indent(1);
            if (opt_text_row(did, dlabel, "", nullptr, ddesc, false) == 2) {
                snprintf(g_delete_name, sizeof g_delete_name, "%s", m->name);
                g_open_delete_modal = true;
            }
            opt_indent(0);
        }
    }
    if (cheats_rebuild_pending() && opt_button("##restart", UI_MENU_CHEATS_REBUILD, UI_MENU_CHEATS_REBUILD_DESC))
        menu_open_restart_popup(true);

    if (!counting && !filtering) {
        ImGui::Dummy(ImVec2(0, 6 * scale));
        const CalloutLink tip_links[2] = {
            {"##tip_gamebanana", menu_text(UI_MENU_MODS_GAMEBANANA), "https://gamebanana.com/games/7617",
             menu_text(UI_MENU_MODS_GAMEBANANA_DESC)},
            {"##tip_tkmm", menu_text(UI_MENU_MODS_TKMM), "https://tkmm.org", menu_text(UI_MENU_MODS_TKMM_DESC)},
        };
        draw_callout(scale, menu_text(UI_MENU_MODS_TKMM_TIP), false, tip_links, 2);
    }
}

void tab_mods_after_page(void) {
    if (g_open_overwrite_modal) {
        g_open_overwrite_modal = false;
        ImGui::OpenPopup("##mod_overwrite");
    }
    if (g_open_delete_modal) {
        g_open_delete_modal = false;
        ImGui::OpenPopup("##mod_delete");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##mod_overwrite", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        g_modal = true;
        char names[512] = "";
        plat_mutex_lock(&g_inst.lock);
        for (int i = 0; i < g_inst.plan.count; i++) {
            if (!g_inst.plan.items[i].exists) continue;
            size_t k = strlen(names);
            snprintf(names + k, sizeof names - k, "%s%s", k ? ", " : "", g_inst.plan.items[i].name);
        }
        char src[2048];
        snprintf(src, sizeof src, "%s", g_inst.pick_path);
        plat_mutex_unlock(&g_inst.lock);
        char msg[768];
        snprintf(msg, sizeof msg, menu_text(UI_MENU_MODS_OVERWRITE_CONFIRM), names);
        ImGui::TextUnformatted(msg);
        ImGui::Spacing();
        bool close = false;
        if (ImGui::Button(menu_text(UI_MENU_RESET_NO))) close = true;
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_RESET_YES))) {
            start_apply(src, 1);
            close = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##mod_delete", nullptr,
                               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize)) {
        g_modal = true;
        char msg[512];
        snprintf(msg, sizeof msg, menu_text(UI_MENU_MODS_DELETE_CONFIRM), g_delete_name);
        ImGui::TextUnformatted(msg);
        ImGui::Spacing();
        bool close = false;
        if (ImGui::Button(menu_text(UI_MENU_RESET_NO))) close = true;
        if (ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button(menu_text(UI_MENU_RESET_YES))) {
            if (mod_remove(mods_dir(), g_delete_name)) refresh_mods_list();
            else set_status(menu_text(UI_MENU_ACTION_FAILED), true);
            close = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))
            close = true;
        if (close) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

static struct {
    PlatMutex lock;
    bool busy;
    char status_text[512];
    bool status_is_err;
    uint64_t status_until;
} g_cheat_inst = {PLAT_MUTEX_INIT};

static void cheat_set_status(const char *msg, bool err) {
    plat_mutex_lock(&g_cheat_inst.lock);
    snprintf(g_cheat_inst.status_text, sizeof g_cheat_inst.status_text, "%s", msg);
    g_cheat_inst.status_is_err = err;
    g_cheat_inst.status_until = plat_now_ns() + 6000000000ull;
    plat_mutex_unlock(&g_cheat_inst.lock);
}

static void on_cheat_picked(const char *path, void *) {
    if (!path || !path[0]) {
        plat_mutex_lock(&g_cheat_inst.lock);
        g_cheat_inst.busy = false;
        plat_mutex_unlock(&g_cheat_inst.lock);
        return;
    }
    const char *root = mods_dir();
    if (!root || !root[0]) {
        cheat_set_status(menu_text(UI_MENU_ACTION_FAILED), true);
        plat_mutex_lock(&g_cheat_inst.lock);
        g_cheat_inst.busy = false;
        plat_mutex_unlock(&g_cheat_inst.lock);
        return;
    }

    const char *slash1 = strrchr(path, '/');
    const char *slash2 = strrchr(path, '\\');
    const char *base = slash1 && slash2 ? (slash1 > slash2 ? slash1 + 1 : slash2 + 1)
                     : slash1           ? slash1 + 1
                     : slash2           ? slash2 + 1
                                        : path;
    char stem[256];
    snprintf(stem, sizeof stem, "%s", base);
    size_t slen = strlen(stem);
    if (slen >= 4 && !strcasecmp(stem + slen - 4, ".txt")) stem[slen - 4] = 0;

    // Sanitize filename stem for use as a mods/<folder> name
    char folder[256];
    size_t fo = 0;
    for (size_t i = 0; stem[i] && fo + 1 < sizeof folder; i++) {
        char ch = stem[i];
        if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
            ch == '|')
            folder[fo++] = '_';
        else folder[fo++] = ch;
    }
    folder[fo] = 0;
    while (fo > 0 && (folder[fo - 1] == ' ' || folder[fo - 1] == '.')) folder[--fo] = 0;

    const char *cf = cheats_file();
    char cf_stem[256] = "";
    if (cf && cf[0]) {
        snprintf(cf_stem, sizeof cf_stem, "%s", cf);
        size_t cl = strlen(cf_stem);
        if (cl >= 4 && !strcasecmp(cf_stem + cl - 4, ".txt")) cf_stem[cl - 4] = 0;
    }
    if (!folder[0] || !strcmp(folder, ".") || !strcmp(folder, "..") ||
        (cf_stem[0] && !strcasecmp(folder, cf_stem))) {
        snprintf(folder, sizeof folder, "Cheats");
    }

    const char *dst_name = (cf && cf[0]) ? cf : base;
    char dst_dir[2048], dst_file[2304];
    int dn = snprintf(dst_dir, sizeof dst_dir, "%s/%s/cheats", root, folder);
    int fn = snprintf(dst_file, sizeof dst_file, "%s/%s", dst_dir, dst_name);
    if (dn < 0 || dn >= (int)sizeof dst_dir || fn < 0 || fn >= (int)sizeof dst_file) {
        cheat_set_status(menu_text(UI_MENU_ACTION_FAILED), true);
        plat_mutex_lock(&g_cheat_inst.lock);
        g_cheat_inst.busy = false;
        plat_mutex_unlock(&g_cheat_inst.lock);
        return;
    }

    uint64_t sz = 0;
    uint8_t *data = plat_file_read(path, &sz);
    bool ok = false;
    if (data) {
        plat_file_mkdir_p(dst_dir);
        ok = plat_file_write_atomic(dst_file, data, sz) != 0;
        free(data);
    }
    if (ok) {
        char msg[512];
        snprintf(msg, sizeof msg, menu_text(UI_MENU_CHEATS_INSTALL_OK), folder);
        cheat_set_status(msg, false);
    } else {
        cheat_set_status(menu_text(UI_MENU_ACTION_FAILED), true);
    }
    plat_mutex_lock(&g_cheat_inst.lock);
    g_cheat_inst.busy = false;
    plat_mutex_unlock(&g_cheat_inst.lock);
}

void tab_cheats_toolbar(float scale) {
    if (opt_count_only() || opt_filter_active()) return;
    bool busy = false;
    char status[512] = "";
    bool status_err = false;
    plat_mutex_lock(&g_cheat_inst.lock);
    busy = g_cheat_inst.busy;
    if (plat_now_ns() < g_cheat_inst.status_until) {
        snprintf(status, sizeof status, "%s", g_cheat_inst.status_text);
        status_err = g_cheat_inst.status_is_err;
    }
    plat_mutex_unlock(&g_cheat_inst.lock);

    static uint64_t open_failed;
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(menu_text(UI_MENU_CHEATS_ADD_TXT))) {
        plat_mutex_lock(&g_cheat_inst.lock);
        g_cheat_inst.busy = true;
        plat_mutex_unlock(&g_cheat_inst.lock);
        file_pick(mods_dir(), "Cheat files", "*.txt", on_cheat_picked, nullptr);
    }
    ImGui::SameLine();
    if (ImGui::Button(menu_text(UI_MENU_MODS_OPEN))) {
        bool ok = mods_dir()[0] != 0;
        if (ok) plat_file_mkdir_p(mods_dir());
        if (!ok || !plat_open_folder(mods_dir())) open_failed = plat_now_ns() + 3000000000ull;
    }
    ImGui::EndDisabled();
    if (status[0]) {
        ImGui::TextColored(status_err ? ImVec4(0.95f, 0.45f, 0.35f, 1) : ImVec4(0.86f, 0.72f, 0.42f, 1), "%s",
                           status);
    } else if (plat_now_ns() < open_failed) {
        ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.35f, 1), "%s", menu_text(UI_MENU_ACTION_FAILED));
    }
    ImGui::Dummy(ImVec2(0, 4 * scale));
}
