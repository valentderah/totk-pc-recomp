// Player mods: the scan of the mods folder, its order and switches (mods.h).
//
// One subfolder per mod, as emulators take them. The RomFS root is the first of <mod>/romfs, <mod>/romfslite (TKMM's
// name for it when it bypasses Atmosphere's RomFS build), <mod>/atmosphere/contents/<title>/romfs,
// <mod>/contents/<title>/romfs and <mod>/<title>/romfs that exists; the ExeFS and cheats folders likewise. A mod is
// listed whatever it holds; what the port cannot use is its problem, shown in the menu and logged, and never stops the
// start. romfs.c serves the RomFS files of the enabled mods, the top one winning a path.
//
// The order and the switches are totk.ini keys (cfg.c): TOTK_MODS_ORDER lists names top first, separated by '|' (a
// Windows file name cannot hold '|'; a folder whose name does on Linux is listed as unusable); a folder it does not name
// goes below the named ones, by name. TOTK_MODS_DISABLED lists the switched-off names. The menu changes the list in
// place and writes both keys; the scan's state is kept to tell the menu a restart is due. TOTK_MODS_NO_CODE lists the
// mods used without their code part (their switch "use without its code"; TOTK_MODS_WITHOUT_CODE = 1 is that switch on
// for every mod).
//
// The order decides every conflict, top mod winning: romfs.c serves the top mod's file, mods_exefs_apply stores the
// top mod's data bytes last and ranks each mod's patch sets by its position (rt_patch_rank), so at a code site several
// mods patch the top one's code runs (patches.c rt_patch_picks). What a mod won or lost goes into one conflict table
// (mods_conflict), which the menu and the log read.
//
// ExeFS patch files: an .ips or .pchtxt file in the exefs folder or in atmosphere/exefs_patches/<name>/ is for the game
// when its build id is main's (an IPS file's name, a pchtxt file's @nsobid line); others are another version's and
// counted. The setup builds every mod's files into patch sets and writes build-cache/exefs.status next to totk.exe
// (tools/exefs_patches.py has the format): a file whose line is missing or has another content hash waits for the
// rebuild at start (cheats.c), and its mod stays off until then. A file's writes into main's data (.rodata, .data,
// .bss) are lines of build-cache/exefs.data, stored into the loaded main before the game runs (mods_exefs_data), as
// emulators apply a patch file to the module before its dynamic linker runs.
//
// Code modules: an exefs/subsdk* file is a plugin that patches main from its own start-up on the Switch (exlaunch).
// The setup builds it in (tools/exefs_plugins.py, after the design in #845 by itaskaev2) and writes its line into
// build-cache/plugins.status (the format of exefs.status): `plugin`, its patch set mod_<hash> holds its hook sites and
// its init runs at every start (plugin_init.c); `unsupported`, the note says why the build refused it. A plugin without
// a line waits for the rebuild like an ExeFS patch file; one whose start differed from the build is listed in
// build-cache/plugins.stale (mods_plugin_off) and waits for it too. A replaced exefs/main is another game code the port
// cannot load. A code module the port cannot run (ModInfo.code names them) keeps its mod off unless it is used without
// its code, which also leaves out the ExeFS patch files the port cannot apply.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "host.h"
#include "mods.h"
#include "platform/platform.h"

#define TITLE "0100F2C0115B6000"
#define MAX_MODS 512

static ModInfo *mods;
static int nmods;
static char dir[2048];
static char start_order[MAX_MODS][256];   // names in the scan's order and their switches, for mods_changed
static int start_enabled[MAX_MODS], start_no_code[MAX_MODS];
#define MAX_CONFLICTS 1024
static ModConflict conflicts[MAX_CONFLICTS];
static int nconflicts;

// 1 when a file lies anywhere under path.
static int has_file_cb(const char *name, int kind, uint64_t size, void *ctx);
static int has_file(const char *path) {
    struct { const char *path; int found; } c = {path, 0};
    plat_fs_list(path, has_file_cb, &c);
    return c.found;
}
static int has_file_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    struct { const char *path; int found; } *c = ctx;
    if (kind == PLAT_FS_FILE) {
        c->found = 1;
    } else if (kind == PLAT_FS_DIR) {
        char sub[2100];
        if (snprintf(sub, sizeof sub, "%s/%s", c->path, name) < (int)sizeof sub) c->found = has_file(sub);
    }
    return !c->found;
}

// The first of the emulator and Atmosphere places of <mod>/<part> that is a folder, into out ("" none).
static void find_root(const char *mod, const char *part, char *out, size_t cap) {
    static const char *const forms[] = {"%s/%s", "%s/atmosphere/contents/" TITLE "/%s", "%s/contents/" TITLE "/%s",
                                        "%s/" TITLE "/%s"};
    for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
        if (snprintf(out, cap, forms[i], mod, part) < (int)cap && plat_dir_exists(out)) return;
    }
    out[0] = 0;
}

static int ends_with_ci(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !strcasecmp(s + n - t, tail);
}

// A code module of m the port cannot run, named in m->code.
static void code_unrun(ModInfo *m, const char *name) {
    size_t k = strlen(m->code);
    snprintf(m->code + k, sizeof m->code - k, "%s%s", k ? ", " : "", name);
}

static void plugin_file(ModInfo *m, const char *leaf);

// What the ExeFS folder holds: MOD_EXEFS for patches (.ips, .pchtxt), MOD_SUBSDK for code modules (subsdk* plugins, a
// replaced main). main.npdm alone is the process's metadata, not code: it counts as neither.
static int exefs_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    ModInfo *m = ctx;
    if (kind != PLAT_FS_FILE) return 1;
    if (ends_with_ci(name, ".ips") || ends_with_ci(name, ".pchtxt")) {
        m->kind |= MOD_EXEFS;
    } else if (!strncasecmp(name, "subsdk", 6)) {
        m->kind |= MOD_SUBSDK;
        plugin_file(m, name);
    } else if (!strcasecmp(name, "main")) {
        m->kind |= MOD_SUBSDK;
        code_unrun(m, name);
    }
    return 1;
}

// MOD_CHEATS when the cheats folder holds an Atmosphere cheat file (<build id>.txt).
static int cheats_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    if (kind == PLAT_FS_FILE && ends_with_ci(name, ".txt")) *(int *)ctx |= MOD_CHEATS;
    return 1;
}

