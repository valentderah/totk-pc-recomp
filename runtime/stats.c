// Statistics and achievements from the game's own save and live GameData manager (the Achievements tab in the
// settings menu, ui/tab_achievements.cpp, and the toast overlay in ui/menu.cpp).
//
// progress.sav holds every GameData flag as a table of (hash, value) pairs: magic 0x01020304, version, end of table
// at offset 8, then 8-byte pairs from offset 0x20 to end; hash is MurmurHash3 x86_32 (seed 0) of the flag name.
// Flags read:
//   DefeatedEnemyNum.<actor>            Int, monsters of that kind defeated
//   IsGet.<actor>                       Bool, weapon, armor piece, material or key item obtained
//   PictureBookData.<actor>.State       Enum, compendium entry (Unopened / TakePhoto / Buy)
//   RecipeCard.Content.<dish>.IsCooked  Bool, recipe book entry cooked
//   PlayerStatus.MaxLife / MaxStamina   Int (quarter hearts) / Float (1000 per wheel)
//   Step_SageOf*                        Enum, regional Sage quest state ("Complete")
//   IsGameClear                         Bool, final boss cleared
//
// Actor names come from ActorMsg/PictureBook.msbt and ActorMsg/PouchContent.msbt inside the player's
// Mals/<lang>.Product.*.sarc.zs. One background thread sleeps LIVE_MS (2 s) between polls; when TOTK_ACHIEVEMENTS
// is 0, stats_init starts nothing and writes nothing.
//
// Based on TotK Recomp PR #732 (itaskaev2) with the toast queue and retry fix from issue #1795 (ShannoonRuaaa),
// hardened live-memory guards, cheat-pause support and verified TotK story milestones.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ach_sound.h"
#include "cfg.h"
#include "cheats.h"
#include "fs.h"
#include "host.h"
#include "ov.h"
#include "platform/platform.h"
#include "stats.h"

extern void ach_icon_predecode(const StatsAch *a);

// ---- MurmurHash3 x86_32 (public domain, Austin Appleby)
static uint32_t rotl(uint32_t x, int r) { return x << r | x >> (32 - r); }

static uint32_t mm3(const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    size_t n = strlen(s), i = 0;
    uint32_t h = 0, k;
    for (; i + 4 <= n; i += 4) {
        memcpy(&k, p + i, 4);
        k *= 0xcc9e2d51u, k = rotl(k, 15), k *= 0x1b873593u;
        h ^= k, h = rotl(h, 13), h = h * 5 + 0xe6546b64u;
    }
    k = 0;
    switch (n & 3) {
    case 3: k ^= (uint32_t)p[i + 2] << 16; /* fall through */
    case 2: k ^= (uint32_t)p[i + 1] << 8;  /* fall through */
    case 1: k ^= p[i], k *= 0xcc9e2d51u, k = rotl(k, 15), k *= 0x1b873593u, h ^= k;
    }
    h ^= (uint32_t)n;
    h ^= h >> 16, h *= 0x85ebca6bu, h ^= h >> 13, h *= 0xc2b2ae35u, h ^= h >> 16;
    return h;
}

static uint32_t flagf(const char *fmt, const char *actor) {
    char name[256];
    snprintf(name, sizeof name, fmt, actor);
    return mm3(name);
}

StatsCat stats_kind_cat(StatsKind kind) {
    switch (kind) {
    case STATS_STORY: return STATS_CAT_STORY;
    case STATS_KILLS:
    case STATS_KINDS: return STATS_CAT_MONSTERS;
    case STATS_FAMILY: return STATS_CAT_HUNTING;
    case STATS_WEAPONS:
    case STATS_ARMOR:
    case STATS_SETS:
    case STATS_ITEMS:
    case STATS_COMPENDIUM: return STATS_CAT_COLLECTION;
    case STATS_MEALS:
    case STATS_ELIXIRS:
    case STATS_SIMPLE:
    case STATS_DUBIOUS: return STATS_CAT_KITCHEN;
    case STATS_DISTANCE:
    case STATS_DIST_SKY:
    case STATS_DIST_DEPTHS: return STATS_CAT_TRAVEL;
    case STATS_HEARTS:
    case STATS_STAMINA: return STATS_CAT_HERO;
    }
    return STATS_CAT_STORY;
}

// ---- localized actor names from MSBT
typedef struct { uint32_t h; char *text; } Name;
static Name *names;
static size_t nnames, cap_names;

static int name_cmp(const void *a, const void *b) {
    uint32_t x = ((const Name *)a)->h, y = ((const Name *)b)->h;
    return x < y ? -1 : x > y;
}

static const char *name_of(const char *actor) {
    Name key = {mm3(actor), NULL};
    Name *n = nnames ? bsearch(&key, names, nnames, sizeof *names, name_cmp) : NULL;
    return n && n->text[0] ? n->text : NULL;
}

static size_t utf8_put(char *o, size_t cap, size_t at, uint32_t c) {
    char b[4];
    size_t k = c < 0x80 ? (b[0] = (char)c, 1)
             : c < 0x800 ? (b[0] = (char)(0xc0 | c >> 6), b[1] = (char)(0x80 | (c & 0x3f)), 2)
                         : (b[0] = (char)(0xe0 | c >> 12), b[1] = (char)(0x80 | (c >> 6 & 0x3f)),
                            b[2] = (char)(0x80 | (c & 0x3f)), 3);
    if (at + k >= cap) return at;
    memcpy(o + at, b, k);
    return at + k;
}

static void msg_text(const uint8_t *p, size_t n, char *o, size_t cap) {
    size_t at = 0;
    for (size_t i = 0; i + 1 < n;) {
        uint16_t c = (uint16_t)(p[i] | p[i + 1] << 8);
        if (c == 0) break;
        if (c == 0x0e && i + 8 <= n) {
            uint16_t group = (uint16_t)(p[i + 2] | p[i + 3] << 8), type = (uint16_t)(p[i + 4] | p[i + 5] << 8);
            uint16_t size = (uint16_t)(p[i + 6] | p[i + 7] << 8);
            if (group == 0xc9 && type == 0x0a && size >= 2 && i + 8 + size <= n) {
                uint16_t len = (uint16_t)(p[i + 8] | p[i + 9] << 8);
                for (size_t j = 0; j + 1 < len && 10 + j + 1 < (size_t)size + 8; j += 2)
                    at = utf8_put(o, cap, at, (uint32_t)(p[i + 10 + j] | p[i + 11 + j] << 8));
            }
            i += 8 + size;
            continue;
        }
        if (c == 0x0f) {
            i += 6;
            continue;
        }
        if (c >= 0x20 || c == ' ') at = utf8_put(o, cap, at, c == '\n' ? ' ' : c);
        i += 2;
    }
    o[at] = 0;
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static char **cooks;
static size_t ncooks, cap_cooks;

static void cook_add(const char *actor) {
    if (ncooks == cap_cooks) {
        cap_cooks = cap_cooks ? cap_cooks * 2 : 256;
        char **g = realloc(cooks, cap_cooks * sizeof *cooks);
        if (!g) return;
        cooks = g;
    }
    if ((cooks[ncooks] = strdup(actor))) ncooks++;
}

static void cook_note(const char *actor) {
    static const char *const prefixes[] = {"Item_Cook_", "Item_Roast", "Item_Chilled", "Item_Boiled"};
    for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++)
        if (!strncmp(actor, prefixes[i], strlen(prefixes[i]))) {
            if (!strcmp(actor, "Item_Cook_C_17")) {
                static const char *const effects[] = {"ResistHot", "ResistBurn", "ResistCold", "ResistElectric",
                                                      "AttackUp", "QuietnessUp", "DefenseUp", "AllSpeed", "LifeMaxUp",
                                                      "StaminaRecover", "ExStaminaMaxUp", "NotSlippy", "LightEmission"};
                for (size_t e = 0; e < sizeof effects / sizeof *effects; e++) {
                    char name[64];
                    snprintf(name, sizeof name, "Item_Cook_C_17_%s", effects[e]);
                    cook_add(name);
                }
            } else {
                cook_add(actor);
            }
            return;
        }
}

static void msbt_names(const uint8_t *p, size_t n) {
    if (n < 0x20 || memcmp(p, "MsgStdBn", 8) || p[8] != 0xff) return;
    uint16_t sections = (uint16_t)(p[0x0e] | p[0x0f] << 8);
    const uint8_t *lbl = NULL, *txt = NULL;
    size_t lbl_n = 0, txt_n = 0, o = 0x20;
    for (uint16_t s = 0; s < sections && o + 16 <= n; s++) {
        uint32_t size = rd32(p + o + 4);
        if (o + 16 + size > n) break;
        if (!memcmp(p + o, "LBL1", 4)) lbl = p + o + 16, lbl_n = size;
        if (!memcmp(p + o, "TXT2", 4)) txt = p + o + 16, txt_n = size;
        o += 16 + ((size + 15) & ~15u);
    }
    if (!lbl || !txt || lbl_n < 4 || txt_n < 4) return;
    uint32_t buckets = rd32(lbl), count = rd32(txt);
    for (uint32_t b = 0; b < buckets && 4 + 8 * (size_t)b + 8 <= lbl_n; b++) {
        uint32_t k = rd32(lbl + 4 + 8 * b), at = rd32(lbl + 8 + 8 * b);
        for (uint32_t j = 0; j < k && at < lbl_n; j++) {
            uint8_t len = lbl[at];
            if (at + 1 + len + 4 > lbl_n) break;
            const char *label = (const char *)lbl + at + 1;
            uint32_t idx = rd32(lbl + at + 1 + len);
            at += 1 + len + 4;
            if (len <= 5 || memcmp(label + len - 5, "_Name", 5) || idx >= count) continue;
            // idx indexes the TXT2 offset table, but count is only the file's declared entry count: a huge
            // count lets idx point past the section, and 4 * idx wraps in 32 bits. Bound both reads.
            if (4 + 4 * (uint64_t)idx + 4 > txt_n) continue;
            uint32_t from = rd32(txt + 4 + 4 * idx);
            uint32_t to = (uint32_t)txt_n;
            if (idx + 1 < count) {
                if (8 + 4 * (uint64_t)idx + 4 > txt_n) continue;
                to = rd32(txt + 8 + 4 * idx);
            }
            if (from >= to || to > txt_n) continue;
            char actor[128], text[128];
            if (len - 5 >= (int)sizeof actor) continue;
            memcpy(actor, label, len - 5), actor[len - 5] = 0;
            msg_text(txt + from, to - from, text, sizeof text);
            if (nnames == cap_names) {
                cap_names = cap_names ? cap_names * 2 : 4096;
                Name *g = realloc(names, cap_names * sizeof *names);
                if (!g) return;
                names = g;
            }
            names[nnames].h = mm3(actor);
            names[nnames].text = strdup(text);
            if (names[nnames].text) nnames++;
            cook_note(actor);
        }
    }
}

