// Achievements & statistics tab (ui/tab_achievements.cpp), styled for the neutral grey + gold sidebar UI.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "imgui.h"
#include "ui/ach_icon.h"
#include "ui/menu_tabs.h"
#include "ui/option_rows.h"

extern "C" {
#include "cfg.h"
#include "stats.h"
#include "ui_text.h"
}

static const UiTextId kCatNames[STATS_CAT_COUNT] = {
    UI_ACH_CAT_STORY,
    UI_ACH_CAT_MONSTERS,
    UI_ACH_CAT_HUNTING,
    UI_ACH_CAT_COLLECTION,
    UI_ACH_CAT_KITCHEN,
    UI_ACH_CAT_TRAVEL,
    UI_ACH_CAT_HERO,
};

static const UiTextId kStoryTitles[STATS_STORY_COUNT] = {
    UI_ACH_S_PURAH_PAD,
    UI_ACH_S_CAMERA,
    UI_ACH_S_COMPENDIUM,
    UI_ACH_S_AUTOBUILD,
    UI_ACH_S_FIRST_KOROK,
    UI_ACH_S_SAGE_WILL,
    UI_ACH_S_MASTER_SWORD,
    UI_ACH_S_HYLIAN_SHIELD,
    UI_ACH_S_HESTU_GIFT,
    UI_ACH_S_BOSS_RITO,
    UI_ACH_S_BOSS_GORON,
    UI_ACH_S_BOSS_ZORA,
    UI_ACH_S_BOSS_GERUDO,
    UI_ACH_S_BOSS_ZONAU,
    UI_ACH_S_BOSS_PHANTOM,
    UI_ACH_S_SAGE_WIND,
    UI_ACH_S_SAGE_FIRE,
    UI_ACH_S_SAGE_WATER,
    UI_ACH_S_SAGE_LIGHTNING,
    UI_ACH_S_SAGE_SPIRIT,
    UI_ACH_S_ALL_SAGES,
    UI_ACH_S_GAME_CLEAR,
};

int ach_title_text(const StatsView *s, const StatsAch *a, char *out, size_t n) {
    if (!a || !out || !n) return 0;
    switch (a->kind) {
    case STATS_STORY:
        if (a->family >= 0 && a->family < STATS_STORY_COUNT)
            return snprintf(out, n, "%s", menu_text(kStoryTitles[a->family]));
        return snprintf(out, n, "%s", a->id ? a->id : "");
    case STATS_KILLS: return snprintf(out, n, menu_text(UI_ACH_T_KILLS), a->target);
    case STATS_KINDS: return snprintf(out, n, menu_text(UI_ACH_T_KINDS), a->target);
    case STATS_FAMILY: {
        const char *fam = (a->family >= 0 && a->family < STATS_FAMILIES && s && s->family[a->family].name[0])
                              ? s->family[a->family].name
                              : "?";
        return snprintf(out, n, menu_text(UI_ACH_T_FAMILY), fam, a->target);
    }
    case STATS_WEAPONS: return snprintf(out, n, menu_text(UI_ACH_T_WEAPONS), a->target);
    case STATS_ARMOR: return snprintf(out, n, menu_text(UI_ACH_T_ARMOR), a->target);
    case STATS_SETS: return snprintf(out, n, menu_text(UI_ACH_T_SETS), a->target);
    case STATS_ITEMS: return snprintf(out, n, menu_text(UI_ACH_T_ITEMS), a->target);
    case STATS_COMPENDIUM: return snprintf(out, n, menu_text(UI_ACH_T_COMPENDIUM), a->target);
    case STATS_MEALS: return snprintf(out, n, menu_text(UI_ACH_T_MEALS), a->target);
    case STATS_ELIXIRS: return snprintf(out, n, menu_text(UI_ACH_T_ELIXIRS), a->target);
    case STATS_SIMPLE: return snprintf(out, n, menu_text(UI_ACH_T_SIMPLE), a->target);
    case STATS_DUBIOUS: return snprintf(out, n, "%s", menu_text(UI_ACH_T_DUBIOUS));
    case STATS_DISTANCE: return snprintf(out, n, menu_text(UI_ACH_T_DIST), a->target);
    case STATS_DIST_SKY: return snprintf(out, n, menu_text(UI_ACH_T_DIST_SKY), a->target);
    case STATS_DIST_DEPTHS: return snprintf(out, n, menu_text(UI_ACH_T_DIST_DEPTHS), a->target);
    case STATS_HEARTS: return snprintf(out, n, menu_text(UI_ACH_T_HEARTS), a->target);
    case STATS_STAMINA: return snprintf(out, n, menu_text(UI_ACH_T_STAMINA), a->target);
    }
    return 0;
}