// 1 when name is one of the '|'-separated names of list.
static int listed(const char *list, const char *name) {
    size_t n = strlen(name);
    for (const char *p = list; p && *p;) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len == n && !memcmp(p, name, n)) return 1;
        p = bar ? bar + 1 : NULL;
    }
    return 0;
}

// The position of name in the '|'-separated list, or -1.
static int list_pos(const char *list, const char *name) {
    size_t n = strlen(name);
    int k = 0;
    for (const char *p = list; p && *p; k++) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len == n && !memcmp(p, name, n)) return k;
        p = bar ? bar + 1 : NULL;
    }
    return -1;
}

static const char *order_list;   // TOTK_MODS_ORDER while sorting
static int by_order(const void *a, const void *b) {
    const ModInfo *x = a, *y = b;
    int px = list_pos(order_list, x->name), py = list_pos(order_list, y->name);
    if (px >= 0 && py >= 0) return px - py;
    if (px >= 0 || py >= 0) return px >= 0 ? -1 : 1;
    return strcmp(x->name, y->name);
}

static const char *problem_name(ModProblem p) {
    switch (p) {
    case MOD_EMPTY: return "empty";
    case MOD_PLUGIN:
        return "has a code module (subsdk or main), not supported; the whole mod stays off (its switch \"use without "
               "its code\" uses the rest of it)";
    case MOD_EXEFS_LATER: return "ExeFS patches wait for a rebuild of the game code; the whole mod stays off";
    case MOD_EXEFS_UNSUPPORTED:
        return "an ExeFS patch file cannot be applied; the whole mod stays off (its switch \"use without its code\" "
               "uses the rest of it)";
    case MOD_EXEFS_OTHER: return "its ExeFS patches are for another game version";
    case MOD_BAD_NAME: return "its folder name holds '|', which the order list uses; rename the folder";
    default: return "ok";
    }
}

// ---- ExeFS patch files

static uint32_t fnv(const void *p, size_t n) {
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x01000193u;
    return h;
}

const char *mods_main_build_id(void) {
    static char bid[65];
    static int read;
    if (read) return bid;
    read = 1;
    char path[2100];
    snprintf(path, sizeof path, "%s/main", rt_config()->exefs);
    PlatFile *f = plat_file_open(path);
    uint8_t head[0x60];
    int ok = f && plat_file_pread(f, head, sizeof head, 0) == sizeof head && !memcmp(head, "NSO0", 4);
    if (f) plat_file_close(f);
    for (int i = 0; ok && i < 32; i++) snprintf(bid + 2 * i, 3, "%02x", head[0x40 + i]);
    return bid;
}

// 1 when hex (any case; trailing zeros left out or not) names main's build id; also when main's is unknown.
static int same_build(const char *hex, size_t n) {
    const char *bid = mods_main_build_id();
    if (!*bid) return 1;
    if (!n || n > 64) return 0;
    for (size_t i = 0; i < 64; i++) {
        char c = i < n ? hex[i] : '0';
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (c != bid[i]) return 0;
    }
    return 1;
}

// build-cache/<name> next to totk.exe, read once into *text; "" when there is none (mods_probe_cache sets the text).
static char *status_text, *data_text;
static int no_stale_file;   // --probe-mods: plugins.stale stays in memory
static const char *build_cache(const char *name, char **text) {
    if (*text) return *text;
    char path[2100];
    uint64_t n = 0;
    if (plat_exe_path(path, sizeof path)) {
        char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
        if (back > cut) cut = back;
        if (cut && snprintf(cut + 1, sizeof path - (size_t)(cut + 1 - path), "build-cache/%s", name) <
                       (int)(sizeof path - (size_t)(cut + 1 - path)))
            *text = (char *)plat_file_read(path, &n);
    }
    if (!*text) *text = calloc(1, 1);
    return *text;
}

static char *plugin_status_text, *plugin_stale_text;
static const char *exefs_status(void) { return build_cache("exefs.status", &status_text); }
static const char *exefs_data(void) { return build_cache("exefs.data", &data_text); }
static const char *plugin_status(void) { return build_cache("plugins.status", &plugin_status_text); }
static const char *plugin_stale(void) { return build_cache("plugins.stale", &plugin_stale_text); }

// The line of key in a status text: its kind, built-in sets and note, NUL-terminated copies; 0 when none.
static int status_in(const char *text, const char *key, const char *content, char *kind, char *over, char *note) {
    char want[20];
    snprintf(want, sizeof want, "%s\t%s\t", key, content);
    for (const char *line = text; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 18 && !memcmp(line, want, 18)) {
            char copy[600];   // the line after the two hashes, without the next line
            size_t rest = len - 18;
            snprintf(copy, sizeof copy, "%.*s", (int)(rest < sizeof copy ? rest : sizeof copy - 1), line + 18);
            char *t1 = strchr(copy, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
            if (!t1 || !t2) return 0;
            *t1 = *t2 = 0;
            char *r = strchr(t2 + 1, '\r');
            if (r) *r = 0;
            snprintf(kind, 16, "%s", copy);
            snprintf(over, 256, "%s", strcmp(t1 + 1, "-") ? t1 + 1 : "");
            snprintf(note, 256, "%s", t2 + 1);
            return 1;
        }
        line = end ? end + 1 : line + len;
    }
    return 0;
}

static int status_line(const char *key, const char *content, char *kind, char *over, char *note) {
    return status_in(exefs_status(), key, content, kind, over, note);
}

// The reason plugins.stale gives for key and content, or NULL.
static const char *stale_reason(const char *key, const char *content, char *out, size_t cap) {
    char want[20];
    snprintf(want, sizeof want, "%s\t%s\t", key, content);
    for (const char *line = plugin_stale(); *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > 18 && !memcmp(line, want, 18)) {
            size_t n = len - 18;
            if (n && line[len - 1] == '\r') n--;
            snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), line + 18);
            return out;
        }
        line = end ? end + 1 : line + len;
    }
    return NULL;
}

