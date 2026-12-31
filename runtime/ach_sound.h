// Achievement unlock sound playback (ach_sound.c).
//
// Adapted from SavageWindRecomp's runtime/achievements_bars.c, achievements_sound.c and achievements_synth.c
// (MIT, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors, Copyright (c) 2026 Peiikai).
//
// Sound priority:
//   1. TotK's own standalone .bwav files read from the player's RomFS (nothing shipped in the repo):
//      - regular unlocks: Sound/Resource/Stream/NV_Korogu_Man_Young_Normal00_HiddenKorok_Appear00.bwav
//      - major unlocks:   Sound/Resource/Stream/Sys_Challenge_Complete.bwav
//   2. Custom WAV file at <profile>/achievements/achievement.wav
//   3. Built-in synthesized "ya-ha-ha!" chime
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// Pre-load the BWAV files and open the SDL audio stream on a background thread so the first unlock never hitches.
void ach_sound_prewarm(void);
// Play the achievement sound on the default SDL audio device (safe from the overlay/present path;
// respects TOTK_ACH_SOUND, TOTK_AUDIO=none, and TOTK_VOLUME). major=1 plays the quest-complete fanfare.
void ach_sound_play(int major);
void ach_sound_shutdown(void);

#ifdef __cplusplus
}
#endif
