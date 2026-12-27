// The Game tab's local players. Profile 1 is the original installation's profile folder.
#pragma once
#include <stdint.h>

enum { SAVE_PROFILES = 4 };
void save_profiles_init(const char *dir);         // once at startup, with the executable directory
int save_profile_active(void);                    // 1 to SAVE_PROFILES, 0 for a custom path
int save_profile_available(int player);           // skip a file or link in place of a player folder
int save_profile_time(int player, uint64_t *seconds);   // 0 when no time is known
int save_profile_select(int player);              // 1 if the next launch will use this player