// A built plugin and a code patch each take one set. A full table says nothing about what the build refused.
static int add_set(ModInfo *m, const char *leaf, uint32_t key, const char *over) {
    if (m->nsets >= MOD_MAX_SETS) {
        rt_log("mods: %s: cannot add %s: more than %d patch sets in one mod", m->name, leaf, MOD_MAX_SETS);
        return 0;
    }
    m->sets[m->nsets++] = key;
    size_t at = strlen(m->overrides);
    if (*over) snprintf(m->overrides + at, sizeof m->overrides - at, "%s%s", at ? "," : "", over);
    return 1;
}

// One exefs/subsdk* file of m: a built plugin joins its patch sets, a refused one is code it cannot run, one the build
// lacks (or whose start differed from the build) waits for the rebuild.
static void plugin_file(ModInfo *m, const char *leaf) {
    char path[4300], rel[600];
    snprintf(path, sizeof path, "%s/%s", m->exefs, leaf);
    size_t root = strlen(dir) + 1 + strlen(m->name) + 1;   // m->exefs is <dir>/<mod>/<exefs place>
    snprintf(rel, sizeof rel, "%s/%s/%s", m->name, strlen(m->exefs) > root ? m->exefs + root : "exefs", leaf);
    uint64_t n = 0;
    char *data = (char *)plat_file_read(path, &n);
    if (!data) {
        rt_log("mods: %s: cannot read %s", m->name, path);
        code_unrun(m, leaf);
        return;
    }
    char key[9], content[9], kind[16], over[256], note[256], stale[256];
    snprintf(key, sizeof key, "%08X", fnv(rel, strlen(rel)));
    snprintf(content, sizeof content, "%08X", fnv(data, (size_t)n));
    free(data);
    if (!status_in(plugin_status(), key, content, kind, over, note) || stale_reason(key, content, stale, sizeof stale)) {
        m->pending++;
        m->pending_key = (m->pending_key ^ fnv(key, 8)) * 0x01000193u;
        m->pending_key = (m->pending_key ^ fnv(content, 8)) * 0x01000193u;
        return;
    }
    if (!strcmp(kind, "plugin")) {
        uint32_t k = (uint32_t)strtoul(key, NULL, 16);
        if (!add_set(m, leaf, k, over)) {
            code_unrun(m, leaf);
            return;
        }
        m->plugin_keys[m->nplugins] = k;
        m->plugin_contents[m->nplugins++] = (uint32_t)strtoul(content, NULL, 16);
        const char *hooks = strstr(note, ", ");
        m->plugin_hooks += hooks ? atoi(hooks + 2) : 0;
    } else {
        code_unrun(m, leaf);
        if (*note && !m->plugin_note[0]) {
            snprintf(m->plugin_file, sizeof m->plugin_file, "%s", leaf);
            snprintf(m->plugin_note, sizeof m->plugin_note, "%s", note);
        }
    }
}

typedef struct {
    ModInfo *m;
    const char *folder, *rel;   // the folder listed and its path in the mod
    int unsupported;
} ExefsWalk;