static void mals_found(const char *rel, void *ctx) {
    char *out = ctx;
    if (!*out) snprintf(out, 256, "%s", rel);
}

static void names_load(void) {
    static const struct { const char *code, *mals; } langs[] = {
        {"ja", "JPja"}, {"en-US", "USen"}, {"fr", "EUfr"}, {"de", "EUde"}, {"it", "EUit"}, {"es", "EUes"},
        {"ko", "KRko"}, {"nl", "EUnl"}, {"ru", "EUru"}, {"en-GB", "EUen"}, {"fr-CA", "USfr"}, {"es-419", "USes"},
        {"zh-Hans", "CNzh"}, {"zh-Hant", "TWzh"}};
    const char *lang = ov_language(), *mals = "USen";
    for (size_t i = 0; i < sizeof langs / sizeof *langs; i++)
        if (lang && !strcmp(lang, langs[i].code)) mals = langs[i].mals;
    char prefix[64], rel[256] = "";
    snprintf(prefix, sizeof prefix, "Mals/%s.Product.", mals);
    romfs_image_list(prefix, mals_found, rel);
    if (!*rel) romfs_image_list("Mals/USen.Product.", mals_found, rel);
    size_t n = 0, raw_n = 0;
    uint8_t *zs = *rel ? romfs_load(rel, &n, "statistics show internal names") : NULL;
    uint8_t *raw = zs ? romfs_zs_unpack(zs, n, 256u << 20, &raw_n) : NULL;
    free(zs);
    static const char *const files[] = {"ActorMsg/PictureBook.msbt", "ActorMsg/PouchContent.msbt"};
    for (int i = 0; raw && i < 2; i++) {
        size_t at, size;
        if (romfs_sarc_member(raw, raw_n, files[i], &at, &size)) msbt_names(raw + at, size);
    }
    free(raw);
    if (nnames) qsort(names, nnames, sizeof *names, name_cmp);
    rt_log("stats: %zu actor names from %s", nnames, *rel ? rel : "(no Mals archive)");
}

// ---- actors of Pack/Actor
static char **actors;
static size_t nactors, cap_actors;

static void actor_found(const char *rel, void *ctx) {
    (void)ctx;
    const char *base = rel + strlen("Pack/Actor/");
    size_t n = strlen(base);
    if (n <= 8 || strcmp(base + n - 8, ".pack.zs")) return;
    if (nactors == cap_actors) {
        cap_actors = cap_actors ? cap_actors * 2 : 16384;
        char **g = realloc(actors, cap_actors * sizeof *actors);
        if (!g) return;
        actors = g;
    }
    actors[nactors] = malloc(n - 7);
    if (!actors[nactors]) return;
    memcpy(actors[nactors], base, n - 8), actors[nactors][n - 8] = 0;
    nactors++;
}

// ---- verified TotK story & progression milestones (confirmed on real 1.4.3 progress.sav)
typedef struct {
    StatsStoryId id;
    const char *ach_id;
    const char *flag;     // primary GameData flag name (NULL for derived milestones like all sages)
    const char *alt_flag; // optional secondary OR flag (e.g. IsGameClear)
    uint8_t is_enum_complete;
    uint8_t is_bool;      // Bool in live GameData manager (else Int)
    uint8_t is_major;     // 1 plays Sys_Challenge_Complete.bwav
} StoryDef;

static const StoryDef kStories[STATS_STORY_COUNT] = {
    {STORY_PURAH_PAD,      "story_purah_pad",      "IsGet.Obj_DRStone_Get",                  NULL,          0, 1, 0},
    {STORY_CAMERA,         "story_camera",         "IsGet.Obj_Camera",                       NULL,          0, 1, 0},
    {STORY_COMPENDIUM,     "story_compendium",     "IsGet.Obj_PictureBook",                  NULL,          0, 1, 0},
    {STORY_AUTOBUILD,      "story_autobuild",      "IsGet.Obj_AutoBuilder",                  NULL,          0, 1, 0},
    {STORY_FIRST_KOROK,    "story_first_korok",    "IsGet.Obj_KorokNuts",                    NULL,          0, 1, 0},
    {STORY_SAGE_WILL,      "story_sage_will",      "IsGet.Obj_SageWill",                     NULL,          0, 1, 0},
    {STORY_MASTER_SWORD,   "story_master_sword",   "IsGet.Weapon_Sword_070",                 NULL,          0, 1, 1},
    {STORY_HYLIAN_SHIELD,  "story_hylian_shield",  "IsGet.Weapon_Shield_030",                NULL,          0, 1, 0},
    {STORY_HESTU_GIFT,     "story_hestu_gift",     "IsGet.Obj_ProofKorok",                   NULL,          0, 1, 1},
    {STORY_BOSS_RITO,      "story_boss_rito",      "DefeatedEnemyNum.Enemy_DungeonBoss_Rito",   NULL,       0, 0, 0},
    {STORY_BOSS_GORON,     "story_boss_goron",     "DefeatedEnemyNum.Enemy_DungeonBoss_Goron",  NULL,       0, 0, 0},
    {STORY_BOSS_ZORA,      "story_boss_zora",      "DefeatedEnemyNum.Enemy_DungeonBoss_Zora",   NULL,       0, 0, 0},
    {STORY_BOSS_GERUDO,    "story_boss_gerudo",    "DefeatedEnemyNum.Enemy_DungeonBoss_Gerudo", NULL,       0, 0, 0},
    {STORY_BOSS_ZONAU,     "story_boss_zonau",     "DefeatedEnemyNum.Enemy_DungeonBoss_Zonau",  NULL,       0, 0, 0},
    {STORY_BOSS_PHANTOM,   "story_boss_phantom",   "DefeatedEnemyNum.Enemy_PhantomGanon",    NULL,          0, 0, 0},
    {STORY_SAGE_WIND,      "story_sage_wind",      "Step_SageOfWind",                        NULL,          1, 0, 0},
    {STORY_SAGE_FIRE,      "story_sage_fire",      "Step_SageOfFire",                        NULL,          1, 0, 0},
    {STORY_SAGE_WATER,     "story_sage_water",     "Step_SageOfZora",                        NULL,          1, 0, 0},
    {STORY_SAGE_LIGHTNING, "story_sage_lightning", "Step_SageOfGerudo",                      NULL,          1, 0, 0},
    {STORY_SAGE_SPIRIT,    "story_sage_spirit",    "Step_SageOfSoul",                        NULL,          1, 0, 0},
    {STORY_ALL_SAGES,      "story_all_sages",      NULL,                                     NULL,          0, 0, 1},
    {STORY_GAME_CLEAR,     "story_game_clear",     "DefeatedEnemyNum.Enemy_Ganondorf",       "IsGameClear", 0, 0, 1},
};

// ---- the save's flags
typedef struct { uint32_t h, v; } Flag;
static Flag *flags;
static size_t nflags;

static int flag_cmp(const void *a, const void *b) {
    uint32_t x = ((const Flag *)a)->h, y = ((const Flag *)b)->h;
    return x < y ? -1 : x > y;
}

static const Flag *flag(uint32_t h) {
    Flag key = {h, 0};
    return nflags ? bsearch(&key, flags, nflags, sizeof *flags, flag_cmp) : NULL;
}

static int load_save(const char *path) {
    uint64_t n = 0;
    uint8_t *d = plat_file_read(path, &n);
    if (!d || n < 0x28 || rd32(d) != 0x01020304u) {
        free(d);
        return 0;
    }
    uint32_t end = rd32(d + 8);
    if (end > n) end = (uint32_t)n;
    size_t cnt = end > 0x20 ? (end - 0x20) / 8 : 0;
    Flag *f = malloc((cnt ? cnt : 1) * sizeof *f);
    if (!f) {
        free(d);
        return 0;
    }
    size_t k = 0;
    for (size_t i = 0; i < cnt; i++) {
        f[k].h = rd32(d + 0x20 + 8 * i), f[k].v = rd32(d + 0x24 + 8 * i);
        if (f[k].h) k++;
    }
    free(d);
    qsort(f, k, sizeof *f, flag_cmp);
    free(flags);
    flags = f, nflags = k;
    return 1;
}

// ---- live flags: the game's GameData manager, hardened with mem_guest_readable and bounds checks
enum { SEC_BOOL = 0x10, SEC_INT = 0xd0, SEC_FLOAT = 0x190, SEC_ENUM = 0x250, LIVE_MS = 2000 };
enum { LV_U32, LV_U8 };
enum { MAX_SECTION_RECORDS = 200000, MAX_SECTION_SLOTS = 500000 };

typedef struct { uint32_t h; uint8_t kind; uint64_t at; } Live;
static Live *live;
static size_t nlive;
static uint64_t live_slot, live_mgr;
static uint64_t live_recs[4];

