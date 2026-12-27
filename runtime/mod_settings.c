// Settings of the mods' plugins (mod_settings.h).
//
// A plugin's settings are words of its own data, exported as totk_setting_<id>. Its default is the word's initial
// value, so the same plugin runs unchanged where nothing reads settings.ini (a console, an emulator). Here the word is
// written before the plugin's init and again whenever the menu changes it. The plugin's data is not part of the record
// its start is compared with (plugin_init.c), and an aligned 32-bit store needs no lock. The declaration is read at
// every start and never built in: a changed label or a new choice needs no rebuild.
//
// A declaration with a mistake leaves out that setting alone, with the reason in the log.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "mod_settings.h"
#include "platform/platform.h"

#define MAX_SETTINGS 256
#define MAX_ID 40
#define MAX_FILE 65536
#define SYMBOL "totk_setting_"

typedef struct {
    ModSetting pub;
    volatile int32_t *word;
} Setting;
static Setting settings[MAX_SETTINGS];
static int nsettings;
static int can_disable[MAX_SETTINGS];   // the ids of the mods with has_disabled_state = 1
static int ncan_disable;
static char **texts;   // the files read, which labels, descriptions and names point into
static int ntexts;

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

static int number(const char *s, int32_t *out) {
    char *end;
    long long v = strtoll(s, &end, 0);
    if (end == s || *end || v < INT32_MIN || v > INT32_MAX) return 0;
    *out = (int32_t)v;
    return 1;
}

// Splits list at '|' in place; the number of parts, -1 for more than a setting holds.
static int split(char *list, char *part[MOD_SETTING_VALUES]) {
    int n = 0;
    for (char *p = list; p; n++) {
        if (n == MOD_SETTING_VALUES) return -1;
        char *bar = strchr(p, '|');
        if (bar) *bar++ = 0;
        part[n] = trim(p);
        p = bar;
    }
    return n;
}

typedef struct { char *lang, *label, *desc, *names; } SectionText;
typedef struct {
    char *id, *type, *def, *values;
    SectionText text[MOD_SETTING_LANGS];   // [0]: the keys without a language
    int ntext;
} Section;

// The texts for a language, "" for none; NULL when there are too many.
static SectionText *section_text(Section *d, char *lang) {
    for (int i = 0; i < d->ntext; i++)
        if (!strcmp(d->text[i].lang, lang)) return &d->text[i];
    if (d->ntext == MOD_SETTING_LANGS) return NULL;
    d->text[d->ntext] = (SectionText){.lang = lang};
    return &d->text[d->ntext++];
}

static int valid_id(const char *id) {
    size_t n = strlen(id);
    if (!n || n > MAX_ID) return 0;
    for (const char *p = id; *p; p++)
        if (!islower((unsigned char)*p) && !isdigit((unsigned char)*p) && *p != '_') return 0;
    return 1;
}

// Fills s from one section; the reason it cannot be used, or NULL.
static const char *declare(const Section *d, ModSetting *s) {
    if (!valid_id(d->id)) return "a name is up to 40 of a-z, 0-9 and _";
    int32_t def;
    if (!d->text[0].label || !*d->text[0].label) return "it has no label";
    if (!d->def || !number(d->def, &def)) return "its default is no number";
    s->ntext = d->ntext;
    for (int k = 0; k < d->ntext; k++) {
        const SectionText *t = &d->text[k];
        s->text[k] = (ModSettingText){.lang = t->lang, .label = t->label && *t->label ? t->label : NULL, .desc = t->desc};
    }
    if (!s->text[0].desc) s->text[0].desc = "";
    if (d->type && !strcmp(d->type, "toggle")) {
        s->toggle = 1;
        s->n = 2;
        s->values[0] = 0, s->values[1] = 1;
    } else if (d->type && !strcmp(d->type, "choice")) {
        char *v[MOD_SETTING_VALUES], *names[MOD_SETTING_VALUES];
        s->n = d->values ? split(d->values, v) : 0;
        if (s->n < 2) return "a choice has 2 to 16 values";
        for (int i = 0; i < s->n; i++)
            if (!number(v[i], &s->values[i])) return "one of its values is no number";
        if (!d->text[0].names) return "names and values differ in number";
        for (int k = 0; k < d->ntext; k++) {
            if (!d->text[k].names) continue;
            if (split(d->text[k].names, names) != s->n) return "names and values differ in number";
            memcpy(s->text[k].names, names, (size_t)s->n * sizeof *names);
        }
    } else {
        return "its type is neither toggle nor choice";
    }
    for (s->def = 0; s->def < s->n && s->values[s->def] != def; s->def++) {}
    return s->def < s->n ? NULL : "its default is none of its values";
}