// One file of an exefs folder: its build, then its status line.
static int exefs_file_cb(const char *leaf, int kind, uint64_t size, void *ctx) {
    (void)size;
    ExefsWalk *w = ctx;
    ModInfo *m = w->m;
    int ips = ends_with_ci(leaf, ".ips");
    if (kind != PLAT_FS_FILE || (!ips && !ends_with_ci(leaf, ".pchtxt"))) return 1;
    m->kind |= MOD_EXEFS;
    char path[4300], rel[600];
    snprintf(path, sizeof path, "%s/%s", w->folder, leaf);
    snprintf(rel, sizeof rel, "%s/%s/%s", m->name, w->rel, leaf);
    uint64_t n = 0;
    char *data = (char *)plat_file_read(path, &n);
    if (!data) {
        rt_log("mods: %s: cannot read %s", m->name, path);
        return 1;
    }
    int for_main;
    if (ips) {
        for_main = same_build(leaf, strlen(leaf) - 4);
    } else {
        // After "@nsobid-" at the start of a line. As in tools/exefs_patches.py parse_pchtxt, blanks may come before
        // it, and before the first line the UTF-8 byte order mark some editors save.
        char *id = NULL, *p = data, *end = data + n;
        if (n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3;
        while (!id && p) {
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (end - p > 8 && !memcmp(p, "@nsobid-", 8)) id = p + 8;
            p = memchr(p, '\n', (size_t)(end - p));
            if (p) p++;
        }
        size_t len = 0;
        while (id && id + len < data + n && isxdigit((unsigned char)id[len])) len++;
        for_main = id && same_build(id, len);
    }
    char key[9], content[9], kind_s[16], over[256], note[256];
    snprintf(key, sizeof key, "%08X", fnv(rel, strlen(rel)));
    snprintf(content, sizeof content, "%08X", fnv(data, (size_t)n));
    free(data);
    if (!for_main) {
        m->other_version++;
        return 1;
    }
    if (!status_line(key, content, kind_s, over, note)) {
        m->pending++;
        m->pending_key = (m->pending_key ^ fnv(key, 8)) * 0x01000193u;
        m->pending_key = (m->pending_key ^ fnv(content, 8)) * 0x01000193u;
        return 1;
    }
    if (!strcmp(kind_s, "unsupported")) {
        if (!m->unsupported) snprintf(m->note, sizeof m->note, "%s: %s", leaf, note);
        m->unsupported++;
        w->unsupported = 1;
    } else if (!strcmp(kind_s, "code")) {
        if (!add_set(m, leaf, (uint32_t)strtoul(key, NULL, 16), over)) {
            if (!m->unsupported) snprintf(m->note, sizeof m->note, "%s", leaf);
            m->unsupported++;
            w->unsupported = 1;
            return 1;   // this file's data writes stay out with its code
        }
    } else if (!strcmp(kind_s, "data")) {
        if (m->ndata >= (int)(sizeof m->data / sizeof *m->data)) {
            rt_log("mods: %s: cannot add %s: more than %d data-only ExeFS patch files in one mod", m->name, leaf,
                   (int)(sizeof m->data / sizeof *m->data));
            if (!m->unsupported) snprintf(m->note, sizeof m->note, "%s", leaf);
            m->unsupported++;
            w->unsupported = 1;
            return 1;   // this file's data writes stay out so data_bytes matches owns()
        }
        m->data[m->ndata++] = (uint32_t)strtoul(key, NULL, 16);
    } else if (!strcmp(kind_s, "other")) {
        m->other_version++;
    }
    unsigned long bytes;   // a code or data file's data writes: exefs.data must hold them all (mods_exefs_data)
    if ((!strcmp(kind_s, "code") || !strcmp(kind_s, "data")) && sscanf(note, "data %lu", &bytes) == 1)
        m->data_bytes += (uint32_t)bytes;
    return 1;
}

// atmosphere/exefs_patches/<name>/ of a mod: each <name> folder's files.
static int exefs_patches_cb(const char *leaf, int kind, uint64_t size, void *ctx) {
    (void)size;
    ExefsWalk *w = ctx;
    if (kind != PLAT_FS_DIR) return 1;
    char folder[4300], rel[600];
    snprintf(folder, sizeof folder, "%s/%s", w->folder, leaf);
    snprintf(rel, sizeof rel, "atmosphere/exefs_patches/%s", leaf);
    ExefsWalk sub = {w->m, folder, rel, 0};
    plat_fs_list(folder, exefs_file_cb, &sub);
    w->unsupported |= sub.unsupported;
    return 1;
}

// The ExeFS patch files of mod m (folder path): 1 when one cannot be applied.
static int exefs_check(ModInfo *m, const char *path) {
    ExefsWalk w = {m, m->exefs, m->exefs + strlen(path) + 1, 0};
    if (m->exefs[0]) plat_fs_list(m->exefs, exefs_file_cb, &w);
    char patches[2200];
    snprintf(patches, sizeof patches, "%s/atmosphere/exefs_patches", path);
    ExefsWalk at = {m, patches, "", 0};
    if (plat_dir_exists(patches)) plat_fs_list(patches, exefs_patches_cb, &at);
    return w.unsupported || at.unsupported;
}

// One mod folder of the scan.
static int scan_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const char *disabled = ctx;
    if (kind != PLAT_FS_DIR) return 1;
    if (nmods == MAX_MODS) {
        rt_log("mods: more than %d folders in %s; the rest are left out", MAX_MODS, dir);
        return 0;
    }
    ModInfo *m = &mods[nmods];
    memset(m, 0, sizeof *m);
    m->id = nmods;
    char path[2100];
    if (snprintf(m->name, sizeof m->name, "%s", name) >= (int)sizeof m->name ||
        snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) {
        rt_log("mods: %s: name too long, left out", name);
        return 1;
    }
    find_root(path, "romfs", m->romfs, sizeof m->romfs);
    if (!m->romfs[0]) find_root(path, "romfslite", m->romfs, sizeof m->romfs);
    find_root(path, "exefs", m->exefs, sizeof m->exefs);
    find_root(path, "cheats", m->cheats, sizeof m->cheats);
    if (m->romfs[0] && has_file(m->romfs)) m->kind |= MOD_ROMFS;
    if (m->exefs[0]) plat_fs_list(m->exefs, exefs_cb, m);
    if (m->cheats[0]) plat_fs_list(m->cheats, cheats_cb, &m->kind);
    int unsupported = exefs_check(m, path);
    // A mod whose code part the port cannot use is off as a whole: its RomFS files may expect that code. Used without
    // its code (its switch, or mods_without_code = 1 for every mod), the code modules (m->code) and the ExeFS patch
    // files the port cannot apply are left out and the rest of the mod is used, when it has a rest. Each plugin of a
    // mod is built or refused on its own (tools/exefs_plugins.py), so a built plugin is such a rest too.
    m->no_code = listed(cfg_get("TOTK_MODS_NO_CODE"), m->name);
    m->without_code = m->no_code || cfg_bool("TOTK_MODS_WITHOUT_CODE");
    int usable = m->nsets || m->ndata || m->kind & (MOD_ROMFS | MOD_CHEATS);
    int code_off = m->code[0] && (!m->without_code || !(m->kind & (MOD_ROMFS | MOD_EXEFS | MOD_CHEATS) || m->nplugins));
    m->problem = strchr(m->name, '|')                             ? MOD_BAD_NAME
               : code_off                                         ? MOD_PLUGIN
               : unsupported && (!m->without_code || !usable)     ? MOD_EXEFS_UNSUPPORTED
               : m->pending                                       ? MOD_EXEFS_LATER
               : usable                                           ? MOD_OK
               : m->kind & MOD_EXEFS                              ? MOD_EXEFS_OTHER
                                                                  : MOD_EMPTY;
    m->enabled = !listed(disabled, m->name);
    nmods++;
    return 1;
}

// The mods folder into out: TOTK_MODS_DIR, else <dir of totk.exe>/mods. 0 when the exe's path is unknown.
static int mods_folder(char *out, size_t cap) {
    const char *d = cfg_get("TOTK_MODS_DIR");
    if (d && *d) return snprintf(out, cap, "%s", d) < (int)cap;
    char exe[2048];
    if (!plat_exe_path(exe, sizeof exe)) return 0;
    char *cut = strrchr(exe, '/'), *back = strrchr(exe, '\\');
    if (back > cut) cut = back;
    if (!cut) return 0;
    *cut = 0;
    return snprintf(out, cap, "%s/mods", exe) < (int)cap;
}

typedef struct {
    const char *folder, *disabled;
    void (*cb)(const char *name, const char *romfs, void *ctx);
    void *ctx;
} Peek;

static int peek_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    const Peek *pk = ctx;
    if (kind != PLAT_FS_DIR || listed(pk->disabled, name)) return 1;
    char path[2100], romfs[2048];
    if (snprintf(path, sizeof path, "%s/%s", pk->folder, name) >= (int)sizeof path) return 1;
    find_root(path, "romfs", romfs, sizeof romfs);
    if (!romfs[0]) find_root(path, "romfslite", romfs, sizeof romfs);
    if (romfs[0]) pk->cb(name, romfs, pk->ctx);
    return 1;
}

void mods_peek_romfs(void (*cb)(const char *name, const char *romfs, void *ctx), void *ctx) {
    char folder[2048];
    if (!mods_folder(folder, sizeof folder) || !plat_dir_exists(folder)) return;
    Peek pk = {folder, cfg_get("TOTK_MODS_DISABLED"), cb, ctx};
    plat_fs_list(folder, peek_cb, &pk);
}

static int scanned;