static int readable(uint64_t a, uint64_t n) { return a && n && a + n >= a && mem_guest_readable(a, n); }

static uint64_t rq(uint64_t a) { uint64_t v = 0; memcpy(&v, (const void *)(uintptr_t)a, 8); return v; }
static uint32_t rw(uint64_t a) { uint32_t v = 0; memcpy(&v, (const void *)(uintptr_t)a, 4); return v; }

typedef struct { uint64_t recs, map; uint32_t count, slots; } Section;

static int section(uint64_t mgr, uint32_t at, uint32_t stride, Section *s) {
    if (!readable(mgr + at, 0x20)) return 0;
    s->count = rw(mgr + at);
    s->recs = rq(mgr + at + 8);
    s->map = rq(mgr + at + 0x10);
    s->slots = rw(mgr + at + 0x1c);
    if (!s->count || s->count > MAX_SECTION_RECORDS || rw(mgr + at + 0x18) != s->count) return 0;
    if (!s->slots || s->slots < s->count || s->slots > MAX_SECTION_SLOTS) return 0;
    if (!s->recs || !s->map || (s->recs & 7) || (s->map & 7)) return 0;
    return readable(s->map, (uint64_t)s->slots * 8) && readable(s->recs, (uint64_t)s->count * stride);
}

static int64_t section_find(const Section *s, uint32_t h) {
    if (!h || !s->slots || !s->map || !s->count) return -1;
    for (uint32_t i = h % s->slots, n = 0; n < s->slots; n++, i = i + 1 == s->slots ? 0 : i + 1) {
        uint64_t entry = s->map + 8ull * i;
        if (!readable(entry, 8)) return -1;
        uint32_t k = rw(entry);
        if (k == h) {
            uint32_t idx = rw(entry + 4);
            return idx < s->count ? (int64_t)idx : -1;
        }
        if (!k) return -1;
    }
    return -1;
}

static int manager_ok(uint64_t mgr, Section *ints) {
    Section other;
    if ((mgr & 7) || mgr <= 0x100000 || !readable(mgr, 0x300)) return 0;
    if (!section(mgr, SEC_INT, 0x28, ints) || !section(mgr, SEC_BOOL, 0x18, &other) ||
        !section(mgr, SEC_ENUM, 0x38, &other) || !section(mgr, SEC_FLOAT, 0x28, &other))
        return 0;
    int64_t i = section_find(ints, mm3("PlayerStatus.MaxLife"));
    if (i < 0) return 0;
    uint64_t rec = ints->recs + 0x28ull * (uint64_t)i;
    return readable(rec, 0x28) && rq(rec) != 0;
}

static void live_add(Live **out, size_t *n, size_t *cap, const Section *s, uint32_t stride, uint32_t off, uint8_t kind,
                     uint32_t h) {
    int64_t i = section_find(s, h);
    if (i < 0) return;
    uint64_t addr = s->recs + (uint64_t)stride * (uint64_t)i + off;
    if (!readable(addr, kind == LV_U8 ? 1 : 4)) return;
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 8192;
        Live *g = realloc(*out, *cap * sizeof **out);
        if (!g) return;
        *out = g;
    }
    (*out)[(*n)++] = (Live){h, kind, addr};
}

static int live_cmp(const void *a, const void *b) {
    uint32_t x = ((const Live *)a)->h, y = ((const Live *)b)->h;
    return x < y ? -1 : x > y;
}

static const uint32_t kSecs[4] = {SEC_INT, SEC_BOOL, SEC_ENUM, SEC_FLOAT};

static int live_same(void) {
    if (!live_slot || !live_mgr || !readable(live_slot, 8) || rq(live_slot) != live_mgr ||
        !readable(live_mgr, 0x300))
        return 0;
    for (int i = 0; i < 4; i++)
        if (rq(live_mgr + kSecs[i] + 8) != live_recs[i]) return 0;
    return 1;
}

static int live_find(void) {
    if (live_same()) return 1;
    nlive = 0, live_mgr = 0;
    if (frame_step_world_us() < 0 || fs_save_busy()) return 0;
    Section ints;
    if (live_slot && readable(live_slot, 8) && manager_ok(rq(live_slot), &ints)) {
        live_mgr = rq(live_slot);
    } else {
        static uint64_t next_scan;
        static int scans;
        uint64_t now = plat_now_ms();
        if (now < next_scan) return 0;
        next_scan = now + 10000;
        live_slot = 0;
        const RtLoaded *m = ldr_count() ? ldr_module(0) : NULL;
        const RtGuestLayout *g = mem_layout();
        if (!m || !g || m->data_off >= m->size) return 0;
        uint64_t from = m->base + m->data_off, to = m->base + m->size, probed = 0;
        for (uint64_t a = from & ~7ull; a + 8 <= to && !live_slot; a += 8) {
            if (((a - from) & 0xfff) == 0 && !readable(a, 0x1000 < to - a ? 0x1000 : to - a)) {
                a += 0xff8;
                continue;
            }
            if (!readable(a, 8)) continue;
            uint64_t p = rq(a);
            if ((p & 7) || !((p - g->heap.base < g->heap.size) || (p - g->alias.base < g->alias.size))) continue;
            probed++;
            if (manager_ok(p, &ints)) live_slot = a, live_mgr = p;
        }
        if (!live_slot) {
            if (++scans <= 3)
                rt_log("stats: no GameData manager in main's data yet (%llu heap pointers probed); the save is read",
                       (unsigned long long)probed);
            return 0;
        }
        rt_log("stats: the game's GameData manager at %#llx (pointer at main+%#llx): statistics read live",
               (unsigned long long)live_mgr, (unsigned long long)(live_slot - ldr_module(0)->base));
    }
    Section bools, enums, floats;
    if (!section(live_mgr, SEC_BOOL, 0x18, &bools) || !section(live_mgr, SEC_ENUM, 0x38, &enums) ||
        !section(live_mgr, SEC_FLOAT, 0x28, &floats)) {
        live_mgr = 0;
        return 0;
    }
    for (int i = 0; i < 4; i++) live_recs[i] = rq(live_mgr + kSecs[i] + 8);
    Live *out = NULL;
    size_t n = 0, cap = 0;
    for (size_t i = 0; i < nactors; i++) {
        live_add(&out, &n, &cap, &ints, 0x28, 0x1c, LV_U32, flagf("DefeatedEnemyNum.%s", actors[i]));
        live_add(&out, &n, &cap, &enums, 0x38, 0x1c, LV_U32, flagf("PictureBookData.%s.State", actors[i]));
        live_add(&out, &n, &cap, &bools, 0x18, 0x16, LV_U8, flagf("IsGet.%s", actors[i]));
    }
    for (size_t i = 0; i < ncooks; i++)
        live_add(&out, &n, &cap, &bools, 0x18, 0x16, LV_U8, flagf("RecipeCard.Content.%s.IsCooked", cooks[i]));
    for (int i = 0; i < STATS_STORY_COUNT; i++) {
        const StoryDef *st = &kStories[i];
        if (!st->flag) continue;
        if (st->is_enum_complete) live_add(&out, &n, &cap, &enums, 0x38, 0x1c, LV_U32, mm3(st->flag));
        else if (st->is_bool) live_add(&out, &n, &cap, &bools, 0x18, 0x16, LV_U8, mm3(st->flag));
        else live_add(&out, &n, &cap, &ints, 0x28, 0x1c, LV_U32, mm3(st->flag));
        if (st->alt_flag) live_add(&out, &n, &cap, &bools, 0x18, 0x16, LV_U8, mm3(st->alt_flag));
    }
    live_add(&out, &n, &cap, &bools, 0x18, 0x16, LV_U8, mm3("HavePlayedEvent.Dm_OP_0015"));
    live_add(&out, &n, &cap, &ints, 0x28, 0x1c, LV_U32, mm3("PlayerStatus.MaxLife"));
    live_add(&out, &n, &cap, &floats, 0x28, 0x1c, LV_U32, mm3("PlayerStatus.MaxStamina"));
    qsort(out, n, sizeof *out, live_cmp);
    free(live);
    live = out, nlive = n;
    rt_log("stats: %zu flags read live", nlive);
    return nlive > 0;
}

static int live_read(void) {
    if (!live_same() || frame_step_world_us() < 0 || fs_save_busy()) return 0;
    Flag *f = malloc((nlive ? nlive : 1) * sizeof *f);
    if (!f) return 0;
    for (size_t i = 0; i < nlive; i++) {
        size_t sz = live[i].kind == LV_U8 ? 1 : 4;
        if (!readable(live[i].at, sz)) {
            free(f);
            nlive = 0;
            live_mgr = 0;
            return 0;
        }
        f[i].h = live[i].h;
        f[i].v = live[i].kind == LV_U8 ? *(const volatile uint8_t *)(uintptr_t)live[i].at
                                       : *(const volatile uint32_t *)(uintptr_t)live[i].at;
    }
    free(flags);
    flags = f, nflags = nlive;
    return 1;
}

// ---- the Hero's Path: <slot>/footprint.sav
#define FOOT_JUMP_M 500.0
static struct { uint32_t dist_m, layer_m[3], deaths, warps, points; int valid; } foot;

