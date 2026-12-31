// Statistics and achievements read from the game's save and live GameData manager (stats.c),
// for the Achievements tab (ui/tab_achievements.cpp) and toast overlay (ui/menu.cpp).
#pragma once

#include <stdint.h>

#define STATS_FAMILIES 18   // monster families with a defeat count of their own (stats.c kFamilies)
#define STATS_ACH_MAX 128

typedef enum {
    STATS_KILLS, STATS_KINDS, STATS_FAMILY, STATS_WEAPONS, STATS_ARMOR, STATS_SETS, STATS_ITEMS, STATS_COMPENDIUM,
    STATS_MEALS, STATS_ELIXIRS, STATS_SIMPLE, STATS_DUBIOUS, STATS_DISTANCE, STATS_DIST_SKY, STATS_DIST_DEPTHS,
    STATS_HEARTS, STATS_STAMINA, STATS_STORY
} StatsKind;

typedef enum {
    STATS_CAT_STORY,
    STATS_CAT_MONSTERS,
    STATS_CAT_HUNTING,
    STATS_CAT_COLLECTION,
    STATS_CAT_KITCHEN,
    STATS_CAT_TRAVEL,
    STATS_CAT_HERO,
    STATS_CAT_COUNT
} StatsCat;

typedef enum {
    STORY_PURAH_PAD,
    STORY_CAMERA,
    STORY_COMPENDIUM,
    STORY_AUTOBUILD,
    STORY_FIRST_KOROK,
    STORY_SAGE_WILL,
    STORY_MASTER_SWORD,
    STORY_HYLIAN_SHIELD,
    STORY_HESTU_GIFT,
    STORY_BOSS_RITO,
    STORY_BOSS_GORON,
    STORY_BOSS_ZORA,
    STORY_BOSS_GERUDO,
    STORY_BOSS_ZONAU,
    STORY_BOSS_PHANTOM,
    STORY_SAGE_WIND,
    STORY_SAGE_FIRE,
    STORY_SAGE_WATER,
    STORY_SAGE_LIGHTNING,
    STORY_SAGE_SPIRIT,
    STORY_ALL_SAGES,
    STORY_GAME_CLEAR,
    STATS_STORY_COUNT
} StatsStoryId;

typedef struct {
    const char *id;      // stable achievement id (saved in unlocked.txt)
    StatsKind kind;
    int family;          // STATS_FAMILY: index into StatsView.family; STATS_STORY: StatsStoryId
    uint8_t is_major;    // 1: play major fanfare (Sys_Challenge_Complete.bwav) instead of regular jingle
    uint32_t target, progress;
    uint64_t unlocked;   // Unix time of the unlock, 0 while locked
} StatsAch;

typedef struct {
    int valid;           // 1 once a save was read
    int live;            // 1: read from the game's memory, else from the save (when: its write time)
    int cheats_paused;   // 1: active cheats paused new unlocks and notifications
    uint64_t when;       // the save's write time, Unix seconds
    uint32_t kills, kinds, kinds_max;
    struct { uint32_t count; char name[64]; } family[STATS_FAMILIES];   // name: the game's, in its language
    uint32_t weapons, weapons_max, armor, armor_max, sets, sets_max, items, items_max, compendium, compendium_max;
    uint32_t meals, meals_max, elixirs, elixirs_max, simple, simple_max, dubious;   // the recipe book: kinds cooked
    // The Hero's Path (footprint.sav): metres travelled on each layer (sky, surface, Depths), deaths, fast travels
    uint32_t dist_m, dist_layer_m[3], deaths, warps, footprints;
    uint32_t hearts;
    float stamina_wheels;
    uint32_t story_prog[STATS_STORY_COUNT];
    int nach;
    StatsAch ach[STATS_ACH_MAX];
} StatsView;

StatsCat stats_kind_cat(StatsKind kind);
void stats_init(void);              // starts the reading thread once TOTK_ACHIEVEMENTS is on
void stats_save_changed(void);      // fs_host.c: a save commit changed files
// Next new unlock and its matching view for the overlay toast, or -1 when there is none.
int stats_take_notice(StatsView *out);
void stats_view(StatsView *out);    // a copy of the latest statistics