void mods_scan(void) {
    if (scanned) return;
    scanned = 1;
    if (!mods_folder(dir, sizeof dir)) return;
    if (!plat_dir_exists(dir)) {
        rt_log("mods: no folder %s", dir);
        return;
    }
    mods = calloc(MAX_MODS, sizeof *mods);
    if (!mods) return;
    plat_fs_list(dir, scan_cb, (void *)cfg_get("TOTK_MODS_DISABLED"));
    order_list = cfg_get("TOTK_MODS_ORDER");
    qsort(mods, nmods, sizeof *mods, by_order);
    order_list = NULL;
    for (int i = 0; i < nmods; i++) {
        snprintf(start_order[i], sizeof start_order[i], "%s", mods[i].name);
        start_enabled[i] = mods[i].enabled;
        start_no_code[i] = mods[i].no_code;
        const ModInfo *m = &mods[i];
        rt_log("mods: %s: %s,%s%s%s%s%s, %s%s%s", m->name, m->enabled ? "on" : "off", m->kind & MOD_ROMFS ? " romfs" : "",
               m->kind & MOD_EXEFS ? " exefs" : "", m->kind & MOD_SUBSDK ? " subsdk" : "",
               m->kind & MOD_CHEATS ? " cheats" : "", m->kind ? "" : " no files", problem_name(m->problem),
               m->note[0] ? ": " : "", m->note);
        if (m->code[0] && m->problem != MOD_PLUGIN)
            rt_log("mods: %s: used without its code: its code module (%s) does not load; the rest of the mod is used",
                   m->name, m->code);
        if (m->unsupported && m->problem != MOD_EXEFS_UNSUPPORTED)
            rt_log("mods: %s: used without its code: %u ExeFS patch files the port cannot apply are left out (%s); the "
                   "rest of the mod is used", m->name, m->unsupported, m->note);
    }
    rt_log("mods: %d folders in %s", nmods, dir);
}

// ---- ExeFS data writes (build-cache/exefs.data; tools/exefs_patches.py data_line has the format)

// 1 when key names one of m's usable ExeFS patch files: one with a patch set, or one with data writes only.
static int owns(const ModInfo *m, uint32_t key) {
    for (int k = 0; k < m->nsets; k++)
        if (m->sets[k] == key) return 1;
    for (int k = 0; k < m->ndata; k++)
        if (m->data[k] == key) return 1;
    return 0;
}

static int hex_digit(char c) {
    return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f'   ? c - 'a' + 10
         : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                  : -1;
}

// One line: "<file hash>\t<content hash>\t<offset in main>\t<bytes>[\tbase]", all hex. 0 when malformed.
typedef struct { char key[9], content[9]; uint64_t off; uint8_t bytes[256]; int n, base; } DataRun;
static int parse_run(const char *line, size_t len, DataRun *r) {
    char copy[1100], *f[6];
    if (len >= sizeof copy) return 0;
    memcpy(copy, line, len);
    copy[len] = 0;
    int nf = 0;
    for (char *p = copy; p && nf < 6; nf++) {
        f[nf] = p;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    if (nf < 4 || nf > 5 || strlen(f[0]) != 8 || strlen(f[1]) != 8) return 0;
    memcpy(r->key, f[0], 9);
    memcpy(r->content, f[1], 9);
    char *end;
    r->off = strtoull(f[2], &end, 16);
    size_t hex = strlen(f[3]);
    if (!*f[2] || *end || !hex || hex % 2 || hex / 2 > sizeof r->bytes) return 0;
    r->n = (int)(hex / 2);
    for (int i = 0; i < r->n; i++) {
        int hi = hex_digit(f[3][2 * i]), lo = hex_digit(f[3][2 * i + 1]);
        if (hi < 0 || lo < 0) return 0;
        r->bytes[i] = (uint8_t)(hi << 4 | lo);
    }
    r->base = nf == 5;
    return nf == 4 || (!strcmp(f[4], "base") && r->n == 8);
}

// Stores n bytes into the loaded main at a: a read-only page (.rodata, loader.c seal) is writable for its part of the
// copy only, as cheats.c wr_main does. 0 when a page is neither readable nor writable.
static int store_main(uint64_t a, const uint8_t *from, int n) {
    while (n > 0) {
        uint64_t page = a & ~0xFFFull, end;
        int k = (int)(page + 0x1000 - a);
        if (k > n) k = n;
        int prot = plat_mem_state(page, page + 0x1000, &end);
        if (prot != PLAT_PROT_READ && prot != PLAT_PROT_RW) return 0;
        if (prot == PLAT_PROT_READ && !plat_mem_protect(page, 0x1000, PLAT_PROT_RW)) return 0;
        memcpy((void *)(uintptr_t)a, from, (size_t)k);
        if (prot == PLAT_PROT_READ) plat_mem_protect(page, 0x1000, PLAT_PROT_READ);
        a += (uint64_t)k;
        from += k;
        n -= k;
    }
    return 1;
}

long mods_exefs_data(const ModInfo *m, uint64_t base, uint64_t size, uint64_t code_end,
                     int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    if (!store) store = store_main;
    long total = 0, found = 0;
    for (int pass = 0; pass < 2; pass++) {   // pass 0 checks every line, pass 1 stores
        // exefs.data must hold every byte the status lines count: one missing or cut short would leave the code
        // patches on without their data
        if (pass && found != (long)m->data_bytes) {
            rt_log("mods: %s: build-cache/exefs.data holds %ld of the %u bytes its ExeFS patch files write", m->name,
                   found, m->data_bytes);
            return -1;
        }
        for (const char *line = exefs_data(), *next; *line; line = next) {
            const char *nl = strchr(line, '\n');
            size_t len = nl ? (size_t)(nl - line) : strlen(line);
            next = nl ? nl + 1 : line + len;
            if (len && line[len - 1] == '\r') len--;
            char key[9];
            snprintf(key, sizeof key, "%.*s", (int)(len < 8 ? len : 8), line);
            if (!len || *line == '#' || !owns(m, (uint32_t)strtoul(key, NULL, 16))) continue;
            DataRun r;
            char kind[16], over[256], note[256];
            // a line whose file the status does not list as built (another content) or that leaves main's data: the
            // two build-cache files and this build disagree
            if (!parse_run(line, len, &r) || !status_line(r.key, r.content, kind, over, note) ||
                (strcmp(kind, "code") && strcmp(kind, "data")) || r.off < code_end || r.off > size ||
                (uint64_t)r.n > size - r.off) {
                rt_log("mods: %s: a line of build-cache/exefs.data does not fit this build: %.*s", m->name, (int)len,
                       line);
                return -1;
            }
            if (!pass) {
                found += r.n;
                continue;
            }
            if (r.base) {   // a DT_RELR word holds its addend; the dynamic linker adds the module's base
                uint64_t w;
                memcpy(&w, r.bytes, 8);
                w += base;
                memcpy(r.bytes, &w, 8);
            }
            if (!store(base + r.off, r.bytes, r.n)) {
                rt_log("mods: %s: cannot write main+%#llx", m->name, (unsigned long long)r.off);
                return -1;
            }
            total += r.n;
        }
    }
    return total;
}

static char *dup_text(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

void mods_probe_cache(const char *status, const char *data) {
    free(status_text);
    free(data_text);
    status_text = dup_text(status);
    data_text = dup_text(data);
}

void mods_probe_plugins(const char *status, const char *stale) {
    free(plugin_status_text);
    free(plugin_stale_text);
    plugin_status_text = dup_text(status);
    plugin_stale_text = dup_text(stale);
    no_stale_file = status != NULL;
}

void mods_rescan(void) {
    free(mods);
    mods = NULL;
    nmods = 0;
    nconflicts = 0;
    scanned = 0;
}

// ---- RomFS conflict scan for --config (where romfs.c does not run)
typedef struct {
    char *path;
    uint64_t hash;
    int owner_id;
} RfsEntry;

typedef struct {
    RfsEntry *slots;
    size_t cap, count;
} RfsTable;

static uint64_t rfs_hash(const char *s) {
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + 32);
        else if (c == '\\') c = '/';
        h ^= c;
        h *= 1099511628211ull;
    }
    return h ? h : 1;
}