static void foot_read(const char *progress_path) {
    char path[1200];
    snprintf(path, sizeof path, "%s", progress_path);
    char *slash = strrchr(path, '/');
    if (!slash) slash = strrchr(path, '\\');
    if (!slash || (size_t)(slash - path) + 16 >= sizeof path) return;
    snprintf(slash + 1, sizeof path - (size_t)(slash + 1 - path), "footprint.sav");
    uint64_t n = 0;
    uint8_t *d = plat_file_read(path, &n);
    if (!d || n < 368 || rd32(d) != 0x01020304u) {
        free(d);
        return;
    }
    uint32_t end = rd32(d + 8), count = rd32(d + 76), at = 364;
    if (end > n) end = (uint32_t)n;
    for (uint32_t o = 0x20; o + 8 <= end; o += 8) {
        uint32_t h = rd32(d + o), v = rd32(d + o + 4);
        if (h == 149471811u) count = v;
        if (h == 636271612u && v + 8 <= n) at = v + 8;
    }
    if ((uint64_t)at + 4ull * count > n) count = (uint32_t)((n - at) / 4);
    double layer[3] = {0, 0, 0};
    uint32_t deaths = 0, warps = 0;
    int px = 0, py = 0, pl = -1, pbreak = 1;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t w = rd32(d + at + 4ull * i);
        int y = (int)(w >> 20 & 0xfff), x = (int)(w >> 6 & 0x1fff), l = (int)(w >> 3 & 3);
        if (!(w >> 19 & 1)) y = -y;
        if (w >> 5 & 1) x = -x;
        deaths += w >> 1 & 1, warps += w >> 2 & 1;
        if (!pbreak && l == pl && l < 3) {
            double step = sqrt((double)(x - px) * (x - px) + (double)(y - py) * (y - py));
            if (step <= FOOT_JUMP_M) layer[l] += step;
        }
        px = x, py = y, pl = l, pbreak = (w >> 1 & 3) != 0;
    }
    free(d);
    foot.layer_m[0] = (uint32_t)layer[0], foot.layer_m[1] = (uint32_t)layer[1], foot.layer_m[2] = (uint32_t)layer[2];
    foot.dist_m = foot.layer_m[0] + foot.layer_m[1] + foot.layer_m[2];
    foot.deaths = deaths, foot.warps = warps, foot.points = count, foot.valid = 1;
}

// ---- statistics
static const struct { const char *prefix, *key; uint32_t tiers[3]; } kFamilies[STATS_FAMILIES] = {
    {"Enemy_Bokoblin_", "bokoblin", {100, 500, 1000}}, {"Enemy_Moriblin_", "moblin", {50, 250, 500}},
    {"Enemy_Lizalfos_", "lizalfos", {50, 250, 500}},   {"Enemy_Horablin_", "horriblin", {30, 150}},
    {"Enemy_Lynel_", "lynel", {10}},                   {"Enemy_Giant_", "hinox", {10}},
    {"Enemy_Golem_", "talus", {10}},                   {"Enemy_CaveMaster_", "bubbulfrog", {5, 50}},
    {"Enemy_Drake_", "gleeok", {3}},                   {"Enemy_Mogurudo_", "frox", {3}},
    {"Enemy_LikeLike_", "like_like", {25, 100}},       {"Enemy_Wizzrobe_", "wizzrobe", {10}},
    {"Enemy_Zonau_", "construct", {100, 500, 1000}},   {"Enemy_Keese", "keese", {50, 250}},
    {"Enemy_Chuchu", "chuchu", {50, 250}},             {"Enemy_Octarock", "octorok", {25, 100}},
    {"Enemy_Zombie_", "gibdo", {25, 100}},             {"Enemy_Assassin_", "yiga", {20, 100}}};

static PlatMutex lock = PLAT_MUTEX_INIT;
static StatsView view;
static uint64_t unlocked[STATS_ACH_MAX];
static char ach_path[1100], goals_path[1100];

static int name_slot(const char **seen, int *n, int cap, const char *name) {
    for (int i = 0; i < *n; i++)
        if (!strcmp(seen[i], name)) return i;
    if (*n == cap) return -1;
    seen[*n] = name;
    return (*n)++;
}

static char fam_names[STATS_FAMILIES][64];

static void fold(const char *in, char *out, size_t cap) {
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 3 < cap;) {
        if (*p >= 'A' && *p <= 'Z') out[o++] = (char)(*p++ + 32);
        else if (*p == 0xd0 && p[1] >= 0x90 && p[1] <= 0x9f) out[o++] = (char)0xd0, out[o++] = (char)(p[1] + 0x20), p += 2;
        else if (*p == 0xd0 && p[1] >= 0xa0 && p[1] <= 0xaf) out[o++] = (char)0xd1, out[o++] = (char)(p[1] - 0x20), p += 2;
        else if (*p == 0xd0 && p[1] == 0x81) out[o++] = (char)0xd1, out[o++] = (char)0x91, p += 2;
        else out[o++] = (char)*p++;
    }
    out[o] = 0;
}

static void capitalise(char *s) {
    unsigned char *p = (unsigned char *)s;
    if (*p >= 'a' && *p <= 'z') *p -= 32;
    else if (p[0] == 0xd0 && p[1] >= 0xb0 && p[1] <= 0xbf) p[1] -= 0x20;
    else if (p[0] == 0xd1 && p[1] >= 0x80 && p[1] <= 0x8f) p[0] = 0xd0, p[1] += 0x20;
    else if (p[0] == 0xd1 && p[1] == 0x91) p[0] = 0xd0, p[1] = 0x81;
}

static int word_edge(const char *s, const char *at, size_t n) {
    int before = at == s || at[-1] == ' ' || at[-1] == '-';
    int after = !at[n] || at[n] == ' ' || at[n] == '-';
    return before && after;
}

static int in_all(char (*folded)[128], int n, const char *w, size_t len) {
    char key[128];
    if (len >= sizeof key) return 0;
    memcpy(key, w, len), key[len] = 0;
    for (int i = 0; i < n; i++) {
        const char *hit = folded[i], *found = NULL;
        while ((hit = strstr(hit, key))) {
            if (word_edge(folded[i], hit, len)) found = hit;
            hit++;
        }
        if (!found) return 0;
    }
    return 1;
}

static void families_name(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int f = 0; f < STATS_FAMILIES; f++) {
        enum { MAXV = 48 };
        const char *v[MAXV];
        static char folded[MAXV][128];
        int n = 0;
        char junior[96];
        snprintf(junior, sizeof junior, "%sJunior", kFamilies[f].prefix);
        const char *base = name_of(junior);
        if (base) {
            snprintf(fam_names[f], sizeof fam_names[f], "%s", base);
            continue;
        }
        size_t plen = strlen(kFamilies[f].prefix);
        for (size_t i = 0; i < nactors && n < MAXV; i++) {
            const char *nm;
            if (strncmp(actors[i], kFamilies[f].prefix, plen) || !flag(flagf("DefeatedEnemyNum.%s", actors[i])) ||
                !(nm = name_of(actors[i])))
                continue;
            int dup = 0;
            for (int j = 0; j < n; j++) dup |= !strcmp(v[j], nm);
            if (!dup) fold(nm, folded[n], sizeof folded[n]), v[n++] = nm;
        }
        if (!n) continue;
        const char *w0 = folded[0];
        size_t best_at = 0, best_len = 0, len0 = strlen(w0);
        for (size_t a = 0; a < len0; a++) {
            if (a && w0[a - 1] != ' ' && w0[a - 1] != '-') continue;
            for (size_t b = a + 1; b <= len0; b++) {
                if (w0[b] && w0[b] != ' ' && w0[b] != '-') continue;
                if (b - a > best_len && in_all(folded, n, w0 + a, b - a)) best_at = a, best_len = b - a;
            }
        }
        if (best_len && n > 1) {
            snprintf(fam_names[f], sizeof fam_names[f], "%.*s", (int)best_len, w0 + best_at);
            capitalise(fam_names[f]);
            continue;
        }
        size_t suf = 0, chars = 0;
        for (;;) {
            size_t k = suf + 1;
            while (k <= len0 && ((unsigned char)w0[len0 - k] & 0xc0) == 0x80) k++;
            if (k > len0) break;
            int all = 1;
            for (int i = 1; i < n && all; i++) {
                size_t li = strlen(folded[i]);
                all = li >= k && !memcmp(folded[i] + li - k, w0 + len0 - k, k);
            }
            if (!all) break;
            suf = k, chars++;
        }
        if (n > 1 && chars >= 2 && (unsigned char)w0[len0 - suf] >= 0xe0)
            snprintf(fam_names[f], sizeof fam_names[f], "%s", w0 + len0 - suf);
        else snprintf(fam_names[f], sizeof fam_names[f], "%s", v[0]);
    }
}

static void compute_story(StatsView *s) {
    uint32_t complete_h = mm3("Complete");
    memset(s->story_prog, 0, sizeof s->story_prog);
    for (int i = 0; i < STATS_STORY_COUNT; i++) {
        const StoryDef *st = &kStories[i];
        if (!st->flag) continue;
        const Flag *f = flag(mm3(st->flag));
        uint32_t hit = 0;
        if (f) hit = st->is_enum_complete ? (f->v == complete_h) : (f->v != 0);
        if (!hit && st->alt_flag) {
            const Flag *af = flag(mm3(st->alt_flag));
            if (af && af->v != 0) hit = 1;
        }
        s->story_prog[st->id] = hit;
    }
    s->story_prog[STORY_ALL_SAGES] = s->story_prog[STORY_SAGE_WIND] + s->story_prog[STORY_SAGE_FIRE] +
                                     s->story_prog[STORY_SAGE_WATER] + s->story_prog[STORY_SAGE_LIGHTNING] +
                                     s->story_prog[STORY_SAGE_SPIRIT];
}

// During the prologue (OpeningField), Link temporarily holds 30 hearts and 3 stamina wheels before
// Ganondorf drains them and Link wakes up in the Room of Awakening (Dm_OP_0015 / Purah Pad).
// Gate heart and stamina stats while either flag is present in the save/live table and neither is set.
static int in_prologue(void) {
    const Flag *op15 = flag(mm3("HavePlayedEvent.Dm_OP_0015"));
    const Flag *pad = flag(mm3("IsGet.Obj_DRStone_Get"));
    return (op15 || pad) && (!op15 || !op15->v) && (!pad || !pad->v);
}

