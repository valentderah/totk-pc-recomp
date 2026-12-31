// Mod installer and safe recursive remover (mod_install.h).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "mod_install.h"
#include "mod_zip.h"
#include "platform/platform.h"

#define MAX_DEPTH 4
#define TITLE "0100F2C0115B6000"

static int ends_with_ci(const char *s, const char *tail) {
    size_t n = strlen(s), t = strlen(tail);
    return n >= t && !strcasecmp(s + n - t, tail);
}

static const char *base_name(const char *path) {
    const char *a = strrchr(path, '/'), *b = strrchr(path, '\\');
    const char *s = a && b ? (a > b ? a : b) : (a ? a : b);
    return s ? s + 1 : path;
}

static void sanitize_mod_name(const char *raw, char *out, size_t cap) {
    size_t k = 0;
    for (const char *p = raw; *p && k + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || strchr("<>:\"/\\|?*", (char)c)) {
            if (k && out[k - 1] != ' ') out[k++] = ' ';
        } else {
            out[k++] = (char)c;
        }
    }
    while (k > 0 && (out[k - 1] == ' ' || out[k - 1] == '.')) k--;
    out[k] = 0;
    if (!k) snprintf(out, cap, "Mod");
}

static void strip_zip_ext(const char *name, char *out, size_t cap) {
    snprintf(out, cap, "%s", name);
    if (ends_with_ci(out, ".zip")) out[strlen(out) - 4] = 0;
}

static int is_mod_part_name(const char *name) {
    return !strcasecmp(name, "romfs") || !strcasecmp(name, "romfslite") ||
           !strcasecmp(name, "exefs") || !strcasecmp(name, "cheats");
}

static int is_mod_container_dir(const char *name) {
    return !strcasecmp(name, "atmosphere") || !strcasecmp(name, "contents") || !strcasecmp(name, TITLE);
}

static int prefix_depth(const char *prefix) {
    if (!prefix || !prefix[0]) return 0;
    int d = 1;
    for (const char *p = prefix; *p; p++)
        if (*p == '/') d++;
    return d;
}

static int has_item(const ModInstallPlan *plan, const char *prefix) {
    for (int i = 0; i < plan->count; i++)
        if (!strcasecmp(plan->items[i].prefix, prefix)) return 1;
    return 0;
}

static int has_ancestor_item(const ModInstallPlan *plan, const char *prefix) {
    for (int i = 0; i < plan->count; i++) {
        const char *a = plan->items[i].prefix;
        size_t al = strlen(a);
        if (!al) return 1;
        if (!strncasecmp(a, prefix, al) && (prefix[al] == 0 || prefix[al] == '/')) return 1;
    }
    return 0;
}

static void add_root(ModInstallPlan *plan, const char *fallback_name, const char *prefix) {
    if (plan->count >= MOD_INST_MAX_MODS) return;
    if (has_item(plan, prefix) || has_ancestor_item(plan, prefix)) return;
    // Remove any deeper items shadowed by this ancestor.
    size_t pl = strlen(prefix);
    int keep = 0;
    for (int i = 0; i < plan->count; i++) {
        const char *c = plan->items[i].prefix;
        int under = !pl || (!strncasecmp(c, prefix, pl) && c[pl] == '/');
        if (!under) plan->items[keep++] = plan->items[i];
    }
    plan->count = keep;
    const char *raw = prefix[0] ? base_name(prefix) : fallback_name;
    ModInstallItem *it = &plan->items[plan->count++];
    memset(it, 0, sizeof *it);
    sanitize_mod_name(raw, it->name, sizeof it->name);
    snprintf(it->prefix, sizeof it->prefix, "%s", prefix);
}

static void ensure_unique_names(ModInstallPlan *plan) {
    for (int i = 0; i < plan->count; i++) {
        int taken = 0;
        for (int j = 0; j < i; j++)
            if (!strcasecmp(plan->items[i].name, plan->items[j].name)) { taken = 1; break; }
        if (!taken) continue;
        char base[256];
        snprintf(base, sizeof base, "%s", plan->items[i].name);
        size_t base_len = strlen(base);
        for (int suffix = 2; suffix < 10000; suffix++) {
            char tag[16];
            int tlen = snprintf(tag, sizeof tag, " (%d)", suffix);
            if (tlen < 0 || (size_t)tlen >= sizeof plan->items[i].name) break;
            size_t keep = base_len;
            if (keep + (size_t)tlen >= sizeof plan->items[i].name)
                keep = sizeof plan->items[i].name - 1 - (size_t)tlen;
            memcpy(plan->items[i].name, base, keep);
            memcpy(plan->items[i].name + keep, tag, (size_t)tlen + 1);
            int clash = 0;
            for (int j = 0; j < i; j++)
                if (!strcasecmp(plan->items[i].name, plan->items[j].name)) { clash = 1; break; }
            if (!clash) break;
        }
    }
}