// The player's value from totk.ini, when it is one the setting still has.
static void read_choice(ModSetting *s) {
    const char *v = cfg_get(s->key);
    int32_t chosen;
    s->now = s->def;
    if (!v || !*v) return;
    if (number(v, &chosen))
        for (int i = 0; i < s->n; i++)
            if (s->values[i] == chosen) {
                s->now = i;
                return;
            }
    rt_log("mods: %s = %s is not a value of that setting; its default is used", s->key, v);
}

static void add(const ModInfo *m, const Section *d, uint64_t (*find)(const ModInfo *, const char *)) {
    if (!d->id) return;
    if (nsettings == MAX_SETTINGS) {
        rt_log("mods: %s: setting %s left out: more than %d settings", m->name, d->id, MAX_SETTINGS);
        return;
    }
    Setting *s = &settings[nsettings];
    memset(s, 0, sizeof *s);
    s->pub.mod = m->id;
    const char *why = declare(d, &s->pub);
    if (!why) {
        snprintf(s->pub.key, sizeof s->pub.key, "TOTK_MODSET_%s", d->id);
        for (char *p = s->pub.key; *p; p++) *p = (char)toupper((unsigned char)*p);
        for (int i = 0; i < nsettings; i++)
            if (!strcmp(settings[i].pub.key, s->pub.key)) why = "another setting in use has that name";
    }
    if (!why && find) {
        char symbol[sizeof SYMBOL + MAX_ID];
        snprintf(symbol, sizeof symbol, SYMBOL "%s", d->id);
        s->word = (volatile int32_t *)(uintptr_t)find(m, symbol);
        if (!s->word) why = "no plugin of the mod exports its word";
    }
    if (why) {
        rt_log("mods: %s: setting [%s] in settings.ini left out: %s", m->name, d->id, why);
        return;
    }
    read_choice(&s->pub);
    if (s->word) {
        *s->word = s->pub.values[s->pub.now];
        rt_log("mods: %s: setting %s = %d", m->name, d->id, s->pub.values[s->pub.now]);
    }
    nsettings++;
}

static void read_file(const ModInfo *m, uint64_t (*find)(const ModInfo *, const char *)) {
    char path[4300];
    snprintf(path, sizeof path, "%s/%s/settings.ini", mods_dir(), m->name);
    if (!plat_file_exists(path)) return;
    uint64_t size = 0;
    char *text = (char *)plat_file_read(path, &size);   // ends in a NUL past size
    char **more = text ? realloc(texts, (size_t)(ntexts + 1) * sizeof *texts) : NULL;
    if (more) texts = more;
    if (!more || size > MAX_FILE) {
        rt_log("mods: %s: settings.ini cannot be read or is over %d bytes", m->name, MAX_FILE);
        free(text);
        return;
    }
    texts[ntexts++] = text;
    char *p = !strncmp(text, "\xEF\xBB\xBF", 3) ? text + 3 : text;
    Section d = {0};
    for (char *next; p; p = next) {
        next = strchr(p, '\n');
        if (next) *next++ = 0;
        char *s = trim(p), *eq = strchr(s, '=');
        if (*s == '#' || *s == ';' || !*s) continue;
        if (*s == '[') {
            add(m, &d, find);
            d = (Section){.id = s + 1, .text[0].lang = "", .ntext = 1};
            s[strcspn(s, "]")] = 0;
            continue;
        }
        if (!eq) continue;
        *eq = 0;
        if (!d.id) {   // before the first section: the mod itself
            if (!strcmp(trim(s), "has_disabled_state") && !strcmp(trim(eq + 1), "1") && ncan_disable < MAX_SETTINGS)
                can_disable[ncan_disable++] = m->id;
            continue;
        }
        char *k = trim(s);
        char *v = trim(eq + 1);
        if (!strcmp(k, "type")) d.type = v;
        else if (!strcmp(k, "default")) d.def = v;
        else if (!strcmp(k, "values")) d.values = v;
        else {   // label, description and names, each also with a language: label.ru
            char *dot = strchr(k, '.');
            if (dot) *dot++ = 0;
            if (strcmp(k, "label") && strcmp(k, "description") && strcmp(k, "names")) continue;   // a newer format's
            SectionText *t = section_text(&d, dot ? dot : "");
            if (!t) continue;
            *(*k == 'l' ? &t->label : *k == 'd' ? &t->desc : &t->names) = v;
        }
    }
    add(m, &d, find);
}

