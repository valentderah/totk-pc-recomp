// Choose the existing profile_dir setting for the next start. The account, mounts, quick save and play time of
// the running process all stay on the directory main.c selected at boot, including during the exit flush.
#include <stdio.h>
#include <string.h>

#include "cfg.h"
#include "host.h"
#include "platform/platform.h"
#include "save_profiles.h"

static const char *const folders[SAVE_PROFILES] = {"profile", "profile/player-2", "profile/player-3", "profile/player-4"};
static int active;
static int available[SAVE_PROFILES];
static uint64_t times[SAVE_PROFILES];

void save_profiles_init(const char *dir) {
    if (cfg_from_env("TOTK_PROFILE_DIR")) return;
    const char *set = cfg_get("TOTK_PROFILE_DIR");
    if (!set || !*set) set = folders[0];
    for (int i = 0; i < SAVE_PROFILES; i++)
        if (!strcmp(set, folders[i])) active = i + 1;
    if (!active) return;

    for (int i = 0; i < SAVE_PROFILES; i++) {
        available[i] = i + 1 == active;
        if (available[i]) continue;
        char path[1100];
        int len = snprintf(path, PLAT_PATH_MAX, "%s/%s", dir, folders[i]);
        if (len < 0 || len >= PLAT_PATH_MAX) continue;
        int kind = plat_fs_kind(path);
        // A player subfolder that points back to another player would share their saves.
        if (kind != PLAT_FS_DIR && kind != PLAT_FS_MISSING) continue;
        available[i] = 1;
        strcpy(path + len, "/playtime.txt");
        if (kind == PLAT_FS_MISSING || !playtime_preview(path, &times[i])) times[i] = UINT64_MAX;
    }
}

int save_profile_active(void) { return active; }

int save_profile_available(int player) {
    return active && player >= 1 && player <= SAVE_PROFILES && available[player - 1];
}

int save_profile_time(int player, uint64_t *seconds) {
    if (!save_profile_available(player)) return 0;
    if (player == active) {
        uint64_t session;
        return playtime_get(seconds, &session);
    }
    *seconds = times[player - 1];
    return *seconds != UINT64_MAX;
}

int save_profile_select(int player) {
    if (!save_profile_available(player) || player == active) return 0;
    const char *old = cfg_get("TOTK_PROFILE_DIR");
    const char *next = folders[player - 1];
    cfg_set("TOTK_PROFILE_DIR", next);
    const char *set = cfg_get("TOTK_PROFILE_DIR");
    if (!set || strcmp(set, next)) return 0;
    if (cfg_save()) return 1;

    // A later settings save must not retry a switch the player saw fail.
    if (old) cfg_set("TOTK_PROFILE_DIR", old);
    else {
        const char *keys[] = {"PROFILE_DIR"};
        cfg_reset(keys, 1);
    }
    return 0;
}