static int join_prefix_segs(char *const *segs, int count, char *out_prefix, size_t cap) {
    if (!cap) return 0;
    size_t k = 0;
    out_prefix[0] = 0;
    for (int j = 0; j < count; j++) {
        int wrote = snprintf(out_prefix + k, cap - k, "%s%s", k ? "/" : "", segs[j]);
        if (wrote < 0 || (size_t)wrote >= cap - k) {
            out_prefix[0] = 0;
            return 0;
        }
        k += (size_t)wrote;
    }
    return 1;
}

// Finds the mod root prefix for an archive/folder relative path pointing to a file or directory.
// Returns 1 when a mod root was inferred into out_prefix.
static int infer_mod_root_from_rel(const char *rel, int is_dir, char *out_prefix, size_t cap, int *saw_pkg) {
    char buf[1024];
    int rlen = snprintf(buf, sizeof buf, "%s", rel);
    if (rlen < 0 || (size_t)rlen >= sizeof buf) return 0;
    // Split into segments
    char *segs[32];
    int ns = 0;
    for (char *p = buf; *p && ns < 32; ) {
        segs[ns++] = p;
        char *sl = strchr(p, '/');
        if (!sl) break;
        *sl = 0;
        p = sl + 1;
    }
    int dir_segs = is_dir ? ns : (ns > 0 ? ns - 1 : 0);
    if (!is_dir && ns > 0) {
        const char *leaf = segs[ns - 1];
        if (ends_with_ci(leaf, ".bnp") || ends_with_ci(leaf, ".tkcl") || !strcasecmp(leaf, "info.json"))
            *saw_pkg = 1;
    }
    for (int i = 0; i < dir_segs && i <= MAX_DEPTH; i++) {
        if (is_mod_part_name(segs[i]))
            return join_prefix_segs(segs, i, out_prefix, cap);
        if (is_mod_container_dir(segs[i]) && !strcasecmp(segs[i], "atmosphere")) {
            if (i + 1 < dir_segs &&
                (!strcasecmp(segs[i + 1], "contents") || !strcasecmp(segs[i + 1], "exefs_patches")))
                return join_prefix_segs(segs, i, out_prefix, cap);
        }
    }
    return 0;
}

typedef struct {
    ModInstallPlan *plan;
    const char *fallback_name;
    const char *root;
    const char *rel_prefix;
    int depth;
    int saw_pkg;
} DirProbe;

static int probe_dir_cb(const char *name, int kind, uint64_t size, void *ctx);
static void probe_dir(ModInstallPlan *plan, const char *fallback_name, const char *full, const char *rel, int depth,
                      int *saw_pkg) {
    if (depth > MAX_DEPTH) return;
    DirProbe dp = {plan, fallback_name, full, rel, depth, *saw_pkg};
    plat_fs_list(full, probe_dir_cb, &dp);
    *saw_pkg = dp.saw_pkg;
}

static int probe_dir_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    DirProbe *dp = ctx;
    if (!name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 1;
    char rel[1024], full[2400], mod_root[512];
    if (dp->rel_prefix && dp->rel_prefix[0]) {
        if (snprintf(rel, sizeof rel, "%s/%s", dp->rel_prefix, name) >= (int)sizeof rel) return 1;
    } else {
        if (snprintf(rel, sizeof rel, "%s", name) >= (int)sizeof rel) return 1;
    }
    if (snprintf(full, sizeof full, "%s/%s", dp->root, name) >= (int)sizeof full) return 1;
    if (kind == PLAT_FS_FILE) {
        if (ends_with_ci(name, ".bnp") || ends_with_ci(name, ".tkcl") || !strcasecmp(name, "info.json"))
            dp->saw_pkg = 1;
    } else if (kind == PLAT_FS_DIR) {
        if (is_mod_part_name(name)) {
            add_root(dp->plan, dp->fallback_name, dp->rel_prefix ? dp->rel_prefix : "");
            return 1;
        }
        if (infer_mod_root_from_rel(rel, 1, mod_root, sizeof mod_root, &dp->saw_pkg)) {
            add_root(dp->plan, dp->fallback_name, mod_root);
            return 1;
        }
        if (dp->depth < MAX_DEPTH && !is_mod_part_name(name))
            probe_dir(dp->plan, dp->fallback_name, full, rel, dp->depth + 1, &dp->saw_pkg);
    }
    return 1;
}