static int rfs_grow(RfsTable *t) {
    size_t ncap = t->cap ? t->cap * 2 : 1024;
    RfsEntry *ns = calloc(ncap, sizeof *ns);
    if (!ns) return 0;
    for (size_t i = 0; i < t->cap; i++) {
        if (!t->slots[i].hash) continue;
        size_t idx = (size_t)(t->slots[i].hash & (ncap - 1));
        while (ns[idx].hash) idx = (idx + 1) & (ncap - 1);
        ns[idx] = t->slots[i];
    }
    free(t->slots);
    t->slots = ns;
    t->cap = ncap;
    return 1;
}

// Returns existing owner_id when already present, else inserts owner_id and returns -1.
static int rfs_insert(RfsTable *t, const char *rel, int owner_id) {
    if (t->count * 2 >= t->cap && !rfs_grow(t)) return -1;
    uint64_t h = rfs_hash(rel);
    size_t idx = (size_t)(h & (t->cap - 1));
    while (t->slots[idx].hash) {
        if (t->slots[idx].hash == h && !strcasecmp(t->slots[idx].path, rel))
            return t->slots[idx].owner_id;
        idx = (idx + 1) & (t->cap - 1);
    }
    t->slots[idx].path = strdup(rel);
    t->slots[idx].hash = h;
    t->slots[idx].owner_id = owner_id;
    t->count++;
    return -1;
}

typedef struct {
    RfsTable *tbl;
    ModInfo *mod;
    const char *root;
    const char *rel_prefix;
} RfsWalk;

static int rfs_walk_cb(const char *name, int kind, uint64_t size, void *ctx);
static void rfs_walk_dir(RfsTable *tbl, ModInfo *m, const char *full, const char *rel) {
    RfsWalk w = {tbl, m, full, rel};
    plat_fs_list(full, rfs_walk_cb, &w);
}

static int rfs_walk_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    RfsWalk *w = ctx;
    if (!name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 1;
    char full[2400], rel[2048];
    if (snprintf(full, sizeof full, "%s/%s", w->root, name) >= (int)sizeof full) return 1;
    if (w->rel_prefix && w->rel_prefix[0]) {
        if (snprintf(rel, sizeof rel, "%s/%s", w->rel_prefix, name) >= (int)sizeof rel) return 1;
    } else {
        if (snprintf(rel, sizeof rel, "%s", name) >= (int)sizeof rel) return 1;
    }
    if (kind == PLAT_FS_DIR) {
        rfs_walk_dir(w->tbl, w->mod, full, rel);
    } else if (kind == PLAT_FS_FILE) {
        int owner = rfs_insert(w->tbl, rel, w->mod->id);
        if (owner >= 0 && owner != w->mod->id) {
            mods_conflict(owner, w->mod->id, MOD_PART_FILES, 1);
            w->mod->overridden++;
        } else {
            w->mod->added++;
        }
    }
    return 1;
}

void mods_scan_romfs_conflicts(void) {
    int keep = 0;
    for (int i = 0; i < nconflicts; i++)
        if (conflicts[i].part != MOD_PART_FILES) conflicts[keep++] = conflicts[i];
    nconflicts = keep;
    for (int i = 0; i < nmods; i++) {
        mods[i].replaced = 0;
        mods[i].added = 0;
        mods[i].overridden = 0;
    }
    RfsTable tbl = {0};
    for (int i = 0; i < nmods; i++) {
        if (!mods[i].enabled || mods[i].problem != MOD_OK || !mods[i].romfs[0]) continue;
        rfs_walk_dir(&tbl, &mods[i], mods[i].romfs, "");
    }
    for (size_t i = 0; i < tbl.cap; i++) free(tbl.slots[i].path);
    free(tbl.slots);
}

// ---- the conflict table

void mods_conflict(int winner, int loser, ModPart part, uint32_t count) {
    for (int i = 0; i < nconflicts; i++) {
        ModConflict *c = &conflicts[i];
        if (c->winner == winner && c->loser == loser && c->part == part) {
            c->count += count;
            return;
        }
    }
    if (nconflicts == MAX_CONFLICTS) return;   // a mod list with more pairs than that: the rest goes unshown
    conflicts[nconflicts++] = (ModConflict){winner, loser, part, count};
}

int mods_conflict_count(void) { return nconflicts; }
const ModConflict *mods_conflict_at(int i) { return i >= 0 && i < nconflicts ? &conflicts[i] : NULL; }

const ModInfo *mods_by_id(int id) {
    for (int i = 0; i < nmods; i++)
        if (mods[i].id == id) return &mods[i];
    return NULL;
}