static void compute(StatsView *s) {
    memset(s->family, 0, sizeof s->family);
    families_name();
    for (int f = 0; f < STATS_FAMILIES; f++) snprintf(s->family[f].name, sizeof s->family[f].name, "%s", fam_names[f]);
    s->kills = s->kinds = s->kinds_max = 0;
    s->weapons = s->weapons_max = s->armor = s->armor_max = s->sets = s->sets_max = 0;
    s->items = s->items_max = s->compendium = s->compendium_max = 0;
    uint32_t unopened = mm3("Unopened");
    enum { CAP = 4096 };
    static const char *wseen[CAP], *aseen[CAP], *iseen[CAP], *sets[CAP][3];
    static uint8_t wgot[CAP], agot[CAP], igot[CAP], sgot[CAP][3];
    int nw = 0, na = 0, ni = 0, ns = 0;
    memset(wgot, 0, sizeof wgot), memset(agot, 0, sizeof agot), memset(igot, 0, sizeof igot);
    memset(sgot, 0, sizeof sgot);
    for (size_t i = 0; i < nactors; i++) {
        const char *a = actors[i];
        const Flag *k = flag(flagf("DefeatedEnemyNum.%s", a));
        const Flag *pb = flag(flagf("PictureBookData.%s.State", a));
        if (pb) {
            s->compendium_max++;
            if (pb->v != unopened) s->compendium++;
        }
        if (k) {
            s->kills += k->v;
            if (pb && !strncmp(a, "Enemy_", 6)) {
                s->kinds_max++;
                if (k->v) s->kinds++;
            }
            for (int f = 0; f < STATS_FAMILIES; f++)
                if (!strncmp(a, kFamilies[f].prefix, strlen(kFamilies[f].prefix))) {
                    s->family[f].count += k->v;
                }
        }
        const Flag *g = flag(flagf("IsGet.%s", a));
        const char *nm = g ? name_of(a) : NULL;
        if (!nm) continue;
        int slot;
        if (!strncmp(a, "Weapon_", 7) && (slot = name_slot(wseen, &nw, CAP, nm)) >= 0) wgot[slot] |= g->v != 0;
        if (!strncmp(a, "Item_", 5) && (slot = name_slot(iseen, &ni, CAP, nm)) >= 0) igot[slot] |= g->v != 0;
        if (!strncmp(a, "Armor_", 6) && (slot = name_slot(aseen, &na, CAP, nm)) >= 0) agot[slot] |= g->v != 0;
    }
    for (size_t i = 0; i < nactors; i++) {
        const char *a = actors[i];
        size_t len = strlen(a);
        if (strncmp(a, "Armor_", 6) || len < 11 || strcmp(a + len - 5, "_Head")) continue;
        char up[128], lo[128];
        if (len >= sizeof up - 1) continue;
        snprintf(up, sizeof up, "%.*s_Upper", (int)(len - 5), a);
        snprintf(lo, sizeof lo, "%.*s_Lower", (int)(len - 5), a);
        const char *t[3] = {name_of(a), name_of(up), name_of(lo)};
        if (!t[0] || !t[1] || !t[2] || !flag(flagf("IsGet.%s", a)) || !flag(flagf("IsGet.%s", up)) ||
            !flag(flagf("IsGet.%s", lo)))
            continue;
        int found = -1;
        for (int j = 0; j < ns && found < 0; j++)
            if (!strcmp(sets[j][0], t[0]) && !strcmp(sets[j][1], t[1]) && !strcmp(sets[j][2], t[2])) found = j;
        if (found < 0 && ns < CAP) found = ns++, sets[found][0] = t[0], sets[found][1] = t[1], sets[found][2] = t[2];
    }
    for (int j = 0; j < ns; j++)
        for (int p = 0; p < 3; p++) {
            int slot = name_slot(aseen, &na, CAP, sets[j][p]);
            sgot[j][p] = slot >= 0 && agot[slot];
        }
    for (int i = 0; i < nw; i++) s->weapons += wgot[i];
    for (int i = 0; i < na; i++) s->armor += agot[i];
    for (int i = 0; i < ni; i++) s->items += igot[i];
    for (int j = 0; j < ns; j++) s->sets += sgot[j][0] && sgot[j][1] && sgot[j][2];
    s->weapons_max = (uint32_t)nw, s->armor_max = (uint32_t)na, s->items_max = (uint32_t)ni, s->sets_max = (uint32_t)ns;
    s->meals = s->meals_max = s->elixirs = s->elixirs_max = s->simple = s->simple_max = s->dubious = 0;
    for (size_t i = 0; i < ncooks; i++) {
        const Flag *c = flag(flagf("RecipeCard.Content.%s.IsCooked", cooks[i]));
        if (!c) continue;
        const char *a = cooks[i];
        int done = c->v != 0;
        if (!strncmp(a, "Item_Cook_O_", 12)) s->dubious |= (uint32_t)done;
        else if (!strncmp(a, "Item_Cook_C_17_", 15)) s->elixirs_max++, s->elixirs += (uint32_t)done;
        else if (!strncmp(a, "Item_Cook_", 10)) s->meals_max++, s->meals += (uint32_t)done;
        else s->simple_max++, s->simple += (uint32_t)done;
    }
    s->dist_m = foot.dist_m, s->deaths = foot.deaths, s->warps = foot.warps, s->footprints = foot.points;
    memcpy(s->dist_layer_m, foot.layer_m, sizeof s->dist_layer_m);
    if (in_prologue()) {
        s->hearts = 0;
        s->stamina_wheels = 0.0f;
    } else {
        const Flag *life = flag(mm3("PlayerStatus.MaxLife")), *stamina = flag(mm3("PlayerStatus.MaxStamina"));
        s->hearts = life ? life->v / 4 : 0;
        float st = 0;
        if (stamina) memcpy(&st, &stamina->v, 4);
        s->stamina_wheels = st / 1000.0f;
    }
    compute_story(s);
}

// ---- achievements
typedef struct { const char *id; StatsKind kind; int family; uint32_t target; uint8_t is_major; } Ach;
static Ach achs[STATS_ACH_MAX];
static int nachs;

#define GOALS_MAX 6
typedef struct { const char *key, *id; StatsKind kind; int family; uint32_t goals[GOALS_MAX]; } GoalSet;
static GoalSet sets[24 + STATS_FAMILIES];
static int nsets;

static void set_add(const char *key, const char *id, StatsKind kind, int family, const uint32_t *goals, int n) {
    if (nsets == (int)(sizeof sets / sizeof *sets)) return;
    GoalSet *s = &sets[nsets++];
    *s = (GoalSet){key, id, kind, family, {0}};
    for (int i = 0; i < n && i < GOALS_MAX; i++) s->goals[i] = goals[i];
}

static void sets_default(void) {
    static const uint32_t kills[] = {1, 100, 1000, 5000}, kinds[] = {25, 50, 75}, weapons[] = {25, 75},
                          armor[] = {25, 100}, asets[] = {1, 10, 25}, items[] = {50, 150}, pb[] = {100, 250},
                          hearts[] = {10, 20, 30}, stamina[] = {2, 3};
    set_add("monsters", "kills_", STATS_KILLS, -1, kills, 4);
    set_add("species", "kinds_", STATS_KINDS, -1, kinds, 3);
    static char ids[STATS_FAMILIES][40];
    for (int f = 0; f < STATS_FAMILIES; f++) {
        snprintf(ids[f], sizeof ids[f], "family_%s", kFamilies[f].prefix + 6);
        int n = 0;
        while (n < 3 && kFamilies[f].tiers[n]) n++;
        set_add(kFamilies[f].key, ids[f], STATS_FAMILY, f, kFamilies[f].tiers, n);
    }
    set_add("weapons", "weapons_", STATS_WEAPONS, -1, weapons, 2);
    set_add("armor", "armor_", STATS_ARMOR, -1, armor, 2);
    set_add("armor_sets", "sets_", STATS_SETS, -1, asets, 3);
    set_add("materials", "items_", STATS_ITEMS, -1, items, 2);
    set_add("compendium", "compendium_", STATS_COMPENDIUM, -1, pb, 2);
    static const uint32_t meals[] = {10, 50, 100}, elixirs[] = {5, 13}, simple[] = {20, 50}, dubious[] = {1};
    set_add("meals", "meals_", STATS_MEALS, -1, meals, 3);
    set_add("elixirs", "elixirs_", STATS_ELIXIRS, -1, elixirs, 2);
    set_add("roasted_frozen", "simple_", STATS_SIMPLE, -1, simple, 2);
    set_add("dubious_food", "dubious_", STATS_DUBIOUS, -1, dubious, 1);
    static const uint32_t km[] = {10, 50, 100, 250, 500}, sky_km[] = {10, 50}, depths_km[] = {10, 50};
    set_add("kilometres", "km_", STATS_DISTANCE, -1, km, 5);
    set_add("kilometres_sky", "km_sky_", STATS_DIST_SKY, -1, sky_km, 2);
    set_add("kilometres_depths", "km_depths_", STATS_DIST_DEPTHS, -1, depths_km, 2);
    set_add("hearts", "hearts_", STATS_HEARTS, -1, hearts, 3);
    set_add("stamina", "stamina_", STATS_STAMINA, -1, stamina, 2);
}

static int u32_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static const char kGoalsHead[] =
    "# Achievement goals of the Achievements tab in the settings menu (F1).\n"
    "# Each line: a statistic, '=', then up to 6 goals separated by commas; each goal is one achievement.\n"
    "# Change, add or remove goals, then restart the game. Nothing after '=' turns a line's achievements off.\n"
    "# A line that is missing or not understood keeps its default; delete this file to get every default back.\n"
    "# Unlocked achievements are in unlocked.txt next to this file; a goal you change starts locked.\n";