static bool draw_pill_toggle(const char *id, const char *label, bool on, float scale) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec2 tsz = ImGui::CalcTextSize(label);
    float sw = 40 * scale, sh = 22 * scale;
    float pad_x = 12 * scale;
    float w = tsz.x + sw + pad_x * 2 + 10 * scale;
    float h = ImGui::GetFrameHeight() + 6 * scale;
    bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool hov = ImGui::IsItemHovered();
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
                      hov ? IM_COL32(46, 45, 42, 235) : IM_COL32(28, 28, 26, 225), 7 * scale);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h),
                on ? IM_COL32(220, 184, 108, 175) : IM_COL32(61, 61, 59, 200), 7 * scale, 0, 1.0f);
    dl->AddText(ImVec2(p.x + pad_x, p.y + (h - tsz.y) * 0.5f), IM_COL32(240, 238, 230, 255), label);

    ImVec2 sp(p.x + w - pad_x - sw, p.y + (h - sh) * 0.5f);
    dl->AddRectFilled(sp, ImVec2(sp.x + sw, sp.y + sh),
                      on ? IM_COL32(220, 184, 108, 225) : IM_COL32(58, 58, 54, 240), sh * 0.5f);
    float knob_r = sh * 0.36f;
    float kx = on ? (sp.x + sw - sh * 0.5f) : (sp.x + sh * 0.5f);
    dl->AddCircleFilled(ImVec2(kx, sp.y + sh * 0.5f), knob_r,
                        on ? IM_COL32(24, 22, 18, 255) : IM_COL32(190, 188, 180, 255), 16);
    return clicked;
}

static void draw_section_header(const char *text, float w, float scale) {
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 6 * scale);
    ImGui::TextColored(ImVec4(0.86f, 0.72f, 0.42f, 1.0f), "%s", text);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + 2 * scale), ImVec2(p.x + w, p.y + 2 * scale),
                                        IM_COL32(255, 255, 255, 28), 1.0f);
    ImGui::Dummy(ImVec2(w, 8 * scale));
}

static void draw_stat_row(const char *label, const char *val, float w, float scale) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetFrameHeight() + 4 * scale;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(24, 24, 22, 210), 6 * scale);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), IM_COL32(56, 56, 52, 160), 6 * scale, 0, 1.0f);
    ImVec2 lsz = ImGui::CalcTextSize(label);
    ImVec2 vsz = ImGui::CalcTextSize(val);
    float lx = p.x + 12 * scale;
    float vx = p.x + w - 12 * scale - vsz.x;
    ImVec4 lclip(lx, p.y, fmaxf(lx, vx - 10 * scale), p.y + h);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(lx, p.y + (h - lsz.y) * 0.5f),
                IM_COL32(198, 196, 188, 255), label, nullptr, 0, &lclip);
    dl->AddText(ImVec2(vx, p.y + (h - vsz.y) * 0.5f), IM_COL32(226, 192, 116, 255), val);
    ImGui::Dummy(ImVec2(w, h + 4 * scale));
}