void mods_conflicts_log(ModPart part) {
    static const char *const unit[MOD_PARTS] = {"files", "bytes of main's data", "code sites"};
    for (int i = 0; i < nconflicts; i++) {
        const ModConflict *c = &conflicts[i];
        const ModInfo *w = mods_by_id(c->winner), *l = mods_by_id(c->loser);
        if (c->part != part || !w || !l) continue;
        rt_log("mods: %s: overrides %s at %u %s", w->name, l->name, c->count, unit[part]);
        rt_log("mods: %s: %u %s overridden by %s", l->name, c->count, unit[part], w->name);
    }
}

// Switches the patch set mod_<key> on and gives it rank; -1 when this build lacks it (logged).
static int set_on(const ModInfo *m, uint32_t key, int rank) {
    char name[32];
    snprintf(name, sizeof name, "mod_%08x", key);
    int set = rt_patch_set(name);
    if (set >= 0) {
        rt_patch_rank(set, rank);
        rt_patch_switch(set, 1);
    } else {
        rt_log("mods: %s: patch set %s is not in this build", m->name, name);
    }
    return set;
}

// The mod in use whose ExeFS patch file has the patch set, NULL for a set of no mod.
static const ModInfo *set_owner(int set) {
    const char *name = rt_patch_name(set);
    if (!name || strncmp(name, "mod_", 4)) return NULL;
    uint32_t key = (uint32_t)strtoul(name + 4, NULL, 16);
    for (int i = 0; i < nmods; i++)
        for (int k = 0; start_enabled[i] && mods[i].problem == MOD_OK && k < mods[i].nsets; k++)
            if (mods[i].sets[k] == key) return &mods[i];
    return NULL;
}

// The contested code sites (patches.c): which mod's code runs at each, logged, and one site per losing mod in the
// conflict table. Two files of one mod on one site are no conflict: the later file in the mod runs (the tie rule of
// rt_patch_picks, as emulators apply a mod's files in name order, each over the one before).
static void code_conflicts(void) {
    int logged = 0, contested = 0;
    for (int i = 0; i < rt_patch_pick_count(); i++) {
        const RtPatchPick *p = rt_patch_pick_at(i);
        int w = rt_patch_pick_winner(i);
        const ModInfo *wm = w >= 0 ? set_owner(p->sets[w]) : NULL;
        if (!wm) continue;
        char lost[512] = "";
        const ModInfo *seen[16];
        int nseen = 0;
        for (int j = 0; j < p->nsets; j++) {
            const ModInfo *lm = j != w && rt_patch_enabled(p->sets[j]) ? set_owner(p->sets[j]) : NULL;
            int dup = !lm || lm == wm;
            for (int k = 0; !dup && k < nseen; k++) dup = seen[k] == lm;
            if (dup) continue;
            if (nseen < 16) seen[nseen++] = lm;
            mods_conflict(wm->id, lm->id, MOD_PART_CODE, 1);
            size_t at = strlen(lost);
            snprintf(lost + at, sizeof lost - at, "%s%s", at ? ", " : "", lm->name);
        }
        if (!*lost) continue;
        contested++;
        if (logged++ < 32)
            rt_log("mods: code site %s+%#x: %s's patch runs; %s's stays off (higher in the list wins)", p->module,
                   p->offset, wm->name, lost);
    }
    if (logged > 32) rt_log("mods: %d more contested code sites", logged - 32);
    if (contested) mods_conflicts_log(MOD_PART_CODE);
}

// The data bytes stored at start, by mod: the overlaps are data conflicts.
typedef struct { uint64_t addr; int n, id, pos; } DataSpan;
static DataSpan *spans;
static int nspans, cap_spans, span_id, span_pos;
static int (*span_store)(uint64_t addr, const uint8_t *bytes, int n);

static int record_store(uint64_t addr, const uint8_t *bytes, int n) {
    if (!(span_store ? span_store : store_main)(addr, bytes, n)) return 0;
    if (nspans == cap_spans) {
        int cap = cap_spans ? 2 * cap_spans : 256;
        DataSpan *grown = realloc(spans, (size_t)cap * sizeof *spans);
        if (!grown) return 1;   // stored; only its conflict goes unseen
        spans = grown, cap_spans = cap;
    }
    spans[nspans++] = (DataSpan){addr, n, span_id, span_pos};
    return 1;
}

static int by_addr(const void *a, const void *b) {
    uint64_t x = ((const DataSpan *)a)->addr, y = ((const DataSpan *)b)->addr;
    return (x > y) - (x < y);
}

// Bytes two mods both wrote: the higher one's stayed (mods_exefs_apply stores bottom first).
static void data_conflicts(void) {
    qsort(spans, (size_t)nspans, sizeof *spans, by_addr);
    int any = 0;
    for (int i = 0; i < nspans; i++) {
        uint64_t end = spans[i].addr + (uint64_t)spans[i].n;
        for (int j = i + 1; j < nspans && spans[j].addr < end; j++) {
            if (spans[j].id == spans[i].id) continue;
            uint64_t jend = spans[j].addr + (uint64_t)spans[j].n;
            uint32_t n = (uint32_t)((jend < end ? jend : end) - spans[j].addr);
            const DataSpan *hi = spans[i].pos < spans[j].pos ? &spans[i] : &spans[j];
            mods_conflict(hi->id, hi == &spans[i] ? spans[j].id : spans[i].id, MOD_PART_DATA, n);
            any = 1;
        }
    }
    free(spans);
    spans = NULL;
    nspans = cap_spans = 0;
    if (any) mods_conflicts_log(MOD_PART_DATA);
}