static void check_overwrites(const char *mods_root, ModInstallPlan *plan) {
    ensure_unique_names(plan);
    plan->overwrites = 0;
    for (int i = 0; i < plan->count; i++) {
        char dst[2400];
        if (snprintf(dst, sizeof dst, "%s/%s", mods_root, plan->items[i].name) < (int)sizeof dst &&
            plat_fs_kind(dst) != PLAT_FS_MISSING) {
            plan->items[i].exists = 1;
            plan->overwrites++;
        }
    }
}

static int compare_item_depth(const void *a, const void *b) {
    const ModInstallItem *ia = a, *ib = b;
    int da = prefix_depth(ia->prefix), db = prefix_depth(ib->prefix);
    if (da != db) return da - db;
    return strcasecmp(ia->prefix, ib->prefix);
}

ModInstallStatus mod_install_probe(const char *src_path, const char *mods_root, ModInstallPlan *plan) {
    memset(plan, 0, sizeof *plan);
    if (!src_path || !src_path[0]) return (plan->status = MOD_INST_IO);
    int kind = plat_fs_kind(src_path);
    if (kind == PLAT_FS_MISSING) return (plan->status = MOD_INST_IO);

    if (kind == PLAT_FS_FILE) {
        if (ends_with_ci(src_path, ".7z") || ends_with_ci(src_path, ".rar") || ends_with_ci(src_path, ".tar"))
            return (plan->status = MOD_INST_UNSUPPORTED_ARCHIVE);
        if (ends_with_ci(src_path, ".bnp") || ends_with_ci(src_path, ".tkcl"))
            return (plan->status = MOD_INST_NEEDS_TKMM);
        if (!ends_with_ci(src_path, ".zip"))
            return (plan->status = MOD_INST_UNSUPPORTED_ARCHIVE);

        plan->is_zip = 1;
        ModZip *z = NULL;
        ModZipStatus zs = mod_zip_open(src_path, &z);
        if (zs == MOD_ZIP_UNSAFE) return (plan->status = MOD_INST_UNSAFE);
        if (zs == MOD_ZIP_UNSUPPORTED) return (plan->status = MOD_INST_UNSUPPORTED_ARCHIVE);
        if (zs != MOD_ZIP_OK) return (plan->status = MOD_INST_IO);

        char stem[256];
        strip_zip_ext(base_name(src_path), stem, sizeof stem);
        int saw_pkg = 0;
        uint64_t n = mod_zip_count(z);
        for (uint64_t i = 0; i < n; i++) {
            const ModZipEntry *e = mod_zip_entry(z, i);
            char mod_root[512];
            if (infer_mod_root_from_rel(e->name, e->is_dir, mod_root, sizeof mod_root, &saw_pkg))
                add_root(plan, stem, mod_root);
        }
        mod_zip_close(z);
        if (!plan->count) return (plan->status = saw_pkg ? MOD_INST_NEEDS_TKMM : MOD_INST_EMPTY);
        // Single wrapped mod uses the archive's stem when the wrapper folder is generic or single.
        if (plan->count == 1) {
            const char *p = plan->items[0].prefix;
            if (!p[0] || !strchr(p, '/')) sanitize_mod_name(stem, plan->items[0].name, sizeof plan->items[0].name);
        }
        qsort(plan->items, (size_t)plan->count, sizeof plan->items[0], compare_item_depth);
        check_overwrites(mods_root, plan);
        return (plan->status = MOD_INST_OK);
    }

    if (kind == PLAT_FS_DIR) {
        char fallback[256];
        sanitize_mod_name(base_name(src_path), fallback, sizeof fallback);
        int saw_pkg = 0;
        probe_dir(plan, fallback, src_path, "", 0, &saw_pkg);
        if (!plan->count) return (plan->status = saw_pkg ? MOD_INST_NEEDS_TKMM : MOD_INST_EMPTY);
        qsort(plan->items, (size_t)plan->count, sizeof plan->items[0], compare_item_depth);
        check_overwrites(mods_root, plan);
        return (plan->status = MOD_INST_OK);
    }
    return (plan->status = MOD_INST_IO);
}

// ---- recursive removal (never descends into symlinks)
typedef struct {
    const char *dir;
    int ok;
} RmCtx;