static void format_date_short(uint64_t ts, char *out, size_t n) {
    if (ts <= 1) {
        out[0] = 0;
        return;
    }
    time_t tt = (time_t)ts;
    struct tm tm_buf;
#ifdef _WIN32
    if (localtime_s(&tm_buf, &tt) != 0) {
        out[0] = 0;
        return;
    }
#else
    if (!localtime_r(&tt, &tm_buf)) {
        out[0] = 0;
        return;
    }
#endif
    snprintf(out, n, "%04d-%02d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
}

static void draw_ach_card(const StatsView *s, const StatsAch *a, float w, float scale) {
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = 62 * scale;
    bool done = a->unlocked != 0;

    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
                      done ? IM_COL32(34, 32, 26, 235) : IM_COL32(22, 22, 20, 220), 7 * scale);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h),
                done ? IM_COL32(220, 184, 108, a->is_major ? 225 : 165) : IM_COL32(58, 58, 54, 175), 7 * scale, 0,
                done && a->is_major ? 1.5f : 1.0f);

    // Icon badge on left
    float icon_r = 21 * scale;
    ach_icon_draw(dl, ImVec2(p.x + 12 * scale + icon_r, p.y + h * 0.5f), icon_r, a, 1.0f);

    // Title
    char title[256];
    ach_title_text(s, a, title, sizeof title);
    float text_x = p.x + 14 * scale + icon_r * 2 + 14 * scale;
    float text_right = p.x + w - 14 * scale;

    // Right status text: compact date when unlocked so long titles fit comfortably in the 60% column
    char status[64];
    if (done) {
        char when[24];
        format_date_short(a->unlocked, when, sizeof when);
        if (when[0]) snprintf(status, sizeof status, "%s", when);
        else snprintf(status, sizeof status, "%s", menu_text(UI_ACH_UNLOCKED));
    } else if (a->target > 1) {
        snprintf(status, sizeof status, "%u / %u", a->progress < a->target ? a->progress : a->target, a->target);
    } else {
        snprintf(status, sizeof status, "%s", menu_text(UI_ACH_LOCKED));
    }
    float fs = ImGui::GetFontSize();
    ImVec2 ssz = ImGui::GetFont()->CalcTextSizeA(fs * 0.90f, FLT_MAX, 0, status);
    ImVec4 title_clip(text_x, p.y, fmaxf(text_x, text_right - ssz.x - 12 * scale), p.y + h);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(text_x, p.y + 12 * scale),
                done ? IM_COL32(246, 240, 224, 255) : IM_COL32(204, 202, 194, 255), title, nullptr, 0, &title_clip);
    dl->AddText(ImGui::GetFont(), fs * 0.90f, ImVec2(text_right - ssz.x, p.y + 13 * scale),
                done ? IM_COL32(226, 192, 116, 255) : IM_COL32(148, 146, 138, 255), status);

    // Gold progress bar underneath
    float bar_x0 = text_x;
    float bar_x1 = text_right;
    float bar_y0 = p.y + h - 16 * scale;
    float bar_y1 = bar_y0 + 7 * scale;
    float frac = a->target ? fminf(1.0f, (float)a->progress / (float)a->target) : (done ? 1.0f : 0.0f);
    if (done) frac = 1.0f;
    dl->AddRectFilled(ImVec2(bar_x0, bar_y0), ImVec2(bar_x1, bar_y1), IM_COL32(46, 45, 42, 240), 3.5f * scale);
    if (frac > 0.001f)
        dl->AddRectFilled(ImVec2(bar_x0, bar_y0), ImVec2(bar_x0 + (bar_x1 - bar_x0) * frac, bar_y1),
                          done ? IM_COL32(226, 192, 116, 235) : IM_COL32(176, 148, 88, 200), 3.5f * scale);

    ImGui::Dummy(ImVec2(w, h + 6 * scale));
}

static void draw_summary_card(const StatsView *s, float w, float scale) {
    int done_count = 0;
    for (int i = 0; i < s->nach; i++)
        if (s->ach[i].unlocked) done_count++;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = 64 * scale;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(28, 27, 24, 235), 7 * scale);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), IM_COL32(220, 184, 108, 130), 7 * scale, 0, 1.0f);
    char sum[128];
    snprintf(sum, sizeof sum, menu_text(UI_ACH_SUMMARY), done_count, s->nach);
    const char *src = s->valid ? menu_text(s->live ? UI_ACH_SOURCE_LIVE : UI_ACH_SOURCE_SAVE)
                               : menu_text(UI_ACH_WAITING);
    ImVec2 ssz = ImGui::CalcTextSize(src);
    dl->AddText(ImVec2(p.x + 14 * scale, p.y + 12 * scale), IM_COL32(246, 240, 224, 255), sum);
    dl->AddText(ImVec2(p.x + w - 14 * scale - ssz.x, p.y + 12 * scale),
                s->live ? IM_COL32(226, 192, 116, 255) : IM_COL32(168, 166, 158, 255), src);
    float frac = s->nach ? (float)done_count / (float)s->nach : 0.0f;
    float bx0 = p.x + 14 * scale, bx1 = p.x + w - 14 * scale;
    float by1 = p.y + h - 14 * scale, by0 = by1 - 7 * scale;
    dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), IM_COL32(46, 45, 42, 240), 3.5f * scale);
    if (frac > 0.001f)
        dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx0 + (bx1 - bx0) * frac, by1),
                          IM_COL32(220, 184, 108, 235), 3.5f * scale);
    ImGui::Dummy(ImVec2(w, h));
}