void mods_exefs_apply(uint64_t base, uint64_t size, uint64_t code_end,
                      int (*store)(uint64_t addr, const uint8_t *bytes, int n)) {
    // bottom first: the top mod's data writes land last and win, as its RomFS files do. Patch sets are switches
    // (rt_patch_switch); the mod's position ranks them, so where two mods patch one code site the higher one's runs
    // (rt_patch_picks after the loop).
    span_store = store;
    for (int i = nmods - 1; i >= 0; i--) {
        const ModInfo *m = &mods[i];
        if (!start_enabled[i] || m->problem != MOD_OK || !(m->nsets || m->ndata)) continue;
        // the data first: a mod whose data writes cannot all be stored keeps its code patches off too, as half of a
        // patch file is worse than none
        span_id = m->id, span_pos = i;
        long stored = size ? mods_exefs_data(m, base, size, code_end, record_store) : 0;
        if (stored < 0) {
            rt_log("mods: %s: its ExeFS patch files stay off: their data writes could not all be stored", m->name);
            continue;
        }
        for (int k = 0; k < m->nsets; k++) set_on(m, m->sets[k], i);
        char over[256];
        snprintf(over, sizeof over, "%s", m->overrides);
        for (char *s = strtok(over, ","); s; s = strtok(NULL, ",")) {
            int set = rt_patch_set(s);
            if (set >= 0) rt_patch_switch(set, 0);
            rt_log("mods: %s replaces the port's patch set %s; it stays off", m->name, s);
        }
        rt_log("mods: %s: %d ExeFS patch files on, %ld bytes of main's data stored", m->name, m->nsets + m->ndata,
               stored);
    }
    span_store = NULL;
    data_conflicts();
    rt_patch_picks();
    code_conflicts();
}

// build-cache/plugins.stale next to totk.exe: one more line (--probe-mods keeps it in memory).
static void stale_append(const char *line) {
    size_t had = plugin_stale_text ? strlen(plugin_stale_text) : 0, n = strlen(line);
    char *grown = realloc(plugin_stale_text, had + n + 1);
    if (grown) {
        if (!plugin_stale_text) grown[0] = 0;
        memcpy(grown + had, line, n + 1);
        plugin_stale_text = grown;
    }
    char path[2100];
    if (no_stale_file || !plat_exe_path(path, sizeof path)) return;
    char *cut = strrchr(path, '/'), *back = strrchr(path, '\\');
    if (back > cut) cut = back;
    if (!cut || snprintf(cut + 1, sizeof path - (size_t)(cut + 1 - path), "build-cache/plugins.stale") >=
                    (int)(sizeof path - (size_t)(cut + 1 - path)))
        return;
    FILE *f = fopen(path, "ab");
    if (!f) {
        rt_log("mods: cannot write %s", path);
        return;
    }
    fputs(line, f);
    fclose(f);
}

void mods_plugin_off(int set, const char *why) {
    const ModInfo *owner = set_owner(set);
    rt_patch_switch(set, 0);
    if (!owner) return;
    ModInfo *m = (ModInfo *)owner;
    snprintf(m->plugin_off, sizeof m->plugin_off, "%s", why);
    const char *name = rt_patch_name(set);
    uint32_t key = name ? (uint32_t)strtoul(name + 4, NULL, 16) : 0;
    for (int k = 0; k < m->nplugins; k++) {
        if (m->plugin_keys[k] != key) continue;
        char line[400];
        snprintf(line, sizeof line, "%08X\t%08X\t%s\n", key, m->plugin_contents[k], why);
        stale_append(line);
    }
    rt_log("mods: %s: its plugin stays off this run (%s); it waits for the rebuild at the next start", m->name, why);
    int kept = 0;   // the code conflicts counted anew without the set
    for (int i = 0; i < nconflicts; i++)
        if (conflicts[i].part != MOD_PART_CODE) conflicts[kept++] = conflicts[i];
    nconflicts = kept;
    code_conflicts();
}

void mods_exefs_switch(void) {
    mods_scan();
    const RtLoaded *main_mod = NULL;
    for (int i = 0; ldr_module(i); i++)
        if (!strcmp(ldr_module(i)->name, "main")) main_mod = ldr_module(i);
    if (main_mod) mods_exefs_apply(main_mod->base, main_mod->size, main_mod->text_end, NULL);
    else mods_exefs_apply(0, 0, 0, NULL);
}

int mods_exefs_pending(uint32_t *key) {
    int n = 0;
    for (int i = 0; i < nmods; i++) {
        if (!start_enabled[i] || mods[i].problem != MOD_EXEFS_LATER) continue;
        n += (int)mods[i].pending;
        *key = (*key ^ mods[i].pending_key) * 0x01000193u;
    }
    return n;
}

const char *mods_dir(void) { return dir; }
int mods_count(void) { return nmods; }
ModInfo *mods_at(int i) { return i >= 0 && i < nmods ? &mods[i] : NULL; }

// TOTK_MODS_ORDER as every listed name top first; TOTK_MODS_DISABLED as the switched-off names; TOTK_MODS_NO_CODE as
// the names used without their code. A name holding '|' would split into two; it is left out of all (its mod is
// unusable anyway).
static void write_keys(void) {
    size_t cap = (size_t)nmods * 257 + 1;
    char *order = calloc(cap, 1), *off = calloc(cap, 1), *no_code = calloc(cap, 1);
    if (order && off && no_code) {
        for (int i = 0; i < nmods; i++) {
            if (mods[i].problem == MOD_BAD_NAME) continue;
            if (*order) strcat(order, "|");
            strcat(order, mods[i].name);
            if (!mods[i].enabled) {
                if (*off) strcat(off, "|");
                strcat(off, mods[i].name);
            }
            if (mods[i].no_code) {
                if (*no_code) strcat(no_code, "|");
                strcat(no_code, mods[i].name);
            }
        }
        cfg_set("TOTK_MODS_ORDER", order);
        cfg_set("TOTK_MODS_DISABLED", off);
        cfg_set("TOTK_MODS_NO_CODE", no_code);
    }
    free(order);
    free(off);
    free(no_code);
}

void mods_set_enabled(int i, int on) {
    if (i < 0 || i >= nmods) return;
    mods[i].enabled = on != 0;
    write_keys();
}

void mods_set_no_code(int i, int on) {
    if (i < 0 || i >= nmods) return;
    mods[i].no_code = on != 0;
    write_keys();
}

void mods_move(int i, int delta) {
    int j = i + delta;
    if (i < 0 || i >= nmods || j < 0 || j >= nmods || i == j) return;
    ModInfo t = mods[i];
    mods[i] = mods[j];
    mods[j] = t;
    write_keys();
}

int mods_changed(void) {
    for (int i = 0; i < nmods; i++)
        if (strcmp(mods[i].name, start_order[i]) || mods[i].enabled != start_enabled[i] ||
            mods[i].no_code != start_no_code[i])
            return 1;
    return 0;
}