static int unlink_entry(const char *path, int kind) {
    if (plat_fs_unlink(path) == PLAT_FS_OK) return 1;
    // On Windows, directory symlinks and NTFS junctions report PLAT_FS_LINK and require RemoveDirectoryW.
    if (kind == PLAT_FS_LINK && plat_fs_rmdir(path) == PLAT_FS_OK) return 1;
    return 0;
}

static int rm_tree_cb(const char *name, int kind, uint64_t size, void *ctx);
static int rm_tree(const char *path) {
    int k = plat_fs_kind(path);
    if (k == PLAT_FS_MISSING) return 1;
    if (k == PLAT_FS_FILE || k == PLAT_FS_LINK) return unlink_entry(path, k);
    RmCtx rc = {path, 1};
    if (plat_fs_list(path, rm_tree_cb, &rc) != PLAT_FS_OK || !rc.ok) return 0;
    return plat_fs_rmdir(path) == PLAT_FS_OK;
}

static int rm_tree_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    RmCtx *rc = ctx;
    if (!name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 1;
    char full[2600];
    if (snprintf(full, sizeof full, "%s/%s", rc->dir, name) >= (int)sizeof full) { rc->ok = 0; return 0; }
    if (kind == PLAT_FS_DIR) {
        if (!rm_tree(full)) rc->ok = 0;
    } else {
        if (!unlink_entry(full, kind)) rc->ok = 0;
    }
    return rc->ok;
}

int mod_remove(const char *mods_root, const char *mod_name) {
    if (!mods_root || !mods_root[0] || !mod_name || !mod_name[0]) return 0;
    if (!strcmp(mod_name, ".") || !strcmp(mod_name, "..")) return 0;
    if (strchr(mod_name, '/') || strchr(mod_name, '\\')) return 0;
    char full[2600];
    if (snprintf(full, sizeof full, "%s/%s", mods_root, mod_name) >= (int)sizeof full) return 0;
    if (plat_fs_kind(full) == PLAT_FS_MISSING) return 0;
    return rm_tree(full);
}

// ---- copy directory tree
static FILE *utf8_fopen(const char *path, const char *mode) {
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (wn <= 0) return NULL;
    wchar_t *wpath = malloc((size_t)wn * sizeof(wchar_t));
    wchar_t wmode[8] = {0};
    if (!wpath) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, wn);
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8);
    FILE *fp = _wfopen(wpath, wmode);
    free(wpath);
    return fp;
#else
    return fopen(path, mode);
#endif
}

static int copy_file(const char *src, const char *dst) {
    FILE *in = utf8_fopen(src, "rb");
    if (!in) return 0;
    FILE *out = utf8_fopen(dst, "wb");
    if (!out) { fclose(in); return 0; }
    uint8_t buf[65536];
    int ok = 1;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
    if (fclose(out) != 0) ok = 0;
    return ok;
}

typedef struct {
    const char *src;
    const char *dst;
    int ok;
} CpCtx;

static int copy_tree_cb(const char *name, int kind, uint64_t size, void *ctx);
static int copy_tree(const char *src, const char *dst) {
    plat_file_mkdir_p(dst);
    if (plat_fs_kind(dst) != PLAT_FS_DIR) return 0;
    CpCtx cc = {src, dst, 1};
    if (plat_fs_list(src, copy_tree_cb, &cc) != PLAT_FS_OK) return 0;
    return cc.ok;
}

static int copy_tree_cb(const char *name, int kind, uint64_t size, void *ctx) {
    (void)size;
    CpCtx *cc = ctx;
    if (!name || !name[0] || !strcmp(name, ".") || !strcmp(name, "..")) return 1;
    char sf[2600], df[2600];
    if (snprintf(sf, sizeof sf, "%s/%s", cc->src, name) >= (int)sizeof sf ||
        snprintf(df, sizeof df, "%s/%s", cc->dst, name) >= (int)sizeof df) {
        cc->ok = 0;
        return 0;
    }
    if (kind == PLAT_FS_DIR) {
        if (!copy_tree(sf, df)) cc->ok = 0;
    } else if (kind == PLAT_FS_FILE) {
        if (!copy_file(sf, df)) cc->ok = 0;
    }
    return cc->ok;
}

static int mkdir_parent(const char *file_path) {
    char buf[2600];
    int n = snprintf(buf, sizeof buf, "%s", file_path);
    if (n < 0 || (size_t)n >= sizeof buf) return 0;
    char *slash = plat_last_sep(buf);
    if (slash) {
        *slash = 0;
        plat_file_mkdir_p(buf);
        if (plat_fs_kind(buf) != PLAT_FS_DIR) return 0;
    }
    return 1;
}