void tab_achievements(float scale) {
    float content_h = ImGui::GetContentRegionAvail().y - opt_bottom();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##ach_page", ImVec2(0, content_h), 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    bool on = cfg_bool("TOTK_ACHIEVEMENTS") != 0;
    bool snd = cfg_bool("TOTK_ACH_SOUND") != 0;

    StatsView s;
    if (on) stats_view(&s);

    // Top bar: toggles on the left, optional cheat-pause notice on the right
    if (draw_pill_toggle("##ach_en", menu_text(UI_ACH_ENABLE), on, scale)) {
        cfg_set("TOTK_ACHIEVEMENTS", on ? "0" : "1");
        opt_save_soon();
        on = !on;
        if (on) {
            stats_init();
            stats_view(&s);
        }
    }
    if (on) {
        ImGui::SameLine(0, 10 * scale);
        if (draw_pill_toggle("##ach_snd", menu_text(UI_ACH_SOUND), snd, scale)) {
            cfg_set("TOTK_ACH_SOUND", snd ? "0" : "1");
            opt_save_soon();
        }
        if (s.cheats_paused) {
            const char *pause_txt = menu_text(UI_ACH_CHEATS_PAUSED);
            ImVec2 psz = ImGui::CalcTextSize(pause_txt);
            float right_x = ImGui::GetWindowPos().x + ImGui::GetContentRegionMax().x - psz.x - 10 * scale;
            float left_end = ImGui::GetItemRectMax().x + 14 * scale;
            if (right_x >= left_end) {
                ImGui::SameLine();
                ImGui::SetCursorScreenPos(ImVec2(right_x, ImGui::GetItemRectMin().y +
                                                              (ImGui::GetItemRectSize().y - psz.y) * 0.5f));
                ImGui::TextColored(ImVec4(0.95f, 0.72f, 0.34f, 1.0f), "%s", pause_txt);
            }
        }
    }

    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10 * scale);
    if (!on) {
        ImGui::TextWrapped("%s", menu_text(UI_ACH_ENABLE_DESC));
        ImGui::Spacing();
        ImGui::TextDisabled("%s", menu_text(UI_ACH_OFF_HINT));
        ImGui::EndChild();
        return;
    }

    if (!s.valid) {
        float w = fmaxf(120 * scale, ImGui::GetContentRegionAvail().x - (ImGui::GetStyle().ScrollbarSize + 10 * scale));
        draw_summary_card(&s, w, scale);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10 * scale);
        ImGui::TextDisabled("%s", menu_text(UI_ACH_WAITING));
        ImGui::EndChild();
        return;
    }

    // Two-column layout matching option_rows.cpp (60% Achievements | 1px divider | 40% Statistics)
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float left_w = floorf(avail.x * 0.60f);
    float col_h = avail.y;
    float gap = 24 * scale;
    float right_gutter = ImGui::GetStyle().ScrollbarSize + 10 * scale;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##ach_left", ImVec2(left_w, col_h), 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    {
        float inner_w = fmaxf(120 * scale, left_w - right_gutter);
        draw_summary_card(&s, inner_w, scale);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 10 * scale);

        ImGui::BeginChild("##ach_scroll", ImVec2(0, 0), 0, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        float card_w = fmaxf(120 * scale, ImGui::GetContentRegionAvail().x - 10 * scale);
        for (int c = 0; c < STATS_CAT_COUNT; c++) {
            int cat_total = 0, cat_done = 0;
            for (int i = 0; i < s.nach; i++) {
                if (stats_kind_cat(s.ach[i].kind) != (StatsCat)c) continue;
                cat_total++;
                if (s.ach[i].unlocked) cat_done++;
            }
            if (!cat_total) continue;
            char hdr[160];
            snprintf(hdr, sizeof hdr, "%s  (%d / %d)", menu_text(kCatNames[c]), cat_done, cat_total);
            draw_section_header(hdr, card_w, scale);
            for (int i = 0; i < s.nach; i++) {
                if (stats_kind_cat(s.ach[i].kind) != (StatsCat)c) continue;
                draw_ach_card(&s, &s.ach[i], card_w, scale);
            }
        }
        ImGui::EndChild();
    }
    ImGui::EndChild();

    ImGui::SameLine(0, 0);
    ImVec2 div_p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(div_p.x + gap * 0.5f, div_p.y),
                                        ImVec2(div_p.x + gap * 0.5f, div_p.y + col_h), IM_COL32(255, 255, 255, 28),
                                        1.0f);
    ImGui::SetCursorScreenPos(ImVec2(div_p.x + gap, div_p.y));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##ach_right", ImVec2(0, col_h), 0, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGui::PopStyleVar();
    {
        float stat_w = fmaxf(120 * scale, ImGui::GetContentRegionAvail().x - 10 * scale);
        char buf[128];
        ImGui::TextColored(ImVec4(0.96f, 0.94f, 0.88f, 1.0f), "%s", menu_text(UI_ACH_VIEW_STATS));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2 * scale);

        draw_section_header(menu_text(UI_ACH_CAT_MONSTERS), stat_w, scale);
        snprintf(buf, sizeof buf, "%u", s.kills);
        draw_stat_row(menu_text(UI_ACH_STAT_KILLS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.kinds, s.kinds_max);
        draw_stat_row(menu_text(UI_ACH_STAT_KINDS), buf, stat_w, scale);

        draw_section_header(menu_text(UI_ACH_CAT_HUNTING), stat_w, scale);
        for (int f = 0; f < STATS_FAMILIES; f++) {
            if (!s.family[f].name[0]) continue;
            snprintf(buf, sizeof buf, "%u", s.family[f].count);
            draw_stat_row(s.family[f].name, buf, stat_w, scale);
        }

        draw_section_header(menu_text(UI_ACH_CAT_COLLECTION), stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.weapons, s.weapons_max);
        draw_stat_row(menu_text(UI_ACH_STAT_WEAPONS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.armor, s.armor_max);
        draw_stat_row(menu_text(UI_ACH_STAT_ARMOR), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.sets, s.sets_max);
        draw_stat_row(menu_text(UI_ACH_STAT_SETS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.items, s.items_max);
        draw_stat_row(menu_text(UI_ACH_STAT_ITEMS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.compendium, s.compendium_max);
        draw_stat_row(menu_text(UI_ACH_STAT_COMPENDIUM), buf, stat_w, scale);

        draw_section_header(menu_text(UI_ACH_CAT_KITCHEN), stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.meals, s.meals_max);
        draw_stat_row(menu_text(UI_ACH_STAT_MEALS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.elixirs, s.elixirs_max);
        draw_stat_row(menu_text(UI_ACH_STAT_ELIXIRS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / %u", s.simple, s.simple_max);
        draw_stat_row(menu_text(UI_ACH_STAT_SIMPLE), buf, stat_w, scale);
        draw_stat_row(menu_text(UI_ACH_STAT_DUBIOUS), menu_text(s.dubious ? UI_ACH_STAT_YES : UI_ACH_STAT_NO), stat_w,
                      scale);

        draw_section_header(menu_text(UI_ACH_CAT_TRAVEL), stat_w, scale);
        const char *km_fmt = menu_text(UI_ACH_FMT_KM);
        snprintf(buf, sizeof buf, km_fmt, s.dist_m / 1000.0);
        draw_stat_row(menu_text(UI_ACH_STAT_DIST), buf, stat_w, scale);
        snprintf(buf, sizeof buf, km_fmt, s.dist_layer_m[0] / 1000.0);
        draw_stat_row(menu_text(UI_ACH_STAT_SKY), buf, stat_w, scale);
        snprintf(buf, sizeof buf, km_fmt, s.dist_layer_m[1] / 1000.0);
        draw_stat_row(menu_text(UI_ACH_STAT_SURFACE), buf, stat_w, scale);
        snprintf(buf, sizeof buf, km_fmt, s.dist_layer_m[2] / 1000.0);
        draw_stat_row(menu_text(UI_ACH_STAT_DEPTHS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u", s.deaths);
        draw_stat_row(menu_text(UI_ACH_STAT_DEATHS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u", s.warps);
        draw_stat_row(menu_text(UI_ACH_STAT_WARPS), buf, stat_w, scale);

        draw_section_header(menu_text(UI_ACH_CAT_HERO), stat_w, scale);
        snprintf(buf, sizeof buf, "%u", s.hearts);
        draw_stat_row(menu_text(UI_ACH_STAT_HEARTS), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%.1f", s.stamina_wheels);
        draw_stat_row(menu_text(UI_ACH_STAT_STAMINA), buf, stat_w, scale);
        snprintf(buf, sizeof buf, "%u / 5", s.story_prog[STORY_ALL_SAGES]);
        draw_stat_row(menu_text(UI_ACH_STAT_SAGES), buf, stat_w, scale);
    }
    ImGui::EndChild();
    ImGui::EndChild();
}