static void goals_write(void) {
    size_t cap = 8192, at = 0;
    char *out = malloc(cap);
    if (!out) return;
    at += (size_t)snprintf(out + at, cap - at, "%s", kGoalsHead);
    for (int s = 0; s < nsets; s++) {
        if (s == 0) at += (size_t)snprintf(out + at, cap - at, "\n# Monsters\n");
        if (s == 2) at += (size_t)snprintf(out + at, cap - at, "\n# Monsters defeated by family, all variants together\n");
        if (!strcmp(sets[s].key, "weapons")) at += (size_t)snprintf(out + at, cap - at, "\n# Collection\n");
        if (!strcmp(sets[s].key, "meals"))
            at += (size_t)snprintf(out + at, cap - at, "\n# Cooking: kinds of dishes in the recipe book\n");
        if (!strcmp(sets[s].key, "kilometres"))
            at += (size_t)snprintf(out + at, cap - at, "\n# Travel: kilometres on the Hero's Path (all, sky, Depths)\n");
        if (!strcmp(sets[s].key, "hearts")) at += (size_t)snprintf(out + at, cap - at, "\n# The hero\n");
        at += (size_t)snprintf(out + at, cap - at, "%s =", sets[s].key);
        for (int g = 0; g < GOALS_MAX && sets[s].goals[g]; g++)
            at += (size_t)snprintf(out + at, cap - at, "%s %u", g ? "," : "", sets[s].goals[g]);
        at += (size_t)snprintf(out + at, cap - at, "\n");
    }
    if (!plat_file_write_atomic(goals_path, out, at)) rt_log("stats: cannot write %s", goals_path);
    else rt_log("stats: wrote the default achievement goals to %s", goals_path);
    free(out);
}

static int key_eq(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if ((*a | 32) != (*b | 32)) return 0;
    return !*a && !*b;
}

static void goals_read(void) {
    uint64_t n = 0;
    char *raw = (char *)plat_file_read(goals_path, &n);
    if (!raw) {
        goals_write();
        return;
    }
    char *buf = malloc(n + 1);
    if (!buf) {
        free(raw);
        return;
    }
    memcpy(buf, raw, n), buf[n] = 0;
    free(raw);
    int read = 0, bad = 0;
    for (char *line = buf, *next; line; line = next) {
        next = strpbrk(line, "\r\n");
        if (next) *next++ = 0;
        char *c = strpbrk(line, "#;");
        if (c) *c = 0;
        char *eq = strchr(line, '=');
        if (!eq) {
            for (char *p = line; *p; p++) bad |= *p != ' ' && *p != '\t';
            continue;
        }
        *eq = 0;
        char key[48];
        if (sscanf(line, " %47[A-Za-z_]", key) != 1) {
            bad = 1;
            continue;
        }
        GoalSet *set = NULL;
        for (int s = 0; s < nsets; s++)
            if (key_eq(sets[s].key, key)) set = &sets[s];
        if (!set) {
            rt_log("stats: goals.ini: unknown statistic '%s'", key);
            bad = 1;
            continue;
        }
        uint32_t goals[GOALS_MAX];
        int k = 0, ok = 1;
        for (char *p = eq + 1; *p;) {
            while (*p == ' ' || *p == '\t' || *p == ',') p++;
            if (!*p) break;
            char *end;
            unsigned long v = strtoul(p, &end, 10);
            if (end == p || v < 1 || v > 1000000000ul || k == GOALS_MAX) {
                ok = 0;
                break;
            }
            int dup = 0;
            for (int i = 0; i < k; i++) dup |= goals[i] == v;
            if (!dup) goals[k++] = (uint32_t)v;
            p = end;
        }
        if (!ok) {
            rt_log("stats: goals.ini: '%s' keeps its default goals (goals are 1 to 1000000000, at most %d)", key,
                   GOALS_MAX);
            bad = 1;
            continue;
        }
        qsort(goals, (size_t)k, sizeof *goals, u32_cmp);
        memset(set->goals, 0, sizeof set->goals);
        memcpy(set->goals, goals, (size_t)k * sizeof *goals);
        read++;
    }
    free(buf);
    rt_log("stats: achievement goals from %s (%d lines read%s)", goals_path, read, bad ? ", some ignored" : "");
}

static void achs_define(void) {
    static char ids[STATS_ACH_MAX][48];
    nachs = 0;
    nsets = 0;
    sets_default();
    goals_read();
    // Story & milestone achievements first (fixed verified IDs, not overridden by goals.ini)
    for (int i = 0; i < STATS_STORY_COUNT && nachs < STATS_ACH_MAX; i++) {
        const StoryDef *st = &kStories[i];
        uint32_t target = (st->id == STORY_ALL_SAGES) ? 5u : 1u;
        achs[nachs++] = (Ach){st->ach_id, STATS_STORY, st->id, target, st->is_major};
    }
    for (int s = 0; s < nsets; s++)
        for (int g = 0; g < GOALS_MAX && sets[s].goals[g] && nachs < STATS_ACH_MAX; g++) {
            snprintf(ids[nachs], sizeof ids[nachs], "%s%u", sets[s].id, sets[s].goals[g]);
            uint8_t major = (sets[s].kind == STATS_KILLS && sets[s].goals[g] >= 5000) ||
                            (sets[s].kind == STATS_HEARTS && sets[s].goals[g] >= 30);
            achs[nachs] = (Ach){ids[nachs], sets[s].kind, sets[s].family, sets[s].goals[g], major};
            nachs++;
        }
}

static uint32_t ach_progress(const StatsView *s, const Ach *a) {
    switch (a->kind) {
    case STATS_KILLS: return s->kills;
    case STATS_KINDS: return s->kinds;
    case STATS_FAMILY: return (a->family >= 0 && a->family < STATS_FAMILIES) ? s->family[a->family].count : 0;
    case STATS_WEAPONS: return s->weapons;
    case STATS_ARMOR: return s->armor;
    case STATS_SETS: return s->sets;
    case STATS_ITEMS: return s->items;
    case STATS_COMPENDIUM: return s->compendium;
    case STATS_MEALS: return s->meals;
    case STATS_ELIXIRS: return s->elixirs;
    case STATS_SIMPLE: return s->simple;
    case STATS_DUBIOUS: return s->dubious;
    case STATS_DISTANCE: return s->dist_m / 1000;
    case STATS_DIST_SKY: return s->dist_layer_m[0] / 1000;
    case STATS_DIST_DEPTHS: return s->dist_layer_m[2] / 1000;
    case STATS_HEARTS: return s->hearts;
    case STATS_STAMINA: return (uint32_t)(s->stamina_wheels + 1e-3f);
    case STATS_STORY: return (a->family >= 0 && a->family < STATS_STORY_COUNT) ? s->story_prog[a->family] : 0;
    }
    return 0;
}

static char *other_unlocks;
static size_t other_n;

static void ach_load(void) {
    uint64_t n = 0;
    char *t = (char *)plat_file_read(ach_path, &n);
    if (!t) return;
    char *buf = malloc(n + 1);
    if (buf) {
        memcpy(buf, t, n), buf[n] = 0;
        for (char *line = strtok(buf, "\r\n"); line; line = strtok(NULL, "\r\n")) {
            char id[64];
            unsigned long long when = 0;
            if (sscanf(line, "%63s %llu", id, &when) != 2) continue;
            int known = 0;
            for (int i = 0; i < nachs; i++)
                if (!strcmp(achs[i].id, id)) unlocked[i] = when ? when : 1, known = 1;
            size_t len = strlen(line);
            char *g = known ? NULL : realloc(other_unlocks, other_n + len + 2);
            if (g) {
                memcpy(g + other_n, line, len), g[other_n + len] = '\n';
                other_unlocks = g, other_n += len + 1;
            }
        }
        free(buf);
    }
    free(t);
}

// Retry failed writes after 30 enabled seconds, even without another unlock.
static void ach_save(int changed) {
    static int retry;
    if (!changed && (!retry || --retry)) return;
    retry = 30000 / LIVE_MS;
    char *out = malloc(80u * STATS_ACH_MAX + other_n);
    if (!out) return;
    size_t at = 0;
    if (other_n) memcpy(out, other_unlocks, other_n), at = other_n;
    for (int i = 0; i < nachs; i++)
        if (unlocked[i]) at += (size_t)snprintf(out + at, 80, "%s %llu\n", achs[i].id, (unsigned long long)unlocked[i]);
    if (plat_file_write_atomic(ach_path, out, at)) retry = 0;
    else rt_log("stats: cannot write %s", ach_path);
    free(out);
}

enum { LIVE_CONFIRM = 3 };
static uint8_t streak[STATS_ACH_MAX];
static uint8_t seen_below[STATS_ACH_MAX];
static int notices[STATS_ACH_MAX], next_notice, end_notice;
static int notice_pending;

static int unlock_due(uint32_t progress, uint32_t target, int from_save, uint8_t *count) {
    if (progress < target) {
        *count = 0;
        return 0;
    }
    if (from_save) return 1;
    if (*count < 255) (*count)++;
    return *count >= LIVE_CONFIRM;
}

static void streaks_reset(void) { memset(streak, 0, sizeof streak); }

int stats_take_notice(StatsView *out) {
    if (!__atomic_load_n(&notice_pending, __ATOMIC_ACQUIRE)) return -1;
    plat_mutex_lock(&lock);
    int i = -1;
    if (next_notice < end_notice) {
        i = notices[next_notice++];
        if (out) *out = view;
    }
    if (next_notice == end_notice) __atomic_store_n(&notice_pending, 0, __ATOMIC_RELEASE);
    plat_mutex_unlock(&lock);
    return i;
}

static void queue_notice_locked(int idx) {
    if (idx < 0 || idx >= nachs) return;
    if (end_notice < STATS_ACH_MAX) notices[end_notice++] = idx;
}