ModInstallStatus mod_install_apply(const char *src_path, const char *mods_root, int overwrite, ModInstallResult *res) {
    memset(res, 0, sizeof *res);
    if (!src_path || !src_path[0] || !mods_root || !mods_root[0]) return (res->status = MOD_INST_IO);
    ModInstallPlan plan;
    ModInstallStatus st = mod_install_probe(src_path, mods_root, &plan);
    if (st != MOD_INST_OK) return (res->status = st);
    plat_file_mkdir_p(mods_root);
    if (plat_fs_kind(mods_root) != PLAT_FS_DIR) return (res->status = MOD_INST_IO);

    ModZip *z = NULL;
    if (plan.is_zip) {
        ModZipStatus zs = mod_zip_open(src_path, &z);
        if (zs != MOD_ZIP_OK) return (res->status = zs == MOD_ZIP_UNSAFE ? MOD_INST_UNSAFE : MOD_INST_IO);
    }

    uint64_t pid = plat_process_id();
    for (int i = 0; i < plan.count; i++) {
        const ModInstallItem *it = &plan.items[i];
        if (it->exists && !overwrite) continue;
        char tmp[2600], dst[2600], bak[2600];
        int tn = snprintf(tmp, sizeof tmp, "%s/%s.installing-%llu", mods_root, it->name, (unsigned long long)pid);
        int dn = snprintf(dst, sizeof dst, "%s/%s", mods_root, it->name);
        int bn = snprintf(bak, sizeof bak, "%s/%s.replacing-%llu", mods_root, it->name, (unsigned long long)pid);
        if (tn < 0 || (size_t)tn >= sizeof tmp || dn < 0 || (size_t)dn >= sizeof dst ||
            bn < 0 || (size_t)bn >= sizeof bak) {
            res->failed++;
            continue;
        }
        if (!rm_tree(tmp)) {
            res->failed++;
            continue;
        }
        plat_file_mkdir_p(tmp);
        if (plat_fs_kind(tmp) != PLAT_FS_DIR) {
            res->failed++;
            continue;
        }

        int ok = 1;
        if (plan.is_zip) {
            size_t pl = strlen(it->prefix);
            uint64_t n = mod_zip_count(z);
            for (uint64_t ei = 0; ei < n && ok; ei++) {
                const ModZipEntry *e = mod_zip_entry(z, ei);
                const char *rel = NULL;
                if (!pl) rel = e->name;
                else if (!strncasecmp(e->name, it->prefix, pl) && e->name[pl] == '/') rel = e->name + pl + 1;
                if (!rel || !rel[0]) continue;
                char out_path[2600];
                int on = snprintf(out_path, sizeof out_path, "%s/%s", tmp, rel);
                if (on < 0 || (size_t)on >= sizeof out_path) { ok = 0; break; }
                if (e->is_dir) {
                    plat_file_mkdir_p(out_path);
                    if (plat_fs_kind(out_path) != PLAT_FS_DIR) ok = 0;
                } else {
                    if (!mkdir_parent(out_path) || mod_zip_extract_file(z, ei, out_path) != MOD_ZIP_OK) ok = 0;
                }
            }
        } else {
            char src_item[2600];
            int sn = it->prefix[0] ? snprintf(src_item, sizeof src_item, "%s/%s", src_path, it->prefix)
                                   : snprintf(src_item, sizeof src_item, "%s", src_path);
            if (sn < 0 || (size_t)sn >= sizeof src_item) ok = 0;
            else ok = copy_tree(src_item, tmp);
        }

        if (ok) {
            int had_bak = 0;
            if (it->exists) {
                if (!rm_tree(bak) || plat_fs_rename(dst, bak, 0) != PLAT_FS_OK) ok = 0;
                else had_bak = 1;
            }
            if (ok && plat_fs_rename(tmp, dst, 0) != PLAT_FS_OK) {
                ok = 0;
                if (had_bak) plat_fs_rename(bak, dst, 0);
            }
            if (ok && had_bak) rm_tree(bak);
        }
        if (ok) {
            res->installed++;
        } else {
            rm_tree(tmp);
            res->failed++;
        }
    }
    if (z) mod_zip_close(z);
    if (res->failed && !res->installed) return (res->status = MOD_INST_IO);
    return (res->status = MOD_INST_OK);
}
