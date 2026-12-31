// Mod installer and remover (runtime/mod_install.c): probes a .zip archive or folder for romfs / romfslite /
// exefs / cheats / atmosphere layouts up to depth 4, strips outer wrapper folders, splits multi-mod packs, detects
// .7z/.rar and TKMM/BCML packages, checks overwrites, installs atomically into <mods_root>/<name>, and removes mods
// safely without following symlinks.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum { MOD_INST_MAX_MODS = 64 };

typedef enum {
    MOD_INST_OK = 0,
    MOD_INST_EMPTY,
    MOD_INST_UNSUPPORTED_ARCHIVE,   // .7z, .rar, etc.
    MOD_INST_NEEDS_TKMM,            // .bnp, .tkcl, info.json without romfs/exefs/cheats
    MOD_INST_UNSAFE,                // zip-slip, symlinks, invalid paths
    MOD_INST_IO,
} ModInstallStatus;

typedef struct {
    char name[256];      // sanitized destination folder name
    char prefix[512];    // relative root inside source ("" for source root itself)
    int exists;          // 1 when <mods_root>/<name> already exists
} ModInstallItem;

typedef struct {
    ModInstallStatus status;
    int is_zip;
    int count;
    int overwrites;
    ModInstallItem items[MOD_INST_MAX_MODS];
} ModInstallPlan;

typedef struct {
    ModInstallStatus status;
    int installed;
    int failed;
} ModInstallResult;

ModInstallStatus mod_install_probe(const char *src_path, const char *mods_root, ModInstallPlan *plan);
ModInstallStatus mod_install_apply(const char *src_path, const char *mods_root, int overwrite, ModInstallResult *res);
// Strictly validates mod_name (no '/', '\', or '..') and removes <mods_root>/<mod_name> recursively.
int mod_remove(const char *mods_root, const char *mod_name);

#ifdef __cplusplus
}
#endif