static void publish_notices_locked(void) {
    if (next_notice < end_notice) __atomic_store_n(&notice_pending, 1, __ATOMIC_RELEASE);
}

// Holding lock. from_save: statistics come from progress.sav, not live GameData.
static int ach_update(int from_save, int paused) {
    int changed = 0;
    for (int i = 0; i < nachs; i++) {
        view.ach[i].id = achs[i].id;
        view.ach[i].kind = achs[i].kind;
        view.ach[i].family = achs[i].family;
        view.ach[i].is_major = achs[i].is_major;
        view.ach[i].target = achs[i].target;
        view.ach[i].progress = ach_progress(&view, &achs[i]);
        if (!paused) {
            if (view.valid && view.live && view.ach[i].progress < achs[i].target) seen_below[i] = 1;
            if (!unlocked[i] && unlock_due(view.ach[i].progress, achs[i].target, from_save, &streak[i])) {
                unlocked[i] = (uint64_t)time(NULL);
                if (seen_below[i]) queue_notice_locked(i);
                changed = 1;
                rt_log("stats: achievement %s unlocked", achs[i].id);
            }
        }
        view.ach[i].unlocked = unlocked[i];
    }
    view.nach = nachs;
    return changed;
}

// ---- the background thread
static volatile int32_t pending = 1;

void stats_save_changed(void) { plat_xchg32(&pending, 1); }

static int newest_save(char *out, size_t cap) {
    uint64_t uid[2];
    account_uid(uid);
    char root[1100];
    snprintf(root, sizeof root, "%s/save/%016llx%016llx", rt_config()->profile, (unsigned long long)uid[1],
             (unsigned long long)uid[0]);
    int64_t best = -1;
    for (int s = 0; s < 32; s++) {
        char p[1200];
        snprintf(p, sizeof p, "%s/slot_%02d/progress.sav", root, s);
        int64_t t = plat_file_mtime(p);
        if (t > best) best = t, snprintf(out, cap, "%s", p);
    }
    return best >= 0;
}

static void stats_main(void *arg) {
    (void)arg;
    plat_thread_priority(PLAT_PRIO_BELOW_NORMAL);
    int ready = 0, demo_sent = 0;
    for (;;) {
        plat_sleep_ms(LIVE_MS);
        if (!cfg_bool("TOTK_ACHIEVEMENTS")) {
            streaks_reset();
            memset(seen_below, 0, sizeof seen_below);
            plat_mutex_lock(&lock);
            next_notice = end_notice = 0;
            __atomic_store_n(&notice_pending, 0, __ATOMIC_RELEASE);
            plat_mutex_unlock(&lock);
            continue;
        }
        ach_save(0);
        int saved = plat_xchg32(&pending, 0);
        if (!ready) {
            if (!saved) continue;
            romfs_image_list("Pack/Actor/", actor_found, NULL);
            if (!nactors) {
                plat_xchg32(&pending, 1);
                continue;
            }
            names_load();
            ach_sound_prewarm();
            ready = 1;
        }
        char path[1200] = "";
        if (saved && newest_save(path, sizeof path)) foot_read(path);
        int paused = cheats_any_active();
        int is_live = live_find() && live_read();
        if (!is_live || paused) streaks_reset();
        if (!is_live && (!saved || !*path || !load_save(path))) continue;
        StatsView s;
        plat_mutex_lock(&lock);
        s = view;
        plat_mutex_unlock(&lock);
        uint32_t kills = s.kills, items = s.items, weapons = s.weapons;
        compute(&s);
        s.valid = 1;
        s.live = is_live;
        s.cheats_paused = paused;
        s.when = is_live ? (uint64_t)time(NULL) : (uint64_t)plat_file_mtime(path);
        StatsAch predecode[STATS_ACH_MAX];
        int npre = 0;
        plat_mutex_lock(&lock);
        int prev_end = end_notice;
        view = s;
        int changed = ach_update(!is_live, paused);
        const char *demo = cfg_get("TOTK_ACH_DEMO");
        if (!demo_sent && demo && *demo && strcmp(demo, "0") != 0 && frame_step_world_us() >= 3000000) {
            demo_sent = 1;
            int idx = -1;
            if (strcmp(demo, "1") != 0) {
                for (int k = 0; k < nachs; k++)
                    if (achs[k].id && !strcmp(achs[k].id, demo)) {
                        idx = k;
                        break;
                    }
            }
            if (idx < 0) idx = STORY_MASTER_SWORD < nachs ? STORY_MASTER_SWORD : 0;
            queue_notice_locked(idx);
            rt_log("stats: queued demo achievement toast (%s)", idx < nachs ? achs[idx].id : "none");
        }
        for (int k = prev_end; k < end_notice && npre < STATS_ACH_MAX; k++) {
            int idx = notices[k];
            if (idx >= 0 && idx < view.nach) predecode[npre++] = view.ach[idx];
        }
        plat_mutex_unlock(&lock);
        // Pre-decode toast icons off the present thread before publishing notice_pending.
        for (int k = 0; k < npre; k++) ach_icon_predecode(&predecode[k]);
        if (npre > 0) {
            plat_mutex_lock(&lock);
            publish_notices_locked();
            plat_mutex_unlock(&lock);
        }
        if (changed) ach_save(1);
        if (!is_live || s.kills != kills || s.items != items || s.weapons != weapons)
            rt_log("stats: %s%s: %u monsters defeated (%u of %u kinds), weapons %u/%u, armor %u/%u, sets %u/%u, "
                   "materials %u/%u, compendium %u/%u, meals %u/%u, elixirs %u/%u, roasted/frozen %u/%u, %u hearts, "
                   "%.1f stamina wheels, %.1f km travelled (%u deaths, %u fast travels), sages %u/5",
                   is_live ? "live" : path, paused ? " [paused: cheats]" : "", s.kills, s.kinds, s.kinds_max,
                   s.weapons, s.weapons_max, s.armor, s.armor_max, s.sets, s.sets_max, s.items, s.items_max,
                   s.compendium, s.compendium_max, s.meals, s.meals_max, s.elixirs, s.elixirs_max, s.simple,
                   s.simple_max, s.hearts, s.stamina_wheels, s.dist_m / 1000.0, s.deaths, s.warps,
                   s.story_prog[STORY_ALL_SAGES]);
    }
}

void stats_init(void) {
    static int32_t started;
    if (!cfg_bool("TOTK_ACHIEVEMENTS") || plat_xchg32(&started, 1)) return;
    const char *dir = rt_config()->profile;
    if (!dir || !*dir) return;
    char folder[1100];
    snprintf(folder, sizeof folder, "%s/achievements", dir);
    plat_file_mkdir_p(folder);
    snprintf(ach_path, sizeof ach_path, "%s/unlocked.txt", folder);
    snprintf(goals_path, sizeof goals_path, "%s/goals.ini", folder);
    plat_mutex_lock(&lock);
    achs_define();
    ach_load();
    ach_update(0, 0);
    plat_mutex_unlock(&lock);
    if (!plat_thread_spawn(stats_main, NULL, "stats", 0)) rt_log("stats: cannot start its thread");
}

void stats_view(StatsView *out) {
    plat_mutex_lock(&lock);
    *out = view;
    plat_mutex_unlock(&lock);
}

// --probe-stats: tests save parsing, footprint parsing, goals.ini, story flags, cheat pause and toast rules.
static int probe_fails;
#define PCHECK(c, what)                                                                                              \
    do {                                                                                                             \
        if (!(c)) {                                                                                                  \
            probe_fails++;                                                                                           \
            fprintf(stderr, "FAIL stats: %s\n", what);                                                               \
        }                                                                                                            \
    } while (0)

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}

static int probe_save(const char *path, const uint32_t (*pairs)[2], int n, uint32_t end, size_t size, uint8_t **keep) {
    uint8_t *d = calloc(1, size);
    if (!d) return 0;
    put32(d, 0x01020304u);
    put32(d + 4, 1);
    put32(d + 8, end);
    for (int i = 0; i < n && 0x28u + 8u * (unsigned)i <= size; i++)
        put32(d + 0x20 + 8 * i, pairs[i][0]), put32(d + 0x24 + 8 * i, pairs[i][1]);
    int ok = plat_file_write_atomic(path, d, size);
    if (keep) *keep = d;
    else free(d);
    return ok;
}

static uint32_t foot_point(int x, int y, int layer, int warp, int death) {
    uint32_t w = (uint32_t)(y < 0 ? -y : y) << 20 | (uint32_t)(x < 0 ? -x : x) << 6 | (uint32_t)layer << 3;
    if (y >= 0) w |= 1u << 19;
    if (x < 0) w |= 1u << 5;
    return w | (uint32_t)warp << 2 | (uint32_t)death << 1;
}

static int goals_are(const char *key, const uint32_t *want, int n) {
    for (int s = 0; s < nsets; s++) {
        if (strcmp(sets[s].key, key)) continue;
        for (int g = 0; g < GOALS_MAX; g++)
            if (sets[s].goals[g] != (g < n ? want[g] : 0)) return 0;
        return 1;
    }
    return 0;
}

static void goals_reload(void) {
    nsets = 0;
    sets_default();
    goals_read();
}