void mod_settings_load(uint64_t (*find)(const ModInfo *, const char *)) {
    for (int i = 0; i < ntexts; i++) free(texts[i]);
    ntexts = nsettings = ncan_disable = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (m->enabled && m->problem == MOD_OK && m->nplugins) read_file(m, find);
    }
}

// The setting's word in one of m's plugins: a whole word of the module's .data or .bss.
static uint64_t plugin_word(const ModInfo *m, const char *symbol) {
    for (int i = 0; i < m->nplugins; i++) {
        const char *module = plugins_module(m->plugin_keys[i]);
        const RtLoaded *l = NULL;
        for (int k = 0; module && k < ldr_count(); k++)
            if (!strcmp(ldr_module(k)->name, module)) l = ldr_module(k);
        uint64_t a = l ? ldr_module_symbol(l, symbol) : 0;
        if (a && !(a & 3) && a >= l->base + l->data_off && a + 4 <= l->base + l->size) return a;
    }
    return 0;
}

void mod_settings_init(void) {
    if (rt_config()->plugin_init) return;   // the build's service run records a plugin's start with its own defaults
    mod_settings_load(plugin_word);
}

void mod_settings_list(void) { mod_settings_load(NULL); }

static const ModSettingText *text_in(const ModSetting *s, const char *lang) {
    for (int i = 1; i < s->ntext; i++)
        if (!strcmp(s->text[i].lang, lang)) return &s->text[i];
    return &s->text[0];
}
const char *mod_setting_label(const ModSetting *s, const char *lang) {
    const ModSettingText *t = text_in(s, lang);
    return t->label ? t->label : s->text[0].label;
}
const char *mod_setting_desc(const ModSetting *s, const char *lang) {
    const ModSettingText *t = text_in(s, lang);
    return t->desc ? t->desc : s->text[0].desc;
}
const char *mod_setting_name(const ModSetting *s, int value, const char *lang) {
    const ModSettingText *t = text_in(s, lang);
    return t->names[0] ? t->names[value] : s->text[0].names[value];
}

int mod_settings_can_disable(const ModInfo *m) {
    int says = 0;
    for (int i = 0; i < ncan_disable; i++) says |= can_disable[i] == m->id;
    for (int i = 0; says && i < nsettings; i++)
        if (settings[i].pub.mod == m->id) return 1;
    return 0;
}

int mod_settings_count(void) { return nsettings; }
const ModSetting *mod_settings_at(int i) { return i >= 0 && i < nsettings ? &settings[i].pub : NULL; }

void mod_settings_set(int i, int value) {
    if (i < 0 || i >= nsettings || value < 0 || value >= settings[i].pub.n) return;
    Setting *s = &settings[i];
    s->pub.now = value;
    if (s->word) *s->word = s->pub.values[value];
    char text[16];
    snprintf(text, sizeof text, "%d", s->pub.values[value]);
    cfg_set(s->pub.key, text);
}