int probe_stats(void) {
    char dir[1024];
    if (!plat_exe_path(dir, sizeof dir)) return 1;
    char *cut = plat_last_sep(dir);
    if (!cut) return 1;
    strcpy(cut + 1, "stats-probe");
    plat_file_mkdir_p(dir);
    char save[1100], foot_path[1100];
    snprintf(save, sizeof save, "%s/progress.sav", dir);
    snprintf(foot_path, sizeof foot_path, "%s/footprint.sav", dir);

    uint32_t life = mm3("PlayerStatus.MaxLife"), kills = flagf("DefeatedEnemyNum.%s", "Enemy_Bokoblin_Junior"),
             got = flagf("IsGet.%s", "Weapon_Sword_001"), missing = flagf("IsGet.%s", "Weapon_Sword_999"),
             wind = mm3("Step_SageOfWind"), complete_h = mm3("Complete"),
             msword = mm3("IsGet.Weapon_Sword_070"), gclear = mm3("IsGameClear");
    const uint32_t pairs[6][2] = {{life, 40}, {kills, 7}, {got, 1}, {wind, complete_h}, {msword, 1}, {gclear, 1}};
    PCHECK(probe_save(save, pairs, 6, 0x50, 0x50, NULL) && load_save(save), "a whole save is read");
    PCHECK(flag(life) && flag(life)->v == 40, "a hash present gives its value");
    PCHECK(flag(kills) && flag(kills)->v == 7 && flag(got) && flag(got)->v == 1, "every pair of the table is read");
    PCHECK(!flag(missing), "a hash missing gives none");
    compute_story(&view);
    PCHECK(view.story_prog[STORY_SAGE_WIND] == 1 && view.story_prog[STORY_ALL_SAGES] == 1,
           "verified enum Complete sage flag is counted");
    PCHECK(view.story_prog[STORY_MASTER_SWORD] == 1 && view.story_prog[STORY_GAME_CLEAR] == 1,
           "Master Sword and IsGameClear alt flag are counted");
    PCHECK(probe_save(save, pairs, 3, 0x38, 0x34, NULL) && load_save(save),
           "a save whose table runs past the file's end is read");
    PCHECK(flag(life) && flag(kills) && !flag(got), "a table cut short keeps the pairs the file holds whole");
    PCHECK(probe_save(save, pairs, 1, 0x28, 0x20, NULL) && !load_save(save), "a file too short for one pair is no save");

    const uint32_t pts[] = {
        foot_point(0, 0, 1, 0, 0),
        foot_point(300, 0, 1, 0, 0),
        foot_point(300, -400, 1, 0, 0),
        foot_point(300, -400, 2, 0, 0),
        foot_point(300, -1000, 2, 0, 0),
        foot_point(300, -1100, 2, 1, 0),
        foot_point(-2000, 50, 2, 0, 0),
        foot_point(-2000, 100, 2, 0, 1),
        foot_point(-2050, 100, 2, 0, 0),
    };
    enum { NPTS = sizeof pts / sizeof *pts };
    const uint32_t foot_pairs[2][2] = {{149471811u, NPTS}, {636271612u, 356}};
    uint8_t *d = NULL;
    size_t size = 364 + 4 * NPTS;
    int wrote = probe_save(foot_path, foot_pairs, 2, 0x30, size, &d);
    if (wrote && d) {
        for (int i = 0; i < NPTS; i++) put32(d + 364 + 4 * i, pts[i]);
        wrote = plat_file_write_atomic(foot_path, d, size);
    }
    free(d);
    memset(&foot, 0, sizeof foot);
    foot_read(save);
    PCHECK(wrote && foot.valid && foot.points == NPTS, "footprint.sav is read next to progress.sav");
    PCHECK(foot.layer_m[1] == 700, "steps on one layer add up");
    PCHECK(foot.layer_m[2] == 150, "a layer change, a jump over 500 m, a warp and a death add no step");
    PCHECK(foot.layer_m[0] == 0 && foot.dist_m == 850, "the distance is the layers' sum");
    PCHECK(foot.warps == 1 && foot.deaths == 1, "warps and deaths are counted");

    static const uint32_t kills_default[] = {1, 100, 1000, 5000}, species_default[] = {25, 50, 75},
                          kills_edited[] = {30, 700};
    snprintf(goals_path, sizeof goals_path, "%s/goals.ini", dir);
    plat_file_delete(goals_path);
    goals_reload();
    PCHECK(plat_file_size(goals_path) > 0, "a missing goals.ini is written with the defaults");
    PCHECK(goals_are("monsters", kills_default, 4), "the defaults stand without a goals.ini");
    goals_reload();
    PCHECK(goals_are("monsters", kills_default, 4) && goals_are("species", species_default, 3),
           "the written defaults read back as the defaults");
    static const char edited[] = "monsters = 700, 30, 30\nspecies = many\nweapons =\nnot_a_statistic = 5\n";
    plat_file_write_atomic(goals_path, edited, sizeof edited - 1);
    goals_reload();
    PCHECK(goals_are("monsters", kills_edited, 2), "a line's goals are read, sorted, each once");
    PCHECK(goals_are("species", species_default, 3), "a line that is not understood keeps its default");
    PCHECK(goals_are("weapons", NULL, 0), "an empty line turns its set off");

    // Unlock rule, cheat pause and quiet initial load -> live toast queue
    uint8_t count = 0;
    int due = 0;
    for (int i = 1; i < LIVE_CONFIRM; i++) due |= unlock_due(100, 100, 0, &count);
    PCHECK(!due, "a live value at the goal does not unlock before LIVE_CONFIRM reads");
    PCHECK(unlock_due(120, 100, 0, &count), "a live value at the goal unlocks on its LIVE_CONFIRM-th read in a row");
    count = 0;
    for (int i = 1; i < LIVE_CONFIRM; i++) unlock_due(100, 100, 0, &count);
    unlock_due(99, 100, 0, &count);
    due = 0;
    for (int i = 1; i < LIVE_CONFIRM; i++) due |= unlock_due(100, 100, 0, &count);
    PCHECK(!due, "a read below the goal starts the count again");
    streak[0] = LIVE_CONFIRM - 1;
    streaks_reset();
    PCHECK(!unlock_due(100, 100, 0, &streak[0]), "a read that is not live starts the count again");
    count = 0;
    PCHECK(unlock_due(100, 100, 1, &count), "a value from the save unlocks at once");
    PCHECK(!unlock_due(99, 100, 1, &count), "a save's value below the goal does not unlock");

    memset(unlocked, 0, sizeof unlocked);
    memset(streak, 0, sizeof streak);
    memset(seen_below, 0, sizeof seen_below);
    next_notice = end_notice = 0;
    __atomic_store_n(&notice_pending, 0, __ATOMIC_RELEASE);
    memset(&view, 0, sizeof view);
    StatsView notice;
    nachs = 4;
    for (int i = 0; i < nachs; i++) achs[i] = (Ach){"probe", STATS_HEARTS, -1, (uint32_t)i + 1, 0};
    view.valid = 1;
    view.hearts = 1;
    ach_update(1, 0);
    view.live = 1;
    view.hearts = 2;
    for (int i = 0; i < LIVE_CONFIRM; i++) ach_update(0, 0);
    PCHECK(unlocked[0] && unlocked[1] && stats_take_notice(&notice) < 0, "initial unlocks stay quiet");
    view.hearts = 4;
    for (int i = 0; i < LIVE_CONFIRM; i++) ach_update(0, 1);
    PCHECK(!unlocked[2] && !unlocked[3] && stats_take_notice(&notice) < 0, "active cheats pause unlocks");
    for (int i = 1; i < LIVE_CONFIRM; i++) ach_update(0, 0);
    PCHECK(stats_take_notice(&notice) < 0, "unconfirmed progress stays quiet");
    ach_update(0, 0);
    publish_notices_locked();
    PCHECK(stats_take_notice(&notice) == 2 && notice.ach[2].unlocked, "first new goal");
    PCHECK(stats_take_notice(&notice) == 3 && notice.ach[3].target == 4, "second new goal");
    ach_update(1, 0);
    publish_notices_locked();
    PCHECK(stats_take_notice(&notice) < 0, "saving again does not repeat a notice");

    // Prologue gate (#2183): temporary 30 hearts / 3 stamina wheels must not unlock before Dm_OP_0015 / Purah Pad.
    uint32_t op15 = mm3("HavePlayedEvent.Dm_OP_0015"), pad_h = mm3("IsGet.Obj_DRStone_Get"),
             stam_h = mm3("PlayerStatus.MaxStamina");
    const uint32_t pro_pairs[4][2] = {{life, 120}, {stam_h, 0x453b8000u}, {op15, 0}, {pad_h, 0}};
    PCHECK(probe_save(save, pro_pairs, 4, 0x40, 0x40, NULL) && load_save(save), "prologue save is read");
    memset(unlocked, 0, sizeof unlocked);
    memset(streak, 0, sizeof streak);
    memset(&view, 0, sizeof view);
    nachs = 2;
    achs[0] = (Ach){"hearts_10", STATS_HEARTS, -1, 10, 0};
    achs[1] = (Ach){"stamina_2", STATS_STAMINA, -1, 2, 0};
    compute(&view);
    view.valid = 1;
    ach_update(1, 0);
    PCHECK(view.hearts == 0 && view.stamina_wheels == 0.0f, "prologue hides temporary hearts and stamina");
    PCHECK(!unlocked[0] && !unlocked[1], "prologue does not unlock heart or stamina achievements");
    const uint32_t post_pairs[4][2] = {{life, 40}, {stam_h, 0x44fa0000u}, {op15, 1}, {pad_h, 0}};
    PCHECK(probe_save(save, post_pairs, 4, 0x40, 0x40, NULL) && load_save(save), "post-prologue save is read");
    compute(&view);
    ach_update(1, 0);
    PCHECK(view.hearts == 10 && view.stamina_wheels == 2.0f, "post-prologue reports real hearts and stamina");
    PCHECK(unlocked[0] && unlocked[1], "post-prologue unlocks heart and stamina achievements");

    plat_file_delete(save);
    plat_file_delete(foot_path);
    plat_file_delete(goals_path);
    free(flags);
    flags = NULL, nflags = 0, nsets = 0, goals_path[0] = 0;
    fprintf(stderr, "stats: %s (%d failures)\n", probe_fails ? "FAILED" : "ok", probe_fails);
    return probe_fails ? 1 : 0;
}
