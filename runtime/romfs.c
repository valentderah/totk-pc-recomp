// Adapted from MacNativeGames games/totk/runtime/romfs.c @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors).
// Read-only game RomFS backed by the player's extracted image.
//
// Input: <romfs>/romfs.bin (rt_config()->romfs), whose six IVFC levels and SHA-256 tools/extract.py verified, and
// romfs-index.bin next to totk.exe (TOTK_ROMFS_INDEX overrides), which tools/romfs_index.py wrote together with
// romfs_config.h. fs_init checks the index's SHA-256 and layout and the image size. The full 17 GB hash runs only with
// TOTK_ROMFS_VERIFY=full; a proof file (.romfs-verified-v1 next to the index, or in TOTK_ROMFS_PROOF_DIR) keyed by
// the file's volume, file id, size and times skips it on later starts, TOTK_ROMFS_VERIFY=force ignores the proof.
//
// Reads are positional (platform.h plat_file_pread), so threads read the image in parallel without a file-pointer
// lock. TOTK_ROMFS_MMAP=1 maps the image instead.
//
// Overlays: files listed in a directory's manifest.tsv are served in place of the originals. Each line names a RomFS
// path, the overlay's size and SHA-256 and the original's SHA-256 ("-" adds a file the RomFS lacks; it is numbered
// after the RomFS's own files, file_count + k in path order). The directories, in this order: TOTK_ROMFS_PATCHES and
// TOTK_ROMFS_MODS; unset or "0" = none. A missing path, a size or hash mismatch or a changed original stops the start.
// An overlay file is opened when the game opens it; its identity (volume, file id, size, last write) is kept from the
// start check, and an open that finds another file there stops the game.
//
// Player mods (mods.c): the files under each enabled mod's RomFS root are overlays too, checked by identity only (no
// hash, no manifest). A path several overlays give is served by one: a player mod higher in the order beats a lower
// one, any player mod beats the TOTK_ROMFS_MODS manifest, which beats romfs-patches (overlay_contest). A mod path that
// matches a RomFS path only without case is served under the RomFS spelling.
//
// The resource size table: with a player mod enabled, the game's table is rebuilt at start with the tables the mods
// ship merged in and the entries of the mods' files raised to what they need (restbl_overlay), the members of their
// packs too (restbl_packs), and served from <profile>/mods/ in place of the game's or a mod's table. TOTK_RESTBL_CACHE=1
// serves the table of the last start instead when every input of the build is the same (restbl_cache_key).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "loadwin.h"
#include "mods.h"
#include "prompts_live.h"
#include "romfs_config.h"
#include "romfs_path.h"
#include "audio_cat.h"
#include "platform/platform.h"
#include "restbl.h"
#include "sha256.h"
#include "travel.h"
#include "travel_prefetch.h"

#include <zstd.h>

#define NH 65536                     // RomFS handle slots
#define READ_CHUNK (64u << 20)       // largest single read
#define HASH_CHUNK (8u << 20)
#define ADDED UINT64_MAX             // an added overlay file's index until overlay_init numbers it

typedef struct { uint64_t offset, size; uint32_t name, len; } Entry;
_Static_assert(sizeof(Entry) == 24, "index entry layout");

typedef struct { uint32_t volume, pad; uint64_t file_id, size, write_time, create_time; } Identity;   // no padding
// prio: which overlay serves a path two of them give (the higher); romfs-patches 0, the TOTK_ROMFS_MODS manifest 1, a
// player mod 2 + its distance from the bottom of the order. mod: its index in mods_at + 1, 0 for any other overlay.
typedef struct { uint64_t index, size; char *path, *name; Identity id; int prio, mod; } Overlay;

static uint8_t *index_bytes;
static size_t index_size;
static uint64_t file_count, strings_offset;
static PlatFile *image;
static const uint8_t *image_map;
#ifdef _WIN32
// Windows resource prefetch is a general 1.4.3 optimization. It is initialized
// independently from travel_enabled, which is reserved for the experimental
// travel animation and event overlay.
static int travel_prefetch_enabled;
#endif
static char image_file[2048];
static char index_dir[2048];         // the directory of romfs-index.bin: the proof file's default place
// The RomFS mount names, under lock: [0] is the first MountRom (the game's), which stays mounted; "" is a free slot.
static char mount_names[ROMFS_MOUNTS][32];
static PlatMutex lock = PLAT_MUTEX_INIT;
static uint64_t handles[NH];         // file index + 1; 0 is free
static uint32_t handle_ovl[NH];      // overlay slot + 1 of an open handle, 0 = original
static PlatFile *handle_file[NH];    // the handle's open overlay file, when handle_ovl is set
static uint8_t handle_audio_cat[NH];  // the open file's sound category (audio_cat.c), AUDIO_CAT_UNKNOWN when not audio
static Overlay *overlays;            // sorted by RomFS index after overlay_init
static size_t noverlay, overlay_cap;
static char **added;                 // RomFS paths of the added files, sorted; added[k] is index file_count + k
static size_t nadded;
static int patches_loaded;           // a romfs-patches manifest gave a file (romfs_patches_loaded)

static void need(int c, const char *m) {
    if (!c) rt_fatal("RomFS: %s", m);
}

static Entry entry(uint64_t i) {
    Entry e;
    memcpy(&e, index_bytes + 24 + i * 24, 24);
    return e;
}
static const char *entry_name(Entry e) { return (const char *)index_bytes + strings_offset + e.name; }

static double now_s(void) { return (double)plat_now_ns() / 1e9; }

// ---- positional reads
// Bytes read at off (0 at or past the end of the file), -1 on an I/O error.
static int64_t read_at(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    mem_thaw((uintptr_t)buf, n);   // the kernel's write would fail on a frozen page instead of faulting
    int64_t got = plat_file_pread(f, buf, n, off);
    if (got == -2)   // a read-only page in the buffer: a frozen region missed its thaw
        rt_log("RomFS: read of %u bytes into %p refused: the buffer is not writable", n, buf);
    return got < 0 ? -1 : got;
}

static PlatFile *open_read(const char *path) { return plat_file_open(path); }

static Identity identity_of(PlatFile *f) {
    PlatFileId i;
    need(plat_file_id(f, &i), "file information");
    return (Identity){(uint32_t)i.volume, 0, i.file_id, i.size, i.write_time, i.create_time};
}

// ---- SHA-256 over a file range, streaming
static void hex32(const uint8_t d[32], char out[65]) {
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static void sha_range(PlatFile *f, uint64_t offset, uint64_t size, char hex[65], int progress) {
    Sha256 h;
    sha256_init(&h);
    uint8_t *buf = malloc(HASH_CHUNK);
    need(buf != NULL, "hash buffer");
    double t0 = now_s();
    for (uint64_t done = 0; done < size;) {
        uint32_t want = size - done > HASH_CHUNK ? HASH_CHUNK : (uint32_t)(size - done);
        int64_t n = read_at(f, buf, want, offset + done);
        need(n > 0, "read of hash input");
        sha256_update(&h, buf, (size_t)n);
        done += (uint64_t)n;
        if (progress && (done % (2ull << 30) < (uint64_t)n || done == size))
            rt_log("RomFS: hashed %.1f of %.1f GiB (%.0f MiB/s)", done / 1073741824.0, size / 1073741824.0,
                   done / 1048576.0 / (now_s() - t0 + 1e-9));
    }
    uint8_t d[32];
    sha256_final(&h, d);
    free(buf);
    hex32(d, hex);
}

// ---- full image verification with a proof file
typedef struct { char magic[16], sha256[65]; uint8_t pad[7]; Identity id; } RomfsProof;

static void verify_image(const char *dir) {
    const char *mode = cfg_get("TOTK_ROMFS_VERIFY");
    if (!mode || (strcmp(mode, "full") && strcmp(mode, "force"))) return;
    const char *pdir = cfg_get("TOTK_ROMFS_PROOF_DIR");
    if (pdir && *pdir) dir = pdir;
    RomfsProof want = {0}, saved;
    memcpy(want.magic, "TOTKRFS-PROOF-1", 16);
    memcpy(want.sha256, ROMFS_IMAGE_SHA256, sizeof ROMFS_IMAGE_SHA256 < 65 ? sizeof ROMFS_IMAGE_SHA256 : 65);
    want.id = identity_of(image);
    char path[2100];
    need(snprintf(path, sizeof path, "%s/.romfs-verified-v1", dir) < (int)sizeof path, "proof path");
    if (strcmp(mode, "force")) {
        PlatFile *p = open_read(path);
        if (p) {
            int ok = plat_file_pread(p, &saved, sizeof saved, 0) == sizeof saved;
            plat_file_close(p);
            if (ok && !memcmp(&saved, &want, sizeof want)) {
                rt_log("RomFS unchanged since its full SHA-256 check (%s)", path);
                return;
            }
        }
    }
    rt_log("RomFS: verifying the SHA-256 of %s (%llu bytes)", image_file, (unsigned long long)want.id.size);
    char hex[65];
    sha_range(image, 0, want.id.size, hex, 1);
    if (strcmp(hex, ROMFS_IMAGE_SHA256))
        rt_fatal("RomFS image %s has SHA-256 %s, the extraction recorded %s (extract it again)", image_file, hex,
                 ROMFS_IMAGE_SHA256);
    Identity after = identity_of(image);
    need(!memcmp(&after, &want.id, sizeof after), "image changed during verification");
    plat_file_write_atomic(path, &want, sizeof want);
    rt_log("RomFS: image SHA-256 ok");
}

// ---- index lookup
static uint64_t lower(const char *name) {
    uint64_t lo = 0, hi = file_count;
    while (lo < hi) {
        uint64_t m = lo + (hi - lo) / 2;
        if (strcmp(entry_name(entry(m)), name) < 0) lo = m + 1;
        else hi = m;
    }
    return lo;
}

static size_t added_lower(const char *p) {
    size_t lo = 0, hi = nadded;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (strcmp(added[m], p) < 0) lo = m + 1;
        else hi = m;
    }
    return lo;
}

// The index of RomFS path p (an added file: file_count + k), or UINT64_MAX.
static uint64_t file_index(const char *p) {
    uint64_t i = lower(p);
    if (i < file_count && !strcmp(p, entry_name(entry(i)))) return i;
    size_t k = added_lower(p);
    return k < nadded && !strcmp(added[k], p) ? file_count + k : UINT64_MAX;
}

// 1 when a RomFS file or an added one lies under folder (a path ending in '/').
static int folder_exists(const char *folder) {
    size_t n = strlen(folder);
    uint64_t i = lower(folder);
    if (i < file_count && !strncmp(entry_name(entry(i)), folder, n)) return 1;
    size_t k = added_lower(folder);
    return k < nadded && !strncmp(added[k], folder, n);
}

// The overlay slot + 1 that replaces RomFS file i, or 0.
static uint32_t overlay_slot(uint64_t i) {
    size_t lo = 0, hi = noverlay;
    while (lo < hi) {
        size_t m = lo + (hi - lo) / 2;
        if (overlays[m].index < i) lo = m + 1;
        else hi = m;
    }
    return lo < noverlay && overlays[lo].index == i ? (uint32_t)(lo + 1) : 0;
}

#ifdef _WIN32
uint64_t romfs_travel_lower(const char *prefix) { return lower(prefix); }

int romfs_travel_range(uint64_t index, uint64_t *offset, uint64_t *size) {
    return index < file_count && !overlay_slot(index) && romfs_entry(index, offset, size);
}
#endif

// ---- overlays
// Loads and checks one overlay folder. A failed check stops the game, except with optional set (the Xbox prompts
// folder): the folder is dropped, the reason logged, and 0 returned. Returns 1 when the folder is loaded or has no
// manifest. prio: the Overlay field (0 for the port's own folders, 1 for the TOTK_ROMFS_MODS manifest).
static int overlay_load(const char *dir, int optional, int prio) {
#define BAD(...) do { if (!optional) rt_fatal(__VA_ARGS__); rt_log(__VA_ARGS__); goto bad; } while (0)
    char path[2100];
    need(snprintf(path, sizeof path, "%s/manifest.tsv", dir) < (int)sizeof path, "overlay path");
    FILE *m = fopen(path, "rb");
    if (!m) {
        rt_log("RomFS overlay: none (%s)", path);
        return 1;
    }
    char line[8192];
    size_t first = noverlay;
    uint64_t hashed = 0;
    double t0 = now_s();
    while (fgets(line, sizeof line, m)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char name[4096], sha[65], orig[65], hex[65], setting[64] = {0};
        unsigned long long size = 0;
        need(sscanf(line, "%4095[^\t]\t%llu\t%64[0-9a-f]\t%64[0-9a-f-]\t%63s", name, &size, sha, orig, setting) >= 4 &&
             strlen(sha) == 64 && (strlen(orig) == 64 || !strcmp(orig, "-")), "overlay manifest line");
        need(romfs_path_valid_relative(name), "overlay path");
        // Only the port's own patch rows carry settings. Player overlays keep their normal precedence.
        if (prio == 0 && !strcmp(setting, "ai_turn_fix") && !cfg_bool("TOTK_AI_TURN_FIX")) continue;
        uint64_t i = lower(name);
        int known = i < file_count && !strcmp(entry_name(entry(i)), name), add = !strcmp(orig, "-");
        if (!known && !add)
            BAD("RomFS overlay: %s/manifest.tsv names %s, which the RomFS lacks; a new file has \"-\" as its "
                "original's SHA-256", dir, name);
        if (known && add)
            BAD("RomFS overlay: %s/manifest.tsv adds %s, which the RomFS already has; give its original's SHA-256",
                dir, name);
        Entry e = {0};
        if (known) {
            e = entry(i);
            sha_range(image, e.offset, e.size, hex, 0);
            if (strcmp(hex, orig)) BAD("RomFS overlay: the original of %s has SHA-256 %s, %s/manifest.tsv says %s",
                                       name, hex, dir, orig);
        } else {
            i = ADDED;
        }
        char file[8200];
        need(snprintf(file, sizeof file, "%s/%s", dir, name) < (int)sizeof file, "overlay file path");
        PlatFile *f = open_read(file);
        if (!f) BAD("RomFS overlay: %s missing", file);
        Identity id = identity_of(f);
        if (id.size != size) {
            plat_file_close(f);
            BAD("RomFS overlay: %s has %llu bytes, its manifest says %llu", file, (unsigned long long)id.size, size);
        }
        sha_range(f, 0, size, hex, 0);
        plat_file_close(f);
        if (strcmp(hex, sha)) BAD("RomFS overlay: %s has SHA-256 %s, its manifest says %s", file, hex, sha);
        hashed += e.size + size;
        if (noverlay == overlay_cap) {
            overlay_cap = overlay_cap ? overlay_cap * 2 : 16;
            overlays = realloc(overlays, overlay_cap * sizeof *overlays);
            need(overlays != NULL, "overlay table");
        }
        char *copy = strdup(file), *rel = strdup(name);
        need(copy && rel, "overlay path copy");
        overlays[noverlay++] = (Overlay){i, size, copy, rel, id, prio, 0};
        if (!prio) patches_loaded = 1;
        if (noverlay - first <= 16)
            rt_log("RomFS overlay: %s (%llu bytes) %s", name, size, add ? "is added" : "replaces the original");
    }
    fclose(m);
    if (noverlay - first > 16) rt_log("RomFS overlay: %zu files from %s (%zu not listed)", noverlay - first, dir,
                                      noverlay - first - 16);
    if (noverlay > first) rt_log("RomFS overlay: %s checked, %zu files, %.1f MiB hashed in %.2f s", dir,
                                 noverlay - first, hashed / 1048576.0, now_s() - t0);
    return 1;
bad:
    fclose(m);
    for (size_t k = first; k < noverlay; k++) {
        free((void *)overlays[k].path);
        free((void *)overlays[k].name);
    }
    noverlay = first;
    return 0;
#undef BAD
}

// ---- player mods (mods.c): every file under an enabled mod's RomFS root, by identity (no hash: a texture pack is
// gigabytes and the player changes it at will; romfs_open still stops on a file that changed after the start)
static uint32_t *folded;   // RomFS indices sorted by name ignoring ASCII case; built on the first mod path that misses

static int folded_order(const void *a, const void *b) {
    return strcasecmp(entry_name(entry(*(const uint32_t *)a)), entry_name(entry(*(const uint32_t *)b)));
}

// The RomFS index of name, or of the RomFS path equal to it but for case (a mod made on Windows, where an emulator's
// folder lookup ignores case); UINT64_MAX for a path the RomFS lacks.
static uint64_t index_any_case(const char *name) {
    uint64_t i = lower(name);
    if (i < file_count && !strcmp(entry_name(entry(i)), name)) return i;
    if (!folded) {
        folded = malloc(file_count * sizeof *folded);
        need(folded != NULL, "case-folded index");
        for (uint64_t k = 0; k < file_count; k++) folded[k] = (uint32_t)k;
        qsort(folded, file_count, sizeof *folded, folded_order);
    }
    uint64_t lo = 0, hi = file_count;
    while (lo < hi) {
        uint64_t m = lo + (hi - lo) / 2;
        if (strcasecmp(entry_name(entry(folded[m])), name) < 0) lo = m + 1;
        else hi = m;
    }
    return lo < file_count && !strcasecmp(entry_name(entry(folded[lo])), name) ? folded[lo] : UINT64_MAX;
}

static void overlay_push(Overlay o) {
    if (noverlay == overlay_cap) {
        overlay_cap = overlay_cap ? overlay_cap * 2 : 16;
        overlays = realloc(overlays, overlay_cap * sizeof *overlays);
        need(overlays != NULL, "overlay table");
    }
    overlays[noverlay++] = o;
}

// 1 when path names a file of one game version only (Product.<n> in a name: the resource size table, the actor
// database and other version-bound files); the RomFS lacking it means it is another version's, or a name this version
// still asks for (mod_walk_cb).
static int other_version(const char *path) {
    for (const char *p = strstr(path, ".Product."); p; p = strstr(p + 1, ".Product.")) {
        const char *d = p + strlen(".Product.");
        if (*d >= '0' && *d <= '9') return 1;
    }
    return 0;
}

// ---- the resource size table's inputs: the tables the overlays carry, before overlay_contest keeps one of them
static char restbl_rel[256];   // the RomFS path of the game's table, "" when it has none
typedef struct {
    char *file;
    int mod, other;   // mod: ModInfo index + 1, 0 for the port's folders; other: made for another game version
} Shipped;
static Shipped *shipped;
static size_t nshipped;

static int ends_with(const char *s, const char *tail) {
    size_t n = strlen(s), k = strlen(tail);
    return n >= k && !strcmp(s + n - k, tail);
}

// 1 when rel is a resource size table of any game version.
static int is_restbl(const char *rel) {
    return !strncmp(rel, "System/Resource/ResourceSizeTable.", 34) && ends_with(rel, ".rsizetable.zs");
}

static void shipped_add(const char *file, int mod, int other) {
    Shipped *grown = realloc(shipped, (nshipped + 1) * sizeof *shipped);
    char *copy = strdup(file);
    need(grown && copy, "resource size table list");
    shipped = grown;
    shipped[nshipped++] = (Shipped){copy, mod, other};
}

// The game's table: the one System/Resource/ResourceSizeTable.*.rsizetable.zs of the RomFS.
static void restbl_find(void) {
    for (uint64_t i = lower("System/Resource/ResourceSizeTable."); i < file_count; i++) {
        const char *n = entry_name(entry(i));
        if (strncmp(n, "System/Resource/ResourceSizeTable.", 34)) break;
        if (is_restbl(n) && strlen(n) < sizeof restbl_rel) {
            snprintf(restbl_rel, sizeof restbl_rel, "%s", n);
            return;
        }
    }
}

// The tables the overlays carry for this game version, every one of them (overlay_contest keeps one).
static void restbl_collect(void) {
    for (size_t k = 0; k < noverlay; k++)
        if (restbl_rel[0] && !strcmp(overlays[k].name, restbl_rel)) shipped_add(overlays[k].path, overlays[k].mod, 0);
}

typedef struct { int k, prio; const char *dir, *rel; } ModWalk;

static void mod_walk(int k, int prio, const char *dir, const char *rel);

// One entry of a mod's RomFS folder (mod_walk).
static int mod_walk_cb(const char *leaf, int kind, uint64_t size, void *ctx) {
    (void)size;
    const ModWalk *w = ctx;
    ModInfo *m = mods_at(w->k);
    char file[4200], path[4200];
    if (snprintf(file, sizeof file, "%s/%s", w->dir, leaf) >= (int)sizeof file ||
        snprintf(path, sizeof path, "%s%s%s", w->rel, *w->rel ? "/" : "", leaf) >= (int)sizeof path) {
        rt_log("mods: %s: path too long under %s; left out", m->name, w->dir);
        return 1;
    }
    if (kind == PLAT_FS_DIR) {
        mod_walk(w->k, w->prio, file, path);
        return 1;
    }
    if (kind != PLAT_FS_FILE) return 1;
    if (!romfs_path_valid_relative(path)) {
        rt_log("mods: %s: %s is not a RomFS path; left out", m->name, path);
        return 1;
    }
    uint64_t i = index_any_case(path);
    if (i == UINT64_MAX && other_version(path)) {
        m->other_version++;
        // Another version's resource size table is no file this game opens; its entries for this mod's files still
        // apply.
        if (is_restbl(path)) {
            shipped_add(file, w->k + 1, 1);
            return 1;
        }
        // Any other file is served under its own name below, as an added file, the way LayeredFS shows a console every
        // file of a mod: the game does ask for names its RomFS lacks. Measured on 1.4.3 with mods on (trace = fs): it
        // opened Sound/Resource/Pack_MasterSword.Product.110.bars.zs, where its RomFS holds Product.140 and the
        // unversioned file only. A sound mod that ships its pack under all those names stayed silent while this file
        // was left out.
    }
    PlatFile *f = open_read(file);
    if (!f) {
        rt_log("mods: %s: cannot open %s; left out", m->name, file);
        return 1;
    }
    Identity id = identity_of(f);
    plat_file_close(f);
    char *copy = strdup(file), *rp = strdup(i == UINT64_MAX ? path : entry_name(entry(i)));
    need(copy && rp, "overlay path copy");
    overlay_push((Overlay){i == UINT64_MAX ? ADDED : i, id.size, copy, rp, id, w->prio, w->k + 1});
    return 1;
}

// The files under dir (a mod's RomFS root; rel: the RomFS path of dir, "" at the root) as overlays of mod k.
static void mod_walk(int k, int prio, const char *dir, const char *rel) {
    ModWalk w = {k, prio, dir, rel};
    plat_fs_list(dir, mod_walk_cb, &w);
}

// What overlays compete on: the RomFS index, an added file's path; the higher prio first.
static int contest_order(const void *a, const void *b) {
    const Overlay *x = a, *y = b;
    if (x->index != y->index) return (x->index > y->index) - (x->index < y->index);
    int c = x->index == ADDED ? strcmp(x->name, y->name) : 0;
    return c ? c : y->prio - x->prio;
}

static const char *owner_name(const Overlay *o) {
    return o->mod ? mods_at(o->mod - 1)->name : o->prio ? "romfs_mods" : "the port's patches";
}

// One overlay per path: the highest prio serves it; the others are dropped and counted on their mod, and a file one
// mod takes from another goes into the conflict table (mods_conflict).
static void overlay_contest(void) {
    if (!noverlay) return;
    qsort(overlays, noverlay, sizeof *overlays, contest_order);
    size_t kept = 0;
    for (size_t k = 0; k < noverlay; k++) {
        Overlay *o = &overlays[k], *w = kept ? &overlays[kept - 1] : NULL;
        if (w && w->index == o->index && (o->index != ADDED || !strcmp(w->name, o->name))) {
            if (o->mod) {
                ModInfo *m = mods_at(o->mod - 1);
                m->overridden++;
                if (w->mod) mods_conflict(mods_at(w->mod - 1)->id, m->id, MOD_PART_FILES, 1);
            } else if (w->mod) {
                rt_log("RomFS overlay: %s from mod %s replaces the one of %s", o->name, owner_name(w), owner_name(o));
            }
            free(o->path);
            free(o->name);
            continue;
        }
        if (o->mod) {
            if (o->index == ADDED) mods_at(o->mod - 1)->added++;
            else mods_at(o->mod - 1)->replaced++;
        }
        overlays[kept++] = *o;
    }
    noverlay = kept;
}

static void mods_overlay_init(void) {
    mods_scan();
    int n = mods_count();
    for (int k = 0; k < n; k++) {
        const ModInfo *m = mods_at(k);
        // a mod with ExeFS patches waits for the rebuild that applies them: half of a mod is worse than none
        if (m->enabled && (m->kind & MOD_ROMFS) && m->problem == MOD_OK) mod_walk(k, 2 + (n - k), m->romfs, "");
    }
}

static void mods_overlay_log(void) {
    for (int k = 0; k < mods_count(); k++) {
        const ModInfo *m = mods_at(k);
        if (!m->enabled || !(m->kind & MOD_ROMFS) || m->problem != MOD_OK) continue;
        rt_log("mods: %s: %u files served (%u replaced, %u added), %u overridden, %u for another game version",
               m->name, m->replaced + m->added, m->replaced, m->added, m->overridden, m->other_version);
    }
    mods_conflicts_log(MOD_PART_FILES);
}

static int overlay_order(const void *a, const void *b) {
    uint64_t x = ((const Overlay *)a)->index, y = ((const Overlay *)b)->index;
    return (x > y) - (x < y);
}

static int added_order(const void *a, const void *b) {
    return strcmp((*(Overlay *const *)a)->name, (*(Overlay *const *)b)->name);
}

// Number the added files in path order after the RomFS's own (file_count + k); overlay_contest left one per path.
static void added_init(void) {
    Overlay **list = NULL;
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].index == ADDED) {
            list = realloc(list, (nadded + 1) * sizeof *list);
            need(list != NULL, "added files");
            list[nadded++] = &overlays[k];
        }
    if (!nadded) return;
    qsort(list, nadded, sizeof *list, added_order);
    added = malloc(nadded * sizeof *added);
    need(added != NULL, "added files");
    for (size_t k = 0; k < nadded; k++) {
        list[k]->index = file_count + k;
        added[k] = list[k]->name;
    }
    free(list);
    rt_log("RomFS overlay: %zu files added to the RomFS", nadded);
}

// RomFS file `rel` as the image holds it, whatever overlays replace it. malloc'd; NULL when it is missing, unreadable
// or 16 MiB or more (logged with `keeps`, what the game does without it).
static void *read_original(const char *rel, size_t *n, const char *keeps) {
    uint64_t i = lower(rel);
    if (i >= file_count || strcmp(entry_name(entry(i)), rel)) return NULL;
    uint64_t size = entry(i).size;
    void *in = size && size < (16u << 20) ? malloc((size_t)size) : NULL;
    if (!in || read_at(image, in, (uint32_t)size, entry(i).offset) != (int64_t)size) {
        free(in);
        rt_log("RomFS: cannot read %s; %s", rel, keeps);
        return NULL;
    }
    *n = (size_t)size;
    return in;
}

// RomFS file `rel` as the game would read it: from an overlay that replaces it (*base), else from the image. malloc'd;
// NULL when it is missing, unreadable or 16 MiB or more (logged with `keeps`, what the game does without it).
static void *read_served(const char *rel, Overlay **base, size_t *n, const char *keeps) {
    uint64_t i = lower(rel);
    *base = NULL;
    if (i >= file_count || strcmp(entry_name(entry(i)), rel)) {
        rt_log("RomFS: %s missing; %s", rel, keeps);
        return NULL;
    }
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].index == i) *base = &overlays[k];
    PlatFile *f = *base ? open_read((*base)->path) : image;
    uint64_t off = *base ? 0 : entry(i).offset, size = *base ? (*base)->size : entry(i).size;
    void *in = size && size < (16u << 20) && f ? malloc((size_t)size) : NULL;
    int ok = in && read_at(f, in, (uint32_t)size, off) == (int64_t)size;
    if (*base && f) plat_file_close(f);
    if (!ok) {
        free(in);
        rt_log("RomFS: cannot read %s; %s", rel, keeps);
        return NULL;
    }
    *n = (size_t)size;
    return in;
}

// Serves out[0..out_n) (malloc'd, freed here) in place of RomFS file `rel` and of an overlay that replaces it (base):
// written to <profile>/<sub>/<file name of rel>. `what` names the change in the log. 0 when it cannot be written.
static int serve_generated(const char *rel, Overlay *base, void *out, size_t out_n, const char *sub, const char *what,
                           const char *keeps) {
    char dir[2100], file[2200];
    const char *leaf = strrchr(rel, '/') ? strrchr(rel, '/') + 1 : rel;
    need(snprintf(dir, sizeof dir, "%s/%s", rt_config()->profile, sub) < (int)sizeof dir, "generated overlay path");
    need(snprintf(file, sizeof file, "%s/%s", dir, leaf) < (int)sizeof file, "generated overlay path");
    plat_file_mkdir_p(dir);
    int ok = plat_file_write(file, out, out_n);
    free(out);
    PlatFile *r = ok ? open_read(file) : NULL;
    if (!r) {
        rt_log("RomFS: cannot write %s; %s", file, keeps);
        return 0;
    }
    Identity id = identity_of(r);
    plat_file_close(r);
    char *copy = strdup(file);
    need(copy != NULL, "overlay path copy");
    if (base) {
        free(base->path);
        base->path = copy;
        base->size = out_n;
        base->id = id;
    } else {
        if (noverlay == overlay_cap) {
            overlay_cap = overlay_cap ? overlay_cap * 2 : 16;
            overlays = realloc(overlays, overlay_cap * sizeof *overlays);
            need(overlays != NULL, "overlay table");
        }
        char *name = strdup(rel);
        need(name != NULL, "overlay path copy");
        overlays[noverlay++] = (Overlay){lower(rel), out_n, copy, name, id};
    }
    rt_log("RomFS overlay: %s (%zu bytes, %s) replaces %s", file, out_n, what, base ? "the mod's file" : "the original");
    return 1;
}

// ---- the resource size table (restbl.c)

// The decompressed size of a file's bytes as the game unpacks them: the content size its zstd frame records (.zs;
// the game's files and zstd's own tools write it), four times the bytes for a frame without one, else its size.
static uint64_t content_size(PlatFile *f, uint64_t off, uint64_t size, const char *rel) {
    if (!ends_with(rel, ".zs") || !f) return size;
    uint8_t head[18];
    uint32_t n = size < sizeof head ? (uint32_t)size : (uint32_t)sizeof head;
    if (read_at(f, head, n, off) != n) return size;
    unsigned long long c = ZSTD_getFrameContentSize(head, n);
    return c == ZSTD_CONTENTSIZE_ERROR ? size : c == ZSTD_CONTENTSIZE_UNKNOWN ? size * 4 : c;
}

// A table from its zstd bytes; NULL when they are not one.
static Restbl *restbl_unpack(const void *z, size_t n) {
    unsigned long long raw = ZSTD_getFrameContentSize(z, n);
    if (raw == ZSTD_CONTENTSIZE_UNKNOWN || raw == ZSTD_CONTENTSIZE_ERROR || raw > (64u << 20)) return NULL;
    uint8_t *d = malloc((size_t)raw ? (size_t)raw : 1);
    size_t got = d ? ZSTD_decompress(d, (size_t)raw, z, n) : 0;
    Restbl *t = d && !ZSTD_isError(got) && got == raw ? restbl_parse(d, (size_t)raw) : NULL;
    free(d);
    return t;
}

// ---- the members of the mods' packs (restbl_pack_raise). The game loads each member of a pack (Pack/**/*.pack.zs, a
// SARC archive compressed with a dictionary of Pack/ZsDic.pack.zs) as a resource of its own, in a heap sized by the
// member's own entry, so a mod that changes a member and ships no table for it (or an older one) leaves the game's
// entry. A member that outgrew its entry's slack loads, then its heap runs out: TotK 1.4.3 writes through a null
// pointer at main+0x21794c when the 0x68-byte object an .ainb member builds after its file no longer fits.
#define PACK_MAX (256u << 20)   // the largest pack taken, decompressed (AI.Global.Product.140.pack: 24 MiB)
typedef struct { ZSTD_DDict *dict[4]; unsigned id[4]; int n; ZSTD_DCtx *dctx; } Packs;

// The bytes of zstd frame z[0..n), with the dictionary of ps its header names; malloc'd. NULL when it is not such a
// frame with a recorded size of at most PACK_MAX.
static uint8_t *pack_unpack(Packs *ps, const void *z, size_t n, size_t *out_n) {
    unsigned long long raw = ZSTD_getFrameContentSize(z, n);
    unsigned id = ZSTD_getDictID_fromFrame(z, n);
    ZSTD_DDict *dd = NULL;
    for (int i = 0; i < ps->n; i++)
        if (ps->id[i] == id) dd = ps->dict[i];
    if (raw == ZSTD_CONTENTSIZE_UNKNOWN || raw == ZSTD_CONTENTSIZE_ERROR || raw > PACK_MAX || (id && !dd) || !ps->dctx)
        return NULL;
    uint8_t *d = malloc(raw ? (size_t)raw : 1);
    size_t got = !d ? 0 : dd ? ZSTD_decompress_usingDDict(ps->dctx, d, (size_t)raw, z, n, dd)
                             : ZSTD_decompressDCtx(ps->dctx, d, (size_t)raw, z, n);
    if (!d || ZSTD_isError(got) || got != raw) {
        free(d);
        return NULL;
    }
    *out_n = (size_t)raw;
    return d;
}

static void pack_dict_add(const char *name, const uint8_t *data, size_t size, void *ctx) {
    Packs *ps = ctx;
    ZSTD_DDict *dd = ps->n < 4 && ends_with(name, ".zsdic") ? ZSTD_createDDict(data, size) : NULL;   // a copy
    if (!dd) return;
    ps->dict[ps->n] = dd;
    ps->id[ps->n++] = ZSTD_getDictID_fromDDict(dd);
}

// The dictionaries of Pack/ZsDic.pack.zs as served (zs.zsdic, pack.zsdic, bcett.byml.zsdic): a SARC compressed
// without one. 0 when it holds none.
static int packs_open(Packs *ps) {
    Overlay *base;
    size_t n = 0, rn = 0;
    ps->dctx = ZSTD_createDCtx();
    void *z = read_served("Pack/ZsDic.pack.zs", &base, &n, "the members of the mods' packs keep their entries");
    uint8_t *raw = z ? pack_unpack(ps, z, n, &rn) : NULL;
    int ok = raw && restbl_sarc_each(raw, rn, pack_dict_add, ps) && ps->n;
    free(z);
    free(raw);
    return ok;
}

static void packs_close(Packs *ps) {
    for (int i = 0; i < ps->n; i++) ZSTD_freeDDict(ps->dict[i]);
    ZSTD_freeDCtx(ps->dctx);
}

// Overlay o (a pack) and the game's copy of it, decompressed; NULL when o cannot be read or unpacked. *orig stays NULL
// for a pack the game lacks or whose copy cannot be read.
static uint8_t *pack_pair(Packs *ps, const Overlay *o, size_t *n, uint8_t **orig, size_t *orig_n) {
    uint64_t zn = 0;
    void *z = plat_file_read(o->path, &zn);
    uint8_t *mod = z ? pack_unpack(ps, z, (size_t)zn, n) : NULL;
    free(z);
    *orig = NULL;
    if (!mod || o->index == ADDED) return mod;
    Entry e = entry(o->index);
    void *g = e.size < READ_CHUNK ? malloc(e.size ? (size_t)e.size : 1) : NULL;
    if (g && read_at(image, g, (uint32_t)e.size, e.offset) == (int64_t)e.size)
        *orig = pack_unpack(ps, g, (size_t)e.size, orig_n);
    free(g);
    return mod;
}

typedef struct { const char *pack, *mod; int lines; } PackNote;

static void pack_note(const char *key, uint32_t was, uint32_t now, void *ctx) {
    PackNote *pn = ctx;
    if (pn->lines++ < 16)
        rt_log("RomFS: resource size table: %s in %s (%s): entry %u -> %u", key, pn->pack, pn->mod, was, now);
}

// The loading window's count of restbl_overlay's work: the overlays of its file pass, then those of its pack pass.
static volatile size_t restbl_done;
static uint64_t restbl_progress(void *ctx) { return (void)ctx, (uint64_t)restbl_done; }

// The entries of the members of every pack a mod serves, raised in out against the game's table base; the number
// raised, *packs the number of packs with one.
static int restbl_packs(Restbl *out, const Restbl *base, int *packs, int *lines) {
    Packs ps = {0};
    int raised = 0, opened = 0, bad = 0;
    *packs = 0;
    for (size_t k = 0; k < noverlay; k++) {
        const Overlay *o = &overlays[k];
        restbl_done = noverlay + k + 1;
        if ((!o->mod && o->prio != 1) || !ends_with(o->name, ".pack.zs")) continue;
        if (!opened++ && !packs_open(&ps)) {
            rt_log("RomFS: no zstd dictionary in Pack/ZsDic.pack.zs; the members of mods' packs keep their entries");
            break;
        }
        // A pack whose game copy cannot be read counts as new: each member gets an estimate, which only raises entries.
        size_t n = 0, orig_n = 0;
        uint8_t *orig, *mod = pack_pair(&ps, o, &n, &orig, &orig_n);
        PackNote pn = {o->name, owner_name(o), *lines};
        int r = mod ? restbl_pack_raise(out, base, mod, n, orig, orig_n, pack_note, &pn) : -1;
        if (r < 0 && bad++ < 4) rt_log("RomFS: %s (%s) is not a pack this build reads; its members keep their entries",
                                       o->name, owner_name(o));
        *lines = pn.lines;
        raised += r > 0 ? r : 0;
        *packs += r > 0;
        free(mod);
        free(orig);
    }
    packs_close(&ps);
    return raised;
}

// ---- the merged table across starts (TOTK_RESTBL_CACHE=1, off by default). Building it opens every mod file and
// unpacks the mods' packs. A start whose inputs are the same as the last one's serves the table that start wrote.
// The key is a SHA-256 over every input restbl_overlay reads:
// - the running totk.exe's path and identity: a new build may merge differently, and it carries the port version, the
//   game version and the RomFS index's SHA-256 (romfs_config.h);
// - the RomFS image's path and identity and the game table's index entry: the base table, the game's copies of the
//   mods' packs and Pack/ZsDic.pack.zs come from the image;
// - every shipped table (restbl_collect, mod_walk_cb; also the ones overlay_contest drops) with its owner and identity;
// - every overlay overlay_contest kept (player mods, the TOTK_ROMFS_MODS manifest, the port's folders) with its RomFS
//   path, file path, place in the order (index, prio, mod) and identity.
// Identity is the volume, file id, size, last write and creation time. A file's bytes are not hashed: identity is
// what the overlay layer already trusts (romfs_open stops the game on a file whose identity changed after the start
// check), and hashing a texture pack would cost more than the merge does. <profile>/mods/<table>.key holds the key,
// what the build gave (a table or none) and the SHA-256 of the table it wrote; it is replaced atomically after the
// table is written. A key file of another size, magic or version, another key, or a table of another SHA-256 is a
// miss: the table is built again and both files are replaced, so the cache stays two files.
#define RESTBL_CACHE_VERSION 3
typedef struct { char magic[8]; uint32_t version, outcome; uint8_t key[32], table[32]; } RestblCache;
enum { RESTBL_NONE = 1, RESTBL_TABLE = 2 };

static void restbl_cache_paths(char *key, size_t key_cap, char *table, size_t table_cap) {
    const char *leaf = strrchr(restbl_rel, '/') ? strrchr(restbl_rel, '/') + 1 : restbl_rel;
    need(snprintf(table, table_cap, "%s/mods/%s", rt_config()->profile, leaf) < (int)table_cap, "table path");
    need(snprintf(key, key_cap, "%s.key", table) < (int)key_cap, "table key path");
}

static void hash_identity(Sha256 *h, const char *path, const Identity *id) {
    sha256_update(h, path, strlen(path) + 1);
    sha256_update(h, id, sizeof *id);
}

// 0 when path cannot be opened.
static int hash_file_id(Sha256 *h, const char *path) {
    PlatFile *f = open_read(path);
    Identity id = {0};
    if (f) id = identity_of(f), plat_file_close(f);
    hash_identity(h, path, &id);
    return f != NULL;
}

// The key of this start's inputs into out; 0 when the running exe cannot be opened (no key: the table is built).
static int restbl_cache_key(uint64_t gi, uint8_t out[32]) {
    char exe[2100];
    Sha256 h;
    sha256_init(&h);
    static const char tag[] = "totk restbl cache";
    uint32_t v = RESTBL_CACHE_VERSION;
    sha256_update(&h, tag, sizeof tag);
    sha256_update(&h, &v, sizeof v);
    sha256_update(&h, rt_port_version, strlen(rt_port_version) + 1);
    if (!plat_exe_path(exe, sizeof exe) || !hash_file_id(&h, exe)) return 0;
    Identity img = identity_of(image);
    hash_identity(&h, image_file, &img);
    Entry ge = entry(gi);
    sha256_update(&h, &ge, sizeof ge);
    uint64_t n = nshipped;
    sha256_update(&h, &n, sizeof n);
    for (size_t s = 0; s < nshipped; s++) {
        int32_t m[2] = {shipped[s].mod, shipped[s].other};
        sha256_update(&h, m, sizeof m);
        hash_file_id(&h, shipped[s].file);
    }
    n = noverlay;
    sha256_update(&h, &n, sizeof n);
    for (size_t k = 0; k < noverlay; k++) {
        const Overlay *o = &overlays[k];
        int64_t place[3] = {o->index == ADDED ? -1 : (int64_t)o->index, o->prio, o->mod};
        sha256_update(&h, o->name, strlen(o->name) + 1);
        sha256_update(&h, place, sizeof place);
        hash_identity(&h, o->path, &o->id);
    }
    sha256_final(&h, out);
    return 1;
}

// Records the build's result for key: RESTBL_NONE, or RESTBL_TABLE with the SHA-256 of the table it wrote.
static void restbl_cache_store(const uint8_t key[32], int outcome, const uint8_t table[32]) {
    char kp[2300], tp[2300];
    restbl_cache_paths(kp, sizeof kp, tp, sizeof tp);
    RestblCache c = {.magic = {'T', 'O', 'T', 'K', 'R', 'S', 'Z', 'C'}, .version = RESTBL_CACHE_VERSION,
                     .outcome = (uint32_t)outcome};
    memcpy(c.key, key, 32);
    if (table) memcpy(c.table, table, 32);
    if (!plat_file_write_atomic(kp, &c, sizeof c))
        rt_log("RomFS: cannot write %s; the resource size table is built at every start", kp);
}

// 1 when the last start's result fits: its table is served again (or none, as then). A miss logs why.
static int restbl_cache_use(const uint8_t key[32], Overlay *served, const char *keeps, double t0) {
    char kp[2300], tp[2300];
    restbl_cache_paths(kp, sizeof kp, tp, sizeof tp);
    uint64_t n = 0;
    RestblCache *c = (RestblCache *)plat_file_read(kp, &n);
    const char *miss = NULL;
    if (!c || n != sizeof *c || memcmp(c->magic, "TOTKRSZC", 8) || c->version != RESTBL_CACHE_VERSION ||
        (c->outcome != RESTBL_NONE && c->outcome != RESTBL_TABLE))
        miss = "no usable key from an earlier start";
    else if (memcmp(c->key, key, 32))
        miss = "the mods, the game files or the build changed since the last start";
    if (!miss && c->outcome == RESTBL_TABLE) {
        uint64_t zn = 0;
        uint8_t *z = plat_file_read(tp, &zn), sum[32];
        if (z) sha256(z, (size_t)zn, sum);
        if (!z || memcmp(sum, c->table, 32)) {
            free(z);
            miss = "the kept table is missing or damaged";
        } else if (!serve_generated(restbl_rel, served, z, (size_t)zn, "mods",   // frees z
                                    "merged resource sizes, kept from the last start", keeps)) {
            miss = "the kept table cannot be served";
        }
    }
    if (miss)
        rt_log("RomFS: resource size table: built again: %s", miss);
    else
        rt_log("RomFS: resource size table: the mods' files are the ones of the last start: %s (%.0f ms)",
               c->outcome == RESTBL_TABLE ? "its merged table is used" : "they fit the game's entries",
               (now_s() - t0) * 1000);
    free(c);
    return !miss;
}

// With a player mod (or the TOTK_ROMFS_MODS manifest) serving files: the game's table with every shipped table of this
// version merged in (an entry larger than the game's wins), the entries a mod's table for another version gives for
// that mod's files, and each served mod file's entry raised to what its size needs (restbl_grow for a file the game
// has, restbl_estimate for an added one), the members of the packs mods serve too (restbl_packs). Never lowers the
// game's entries.
static void restbl_overlay(void) {
    int player = 0;
    for (size_t k = 0; k < noverlay; k++) player |= overlays[k].mod || overlays[k].prio == 1;
    if (!player || !restbl_rel[0]) return;
    static const char keeps[] = "mod files that grew may fail to load";
    double t0 = now_s();
    uint64_t gi = lower(restbl_rel);
    uint8_t cache_key[32];
    Overlay *served_now = NULL;
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].index == gi) served_now = &overlays[k];
    int cached = rt_knob("RESTBL_CACHE", "0") && restbl_cache_key(gi, cache_key);
    if (cached && restbl_cache_use(cache_key, served_now, keeps, t0)) return;
    Entry ge = entry(gi);
    void *gz = ge.size < (64u << 20) ? malloc((size_t)ge.size) : NULL;
    Restbl *base = NULL, *out = NULL;
    if (gz && read_at(image, gz, (uint32_t)ge.size, ge.offset) == (int64_t)ge.size) {
        base = restbl_unpack(gz, (size_t)ge.size);
        out = restbl_unpack(gz, (size_t)ge.size);
    }
    free(gz);
    if (!base || !out) {
        rt_log("RomFS: cannot read the resource size table %s; %s", restbl_rel, keeps);
        restbl_free(base);
        restbl_free(out);
        return;
    }
    int tables = 0, merged = 0, raised = 0, estimated = 0;
    for (size_t s = 0; s < nshipped; s++) {
        uint64_t n = 0;
        void *z = plat_file_read(shipped[s].file, &n);
        Restbl *t = z ? restbl_unpack(z, (size_t)n) : NULL;
        free(z);
        if (!t) {
            rt_log("RomFS: %s is not a resource size table; left out", shipped[s].file);
            continue;
        }
        tables++;
        if (!shipped[s].other) {
            merged += restbl_merge(out, base, t);
        } else {   // another version's table: only the entries of the files its mod serves
            for (size_t k = 0; k < noverlay; k++) {
                char key[4200];
                const char *kp = restbl_key(overlays[k].name, key, sizeof key);
                if (overlays[k].mod == shipped[s].mod) merged += restbl_take(out, t, &kp, 1);
            }
        }
        restbl_free(t);
    }
    Overlay *served = NULL;
    lw_count(LW_FILES, 2 * (uint64_t)noverlay, restbl_progress, NULL);
    for (size_t k = 0; k < noverlay; k++) {
        Overlay *o = &overlays[k];
        restbl_done = k + 1;
        if (o->index == gi) served = o;
        if ((!o->mod && o->prio != 1) || o->index == gi) continue;
        char key[4200];
        restbl_key(o->name, key, sizeof key);
        int mc = ends_with(o->name, ".mc");
        uint64_t now = o->size;
        if (ends_with(o->name, ".zs")) {
            PlatFile *f = open_read(o->path);
            now = content_size(f, 0, o->size, o->name);
            if (f) plat_file_close(f);
        }
        uint32_t entry_size, want;
        if (o->index != ADDED) {
            if (!restbl_get(base, key, &entry_size)) continue;   // the game sizes it without the table (streamed)
            Entry e = entry(o->index);
            uint64_t was = mc ? e.size : content_size(image, e.offset, e.size, o->name);
            want = restbl_grow(key, entry_size, was, now, mc);
        } else {
            want = restbl_estimate(key, mc ? now * 8 : now);   // a mesh codec file unpacks to several times its size
            estimated += want != 0;
        }
        raised += want && restbl_raise(out, key, want);
    }
    int packs = 0, lines = 0, members = restbl_packs(out, base, &packs, &lines);
    if (lines > 16) rt_log("RomFS: resource size table: %d more entries of pack members raised", lines - 16);
    restbl_free(base);
    if (!merged && !raised && !members && !served) {
        restbl_free(out);
        rt_log("RomFS: resource size table: the mods' files fit the game's entries (%.0f ms)", (now_s() - t0) * 1000);
        if (cached) restbl_cache_store(cache_key, RESTBL_NONE, NULL);
        return;
    }
    size_t rn = 0, zn = 0;
    uint8_t *raw = restbl_write(out, &rn);
    restbl_free(out);
    size_t cap = raw ? ZSTD_compressBound(rn) : 0;
    void *z = raw ? malloc(cap) : NULL;
    if (z) zn = ZSTD_compress(z, cap, raw, rn, 3);
    free(raw);
    if (!z || ZSTD_isError(zn)) {
        free(z);
        rt_log("RomFS: cannot pack the merged resource size table; %s", keeps);
        return;
    }
    uint8_t sum[32];
    if (cached) sha256(z, zn, sum);   // before serve_generated frees z
    if (serve_generated(restbl_rel, served, z, zn, "mods", "merged resource sizes", keeps)) {
        rt_log("RomFS: resource size table: %d tables merged (%d entries), %d entries raised for mod files (%d "
               "added files estimated), %d for members of %d mod packs, %.0f ms", tables, merged, raised, estimated,
               members, packs, (now_s() - t0) * 1000);
        if (cached) restbl_cache_store(cache_key, RESTBL_TABLE, sum);
    }
}

// The HeapDef table a bigger game resolution or TOTK_TEX_HEAP_EXTRA_MB needs (resolution.c): its texture heaps and
// their parents grow. The base is an overlay that replaces the table (a mod's heap sizes stay), else the RomFS
// original; the grown table is written to <profile>/resolution/ and served in the base's place. A served mod table
// whose own TextureHeap is grown (an HD texture pack's, resolution.c res_heapdef_tex_grown) is not the base: its
// growth is already in the amount (resolution.c mod_tex_heap_kib). In its place the table of the highest switched-on
// mod below it that changes other heaps only grows by the amount (plain_mod_heapdef: with the pack above The Second
// Quest, the default order for HDPacks.com's "4kTextures", the game's own sizes for RSDB and UI were too small for
// that mod's files and the game crashed loading a save), else the RomFS original; either is served in the pack's
// place. A mod table that changes other heaps only and is served itself stays the base.
#define HEAPDEF "System/HeapSize/Product.Nin_NX_NVN.HeapDef.byml.zs"

// The HeapDef table of the highest switched-on mod that changes other heaps only (malloc'd, *n, *who its name); NULL
// when no mod has one. Mods above the served table ship none, so the first found is the highest below it.
static void *plain_mod_heapdef(size_t *n, const char **who) {
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        char path[2300];
        if (!m->enabled || !m->romfs[0] ||
            snprintf(path, sizeof path, "%s/%s", m->romfs, HEAPDEF) >= (int)sizeof path)
            continue;
        uint64_t fn = 0;
        uint8_t *f = plat_file_read(path, &fn);
        if (!f) continue;
        if (fn < (16u << 20) && res_heapdef_plain(f, (size_t)fn)) {
            *n = (size_t)fn;
            *who = m->name;
            return f;
        }
        free(f);
    }
    return NULL;
}
static int heapdef_overlay(void) {
    if (!res_heap_extra_kib() && !res_tex_heap_extra_bytes() && !res_grass_heap_extra_kib()
        && !draw_distance_actor_heap_extra_kib()) return 0;
    static const char keeps[] = "the game keeps its own resolution";
    Overlay *base;
    size_t n;
    void *in = read_served(HEAPDEF, &base, &n, keeps), *out = NULL;
    size_t out_n = 0;
    if (in && base && base->mod && res_heapdef_tex_grown(in, n)) {
        free(in);
        const char *who = NULL;
        if ((in = plain_mod_heapdef(&n, &who)))
            rt_log("RomFS: %s: the HeapDef of %s with the texture heap growth in place of the mod's table",
                   mods_at(base->mod - 1)->name, who);
        else if ((in = read_original(HEAPDEF, &n, keeps)))
            rt_log("RomFS: %s: the game's own HeapDef with the mod's texture heap growth in place of the mod's table",
                   mods_at(base->mod - 1)->name);
    }
    int actor_grown = 0;
    int ok = in && res_heapdef_build(in, n, &out, &out_n, &actor_grown);
    free(in);
    if (!ok || !serve_generated(HEAPDEF, base, out, out_n, "resolution", "grown heaps", keeps)) return 0;
    res_heapdef_served();
    return actor_grown;
}

// The player camera's pack with its stick speeds multiplied by TOTK_STICK_SENS (camera_speed.c). The base is an
// overlay that replaces the pack (a mod's camera stays), else the RomFS original; the dictionary is the RomFS's own.
#define CAMPACK "Pack/Actor/PlayerCamera.pack.zs"
// ---- SARC archives and the game's zstd dictionaries, for host code that reads game data (camera_speed.c, stats.c)
static int sarc_u32(const uint8_t *p, size_t n, size_t off, uint32_t *v) {
    if (off > n || n - off < 4) return 0;
    memcpy(v, p + off, 4);
    return 1;
}

int romfs_sarc_member(const void *archive, size_t n, const char *name, size_t *at, size_t *size) {
    const uint8_t *p = archive;
    uint32_t data;
    uint16_t head, count, bom;
    if (n < 0x14 || memcmp(p, "SARC", 4)) return 0;
    memcpy(&head, p + 4, 2);
    memcpy(&bom, p + 6, 2);
    if (bom != 0xfeff || !sarc_u32(p, n, 12, &data) || head + 12u > n || memcmp(p + head, "SFAT", 4)) return 0;
    memcpy(&count, p + head + 6, 2);
    size_t names = head + 12 + (size_t)count * 16;
    if (names + 8 > n || memcmp(p + names, "SFNT", 4)) return 0;
    names += 8;
    for (unsigned i = 0; i < count; i++) {
        uint32_t attr, lo, hi;
        size_t e = head + 12 + (size_t)i * 16;
        if (!sarc_u32(p, n, e + 4, &attr) || !sarc_u32(p, n, e + 8, &lo) || !sarc_u32(p, n, e + 12, &hi)) return 0;
        size_t s = names + (size_t)(attr & 0xffffff) * 4, len = strlen(name);
        if (!(attr >> 24) || s + len + 1 > n || memcmp(p + s, name, len + 1)) continue;
        if (lo > hi || data + (size_t)hi > n) return 0;
        *at = data + lo;
        *size = hi - lo;
        return 1;
    }
    return 0;
}

// Pack/ZsDic.pack.zs as served (a SARC compressed without a dictionary) holds the dictionaries the game's .zs files
// are compressed with. Read once, the first time a caller needs it while the RomFS is open, and kept for the run.
#define ZSDIC_MAX_RAW (64u << 20)
static const char *const kZsDicts[] = {"zs.zsdic", "pack.zsdic", "bcett.byml.zsdic"};
enum { ZSDICTS = sizeof kZsDicts / sizeof *kZsDicts };
static struct {
    int done;
    uint8_t *raw;
    size_t at[ZSDICTS], n[ZSDICTS];
    ZSTD_DDict *dd[ZSDICTS];
    unsigned id[ZSDICTS];
} zsdic;
static PlatMutex zsdic_lock = PLAT_MUTEX_INIT;

static void zsdic_load(void) {
    plat_mutex_lock(&zsdic_lock);
    if (!zsdic.done && file_count) {
        zsdic.done = 1;
        Overlay *base;
        size_t n = 0;
        uint8_t *pack = read_served("Pack/ZsDic.pack.zs", &base, &n, "files compressed with a dictionary are not read");
        unsigned long long dn = pack ? ZSTD_getFrameContentSize(pack, n) : ZSTD_CONTENTSIZE_ERROR;
        uint8_t *raw = dn != ZSTD_CONTENTSIZE_ERROR && dn != ZSTD_CONTENTSIZE_UNKNOWN && dn && dn <= ZSDIC_MAX_RAW
                           ? malloc((size_t)dn) : NULL;
        if (raw && ZSTD_decompress(raw, (size_t)dn, pack, n) == dn) {
            for (int i = 0; i < ZSDICTS; i++)
                if (romfs_sarc_member(raw, (size_t)dn, kZsDicts[i], &zsdic.at[i], &zsdic.n[i])) {
                    zsdic.dd[i] = ZSTD_createDDict(raw + zsdic.at[i], zsdic.n[i]);
                    zsdic.id[i] = ZSTD_getDictID_fromDict(raw + zsdic.at[i], zsdic.n[i]);
                }
            zsdic.raw = raw;
        } else {
            free(raw);
            rt_log("RomFS: Pack/ZsDic.pack.zs is not a zstd frame with a size; files compressed with a dictionary are "
                   "not read");
        }
        free(pack);
    }
    plat_mutex_unlock(&zsdic_lock);
}

int romfs_zsdic(const char *member, const void **p, size_t *n) {
    zsdic_load();
    for (int i = 0; i < ZSDICTS; i++)
        if (zsdic.raw && zsdic.n[i] && !strcmp(kZsDicts[i], member)) {
            *p = zsdic.raw + zsdic.at[i];
            *n = zsdic.n[i];
            return 1;
        }
    return 0;
}

void *romfs_zs_unpack(const void *in, size_t n, size_t max, size_t *out_n) {
    unsigned long long size = ZSTD_getFrameContentSize(in, n);
    if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN || size > max) return NULL;
    unsigned id = ZSTD_getDictID_fromFrame(in, n);
    ZSTD_DDict *d = NULL;
    if (id) {
        zsdic_load();
        for (int i = 0; i < ZSDICTS; i++)
            if (zsdic.dd[i] && zsdic.id[i] == id) d = zsdic.dd[i];
        if (!d) return NULL;
    }
    uint8_t *out = malloc(size ? (size_t)size : 1);
    ZSTD_DCtx *ctx = ZSTD_createDCtx();
    size_t got = out && ctx ? (d ? ZSTD_decompress_usingDDict(ctx, out, (size_t)size, in, n, d)
                                 : ZSTD_decompressDCtx(ctx, out, (size_t)size, in, n))
                            : 0;
    ZSTD_freeDCtx(ctx);
    if (!out || ZSTD_isError(got) || got != size) {
        free(out);
        return NULL;
    }
    *out_n = (size_t)size;
    return out;
}

// Build from the selected button prompts and screen shape. Leave files supplied by mods alone.
static int travel_enabled;
int romfs_travel_enabled(void) { return travel_enabled; }

static void travel_overlay(void) {
    if (rt_game_version != 143 || !cfg_bool("TOTK_TRAVEL_FAST")) return;
    static const char keeps[] = "keeping the current travel file";
    for (unsigned i = 0; travel_path(i); i++) {
        const char *path = travel_path(i);
        Overlay *base;
        size_t n, out_n;
        void *in = read_served(path, &base, &n, keeps);
        if (!in) continue;
        if (base && base->prio) {
            free(in);
            continue;
        }
        void *out = travel_build(i, in, n, &out_n);
        free(in);
        if (!out) {
            rt_log("RomFS: cannot apply faster travel to %s; %s", path, keeps);
            continue;
        }
        if (serve_generated(path, base, out, out_n, "travel", "faster travel", keeps) && !i) travel_enabled = 1;
    }
}

static void camera_overlay(void) {
    if (cam_speed_wanted() == 1.0f) return;
    static const char keeps[] = "the camera keeps its own speed";
    Overlay *base;
    size_t n;
    void *in = read_served(CAMPACK, &base, &n, keeps), *out = NULL;
    size_t out_n = 0;
    int ok = in && cam_pack_build(in, n, &out, &out_n);
    free(in);
    if (ok && serve_generated(CAMPACK, base, out, out_n, "camera", "camera speed", keeps)) cam_pack_served();
}

// Draw Distance: TOTK_DRAW_DISTANCE scales static actor radii in RSDB/ActorInfo.Product.*.rstbl.byml.zs
// and widens the LOD middle band in Pack/ResidentCommon.pack.zs. The base is the RomFS original
// (or a mod's pack if it replaces one of them); the dictionary is Pack/ZsDic.pack.zs.
// The actor table uses zs.zsdic, the LOD pack uses pack.zsdic; the dict ID is matched automatically.
#define ACTORINFO_PATTERN "RSDB/ActorInfo.Product."
#define RESIDENT_COMMON "Pack/ResidentCommon.pack.zs"

static int find_actorinfo_index(void) {
    for (uint64_t i = 0; i < file_count; i++) {
        const char *n = entry_name(entry(i));
        if (!strncmp(n, ACTORINFO_PATTERN, strlen(ACTORINFO_PATTERN)) &&
            strstr(n, ".rstbl.byml.zs"))
            return (int)i;
    }
    return -1;
}

static void draw_distance_overlay(int actor_grown) {
    if (!draw_distance_actor_heap_extra_kib()) return;
    static const char keeps[] = "the game keeps its own draw distances";
    Overlay *base, *dic_base;
    size_t dn, n, out_n;
    void *dic = read_served("Pack/ZsDic.pack.zs", &dic_base, &dn, keeps);
    if (!dic) return;

    int actor_idx = find_actorinfo_index();
    if (!actor_grown) {
        rt_log("draw_distance: actor radii unchanged because the actor heap could not be grown");
    } else if (actor_idx < 0) {
        rt_log("draw_distance: no ActorInfo table in RomFS");
    } else {
        const char *name = entry_name(entry((uint64_t)actor_idx));
        void *in = read_served(name, &base, &n, keeps), *out;
        if (in && draw_distance_pack_build(name, 1, in, n, dic, dn, &out, &out_n))
            serve_generated(name, base, out, out_n, "draw_distance", "actor distances", keeps);
        free(in);
    }

    void *in = read_served(RESIDENT_COMMON, &base, &n, keeps), *out;
    if (in && draw_distance_pack_build(RESIDENT_COMMON, 0, in, n, dic, dn, &out, &out_n))
        serve_generated(RESIDENT_COMMON, base, out, out_n, "draw_distance", "LOD scale", keeps);
    free(in);
    free(dic);
}

// The button prompts' folders (input_prompts_folder) and whether each had a manifest next to romfs-index.bin at start;
// the one the settings asked for at start, the one overlay_init loaded (NULL: the game's own prompts) and why the first
// did not load (ROMFS_PROMPTS_*). The menu compares them with the settings in effect (ui/menu.cpp prompts_note).
// Each folder keeps its name, but at a game resolution of another shape than 16:9 its files come from dir,
// <name>-<w>x<h> (overlay_init), and ready is that one's.
#define PROMPTS_FOLDERS 6   // two Xbox, two PlayStation, PC, and live (overlay_init)
static struct { const char *name; int ready; char dir[64]; } prompts_folders[PROMPTS_FOLDERS];
static const char *prompts_wanted, *prompts_loaded;
static int prompts_off;
static int prompts_live_on;
static char prompts_live_dir[2100];   // the folder romfs-patches-live was loaded from (a shape's one at another shape)
static int auto_pick;

const char *romfs_prompts(void) { return prompts_loaded; }
int romfs_prompts_live_loaded(void) { return prompts_live_on; }

static void auto_resolve(void *arg) {
    (void)arg;
    char name[128];
    int kind = input_pad_kind_now(name, sizeof name);
    int got = input_prompts_for_pad(kind);
    const char *style = got == PROMPTS_PLAYSTATION ? "playstation"
                        : got == PROMPTS_XBOX ? "xbox"
                        : got == PROMPTS_PC ? "pc"
                        : "nintendo";
    if (kind == PAD_KIND_NONE) rt_log("input: prompts = auto: no gamepad, PC prompts");
    else if (kind == PAD_KIND_DISABLED) rt_log("input: prompts = auto: input is off (TOTK_INPUT=none), Nintendo prompts");
    else rt_log("input: prompts = auto: %s for \"%s\"", style, name);
    auto_pick = got;
}

int romfs_prompts_pick(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    int pick = input_prompts_pick(cfg_get("TOTK_PROMPTS"), cfg_value("TOTK_PAD_LAYOUT"));
    if (pick != PROMPTS_AUTO) return pick;
    plat_once(&once, auto_resolve, NULL);
    return auto_pick;
}

int romfs_prompts_ready(const char *folder) {
    for (int i = 0; i < PROMPTS_FOLDERS; i++)
        if (folder && prompts_folders[i].name && !strcmp(prompts_folders[i].name, folder)) return prompts_folders[i].ready;
    return 0;
}

int romfs_prompts_off(const char *folder) {
    return folder && prompts_wanted && !strcmp(folder, prompts_wanted) ? prompts_off : ROMFS_PROMPTS_OK;
}

static int is_layout_archive(const char *name);

// The first RomFS file that the overlays [a, b) and [c, d) both replace, or NULL.
// skip_layout: romfs-patches-live leaves Common.Product.* with no button-prompt edits, so a mod's copy only takes
// over the layout archive (which overlay_contest and layout_overlay handle).
static const char *overlay_clash(size_t a, size_t b, size_t c, size_t d, int skip_layout) {
    for (size_t i = a; i < b; i++)
        for (size_t j = c; j < d; j++)
            if (overlays[i].index != ADDED && overlays[i].index == overlays[j].index &&
                strcmp(overlays[i].name, restbl_rel) &&   // restbl_overlay merges both tables
                !(skip_layout && is_layout_archive(overlays[i].name)))
                return overlays[i].name;
    return NULL;
}

// Drops the overlays [a, b), the ones after them moving down.
static void overlay_drop(size_t a, size_t b) {
    for (size_t k = a; k < b; k++) {
        free((void *)overlays[k].path);
        free((void *)overlays[k].name);
    }
    memmove(overlays + a, overlays + b, (noverlay - b) * sizeof *overlays);
    noverlay -= b - a;
}

// The HUD cap for the canonical shape. An inapplicable cap is full, as in installer/steps.py shape_hud. The generator
// takes that same shape, so a resolution alias near the one-percent boundary cannot ask for an invalid variant.
static const char *hud_suffix(unsigned w, unsigned h) {
    unsigned shape[2] = {w, h};
    cfg_shape_size(w, h, shape);
    const char *value = cfg_value("TOTK_HUD_WIDTH");
    double cap = !strcmp(value, "21:9") ? 21.0 / 9 : !strcmp(value, "16:9") ? 16.0 / 9 : 0;
    return cap && shape[1] && cap < (double)shape[0] / shape[1] * 0.99
               ? (cap > 2 ? "-hud21x9" : "-hud16x9") : "";
}

// The folder <prefix>-<w>x<h><suffix> the game resolution w x h takes in base: that exact size when it has a manifest (an
// install by a setup that wrote every size, or make_romfs_patches.py --aspect <w>x<h> in a source build), else the
// size of its shape (cfg.c cfg_shape_size), the one folder per shape installer/steps.py Shapes writes. name gets the
// folder found, or the shape's one when neither has a manifest (for the log). 1 when found.
static int shaped_name(const char *base, const char *prefix, unsigned w, unsigned h, const char *suffix,
                       char *name, size_t cap) {
    char path[2400];
    unsigned s[2] = {w, h};
    for (int pass = 0; pass < 2; pass++) {
        if (pass && !cfg_shape_size(w, h, s)) break;
        if (pass && s[0] == w && s[1] == h) break;
        if (snprintf(name, cap, "%s-%ux%u%s", prefix, s[0], s[1], suffix) >= (int)cap) return 0;
        if (snprintf(path, sizeof path, "%s/%s/manifest.tsv", base, name) < (int)sizeof path && plat_file_exists(path))
            return 1;
    }
    return 0;
}

// Prefer the selected HUD at both exact and canonical sizes. Boot may fall back to the full HUD, but preparation
// and the menu's missing-layout note use strict lookup so a full layout cannot hide a missing capped variant.
static int selected_shape(const char *base, const char *prefix, unsigned w, unsigned h, char *name, size_t cap,
                          int fallback) {
    const char *suffix = hud_suffix(w, h);
    if (shaped_name(base, prefix, w, h, suffix, name, cap)) return 1;
    return fallback && *suffix && shaped_name(base, prefix, w, h, "", name, cap);
}

static void layout_overlay(int port_has, unsigned w, unsigned h, int wide);

// UI/LayoutArchive/Common.Product.<n>.Nin_NX_NVN.blarc.zs: the archive tools/make_romfs_patches.py edits.
static int is_layout_archive(const char *name) {
    static const char head[] = "UI/LayoutArchive/Common.Product.";
    return !strncmp(name, head, sizeof head - 1) && ends_with(name, ".Nin_NX_NVN.blarc.zs");
}

// 1 when an overlay the port's patches loaded (not a mod's, not TOTK_ROMFS_MODS) replaces the UI layout archive
// (layout_overlay). Called before overlay_contest, which drops the losers.
static int port_layout_loaded(void) {
    for (size_t k = 0; k < noverlay; k++)
        if (!overlays[k].mod && !overlays[k].prio && is_layout_archive(overlays[k].name)) return 1;
    return 0;
}

static void overlay_init(void) {
    // TOTK_ROMFS_PATCHES unset: romfs-patches next to romfs-index.bin if it has a manifest (tools/make_romfs_patches.py).
    // A game resolution that is not 16:9 takes romfs-patches-<w>x<h> instead when it is there (shaped_name: the exact
    // size, else the folder of its shape): the same overlay with the UI laid out for that shape
    // (make_romfs_patches.py --aspect), when the game version has the camera aspect patch the layout goes with
    // (res_wants_wide_overlay).
    // With prompts = xbox or playstation, that controller's prompts' folder for the pad layout in its place
    // (input_prompts_folder): the same patches with Xbox or PlayStation button icons (make_romfs_patches.py
    // --prompts); prompts = pc takes romfs-patches-pc whatever the pad layout. The game reads the archives once at
    // boot, so the prompts stay until restart even though the layout itself changes live. Each folder replaces
    // romfs-patches as a whole. At a game resolution of another shape the prompts come from <folder>-<w>x<h>
    // (make_romfs_patches.py --prompts <style> --aspect): it carries that shape's UI layout too, so it replaces
    // romfs-patches-<w>x<h> as the folder replaces romfs-patches. Without it the Switch prompts stay with the shape's
    // layout. So they do when a RomFS mod (the TOTK_ROMFS_MODS manifest or a player mod) replaces one of the prompts'
    // fonts: romfs-patches loads in their place, so the mod's file is not served beside prompts files made for the
    // game's own. A mod's resource size table is no clash: restbl_overlay merges it with the prompts' one. With live
    // prompts, Common.Product.* holds no prompt edits either, so a mod's copy stays and layout_overlay edits it.
    char def[2100], path[2100];
    const char *patches = cfg_get("TOTK_ROMFS_PATCHES"), *mods = cfg_get("TOTK_ROMFS_MODS");
    int wide = 0;
    unsigned out[2];
    res_wanted(out);
    unsigned shape[2] = {out[0], out[1]};   // the --aspect of the folder made for this shape
    cfg_shape_size(out[0], out[1], shape);
    if (!patches && res_wants_wide_overlay(out)) {
        char name[128];
        if (selected_shape(index_dir, "romfs-patches", out[0], out[1], name, sizeof name, 1) &&
            snprintf(def, sizeof def, "%s/%s", index_dir, name) < (int)sizeof def) {
            patches = def, wide = 1;
            rt_log("RomFS overlay: the UI layout for %ux%u from %s", out[0], out[1], name);
            const char *suffix = hud_suffix(out[0], out[1]);
            if (*suffix && !ends_with(name, suffix))
                rt_log("RomFS overlay: the selected HUD layout is missing; using the full HUD (an install makes it "
                       "in the background below; a source build: tools/make_romfs_patches.py --aspect %ux%u --hud %s)",
                       shape[0], shape[1], cfg_value("TOTK_HUD_WIDTH"));
        } else {
            rt_log("RomFS overlay: no %s for this game resolution, the UI keeps its 16:9 layout (run the setup again, "
                   "or tools/make_romfs_patches.py --aspect %ux%u)", name, shape[0], shape[1]);
        }
    }
    // one of each Xbox and PlayStation folder, then the PC one, then live
    static const char *const layouts[2] = {"nintendo", "xbox"};
    for (int i = 0; i < PROMPTS_FOLDERS; i++) {
        const char *name = i < 2 ? input_prompts_folder(PROMPTS_XBOX, layouts[i])
                          : i < 4 ? input_prompts_folder(PROMPTS_PLAYSTATION, layouts[i - 2])
                          : i == 4 ? input_prompts_folder(PROMPTS_PC, 0)
                                   : input_prompts_folder(PROMPTS_LIVE, 0);
        char *dir = prompts_folders[i].dir;
        prompts_folders[i].name = name;
        if (wide) {
            prompts_folders[i].ready = selected_shape(index_dir, name, out[0], out[1], dir,
                                                      sizeof prompts_folders[i].dir, 1);
            continue;
        }
        snprintf(dir, sizeof prompts_folders[i].dir, "%s", name);
        prompts_folders[i].ready =
            snprintf(path, sizeof path, "%s/%s/manifest.tsv", index_dir, dir) < (int)sizeof path && plat_file_exists(path);
    }
    const char *layout = cfg_value("TOTK_PAD_LAYOUT");
    int pick = romfs_prompts_pick();
    const char *style = pick == PROMPTS_LIVE          ? "live"
                        : pick == PROMPTS_PC          ? "keyboard and mouse"
                        : pick == PROMPTS_PLAYSTATION ? "PlayStation"
                                                      : "Xbox";
    prompts_wanted = input_prompts_folder(pick, layout);
    // A pick whose own folder the install lacks is shown by the live folder when that is there: prompts_live.c keeps
    // the style the settings name, and the menu changes it without a restart (ui/menu.cpp prompts_note).
    const char *live_folder = input_prompts_folder(PROMPTS_LIVE, 0);
    if (prompts_wanted && pick != PROMPTS_LIVE && input_prompts_live_ok() && !romfs_prompts_ready(prompts_wanted) &&
        romfs_prompts_ready(live_folder)) {
        rt_log("RomFS overlay: %s is not installed; the live prompts show that style", prompts_wanted);
        prompts_wanted = live_folder;
    }
    const char *wanted_dir = prompts_wanted;   // the folder its files come from
    for (int i = 0; i < PROMPTS_FOLDERS; i++)
        if (prompts_wanted && !strcmp(prompts_folders[i].name, prompts_wanted)) wanted_dir = prompts_folders[i].dir;
    const char *suffix = hud_suffix(out[0], out[1]);
    if (wide && prompts_wanted && romfs_prompts_ready(prompts_wanted) && *suffix && !ends_with(wanted_dir, suffix))
        rt_log("RomFS overlay: the %s prompts have no selected HUD layout; their full HUD loads instead (an "
               "install makes it in the background below)", style);
    prompts_off = !prompts_wanted                         ? ROMFS_PROMPTS_OK
                  : patches && !wide                      ? ROMFS_PROMPTS_PATCHES
                  : !romfs_prompts_ready(prompts_wanted)  ? (wide ? ROMFS_PROMPTS_SHAPE : ROMFS_PROMPTS_MISSING)
                                                          : ROMFS_PROMPTS_OK;
    restbl_find();
    size_t first = noverlay;
    if (prompts_wanted && prompts_off == ROMFS_PROMPTS_OK) {
        // fits: its manifest path did
        snprintf(path, sizeof path, "%s/%s", index_dir, wanted_dir);
        if (overlay_load(path, 1, 0)) {
            prompts_loaded = prompts_wanted;
            snprintf(prompts_live_dir, sizeof prompts_live_dir, "%s", path);
            rt_log("RomFS overlay: %s button prompts (%s)", style, path);
            if (wide) patches = NULL;   // in place of romfs-patches-<w>x<h>, whose UI layout it carries
        } else {
            prompts_off = ROMFS_PROMPTS_FAILED;
            rt_log("RomFS overlay: %s failed its check (run the setup again); romfs-patches loads instead", path);
        }
    } else if (prompts_wanted) {
        char why[256];
        if (prompts_off == ROMFS_PROMPTS_SHAPE)
            snprintf(why, sizeof why, "the game resolution has no %s (tools/make_romfs_patches.py --prompts %s "
                     "--aspect %ux%u)", wanted_dir, prompts_wanted + strlen("romfs-patches-"), shape[0], shape[1]);
        else
            snprintf(why, sizeof why, "%s", prompts_off == ROMFS_PROMPTS_PATCHES
                                                ? "TOTK_ROMFS_PATCHES is set"
                                                : "their folder has no manifest.tsv (run the setup again)");
        rt_log("RomFS overlay: prompts = %s, but %s; Switch prompts stay",
               pick == PROMPTS_LIVE ? "live"
               : pick == PROMPTS_PC ? "pc"
               : pick == PROMPTS_PLAYSTATION ? "playstation" : "xbox", why);
    }
    // A folder the settings in effect ask for and the install lacks (an older setup, a failed setup step, a display
    // of another shape): its generator starts in the background for the next start when the setup's tools are next to
    // the game (romfs_folders_prepare). The size is the one output_res asks for: without its shape's layout the game
    // draws 16:9 this time (resolution.c shape_fallback). Without an output_res it is the display's shape, which the
    // default keeps only while that shape has the prompts' folder (cfg.c cfg_screen_size). Nothing with
    // TOTK_ROMFS_PATCHES set; a source build has no build-cache/rebuild.txt and keeps the lines above.
    unsigned asked[2];
    if (!cfg_screen_size(asked)) res_asked(asked);
    romfs_folders_prepare(asked[0], asked[1], prompts_wanted);
    size_t prompts_end = noverlay;
    char plain[2100];   // romfs-patches, when it has a manifest
    int plain_ok = snprintf(plain, sizeof plain, "%s/romfs-patches/manifest.tsv", index_dir) < (int)sizeof plain &&
                   plat_file_exists(plain);
    if (plain_ok) plain[strlen(plain) - strlen("/manifest.tsv")] = 0;
    if (!patches && !prompts_loaded && plain_ok) patches = plain;
    if (patches && *patches && strcmp(patches, "0")) overlay_load(patches, 0, 0);
    size_t mods_first = noverlay;
    if (mods && *mods && strcmp(mods, "0")) overlay_load(mods, 0, 1);
    mods_overlay_init();
    int live_loaded = prompts_loaded && !strcmp(prompts_loaded, "romfs-patches-live");
    const char *clash = prompts_loaded ? overlay_clash(first, prompts_end, mods_first, noverlay, live_loaded) : NULL;
    if (clash) {
        rt_log("RomFS overlay: a RomFS mod replaces %s, which the %s prompts change too; Switch prompts stay", clash,
               style);
        overlay_drop(first, prompts_end);
        prompts_loaded = NULL;
        prompts_off = ROMFS_PROMPTS_MODS;
        if (wide) overlay_load(def, 0, 0);
        else if (plain_ok) overlay_load(plain, 0, 0);
    }
    if (prompts_loaded && !strcmp(prompts_loaded, "romfs-patches-live")) {
        prompts_live_on = 1;
        prompts_live_loaded(prompts_live_dir);
    }
    restbl_collect();
    int port_layout = port_layout_loaded();
    overlay_contest();
    mods_overlay_log();
    layout_overlay(port_layout, out[0], out[1], wide);
    restbl_overlay();
    lw_count_end(LW_FILES);
    int actor_grown = heapdef_overlay();
    camera_overlay();
    travel_overlay();
    draw_distance_overlay(actor_grown);
    added_init();
    if (noverlay) qsort(overlays, noverlay, sizeof *overlays, overlay_order);
    for (size_t k = 1; k < noverlay; k++)   // overlay_contest left one per file; the generated ones replace in place
        if (overlays[k].index == overlays[k - 1].index)
            rt_fatal("RomFS overlay: %s and %s replace the same file %s", overlays[k - 1].path, overlays[k].path,
                     overlays[k].name);
}

// ---- start
// romfs-index.bin next to totk.exe, or TOTK_ROMFS_INDEX.
static void index_path(char *out, size_t cap) {
    const char *e = cfg_get("TOTK_ROMFS_INDEX");
    if (e && *e) {
        need(snprintf(out, cap, "%s", e) < (int)cap, "index path");
        return;
    }
    need(plat_exe_path(out, cap), "executable path");
    char *sep = plat_last_sep(out);
    size_t k = sep ? (size_t)(sep - out) + 1 : 0;
    need(k + 16 < cap, "executable path");
    strcpy(out + k, "romfs-index.bin");
}

// The folder of romfs-index.bin. Works before fs_init: index_dir is not set that early (cfg_init, res_init and
// resolution.c decide run first), so the index path is worked out again here.
static void index_folder(char *dir, size_t cap) {
    index_path(dir, cap);
    char *sep = plat_last_sep(dir);
    if (sep) *sep = 0;
    else strcpy(dir, ".");
}

// 1 when the folder overlay_init takes for <prefix> at w x h (shaped_name) has a manifest next to romfs-index.bin.
static int shaped_folder_ready(const char *prefix, unsigned w, unsigned h, int fallback) {
    char dir[2100], name[128];
    index_folder(dir, sizeof dir);
    return selected_shape(dir, prefix, w, h, name, sizeof name, fallback);
}

// 1 when the game resolution w x h has the UI layout of its shape: romfs-patches-<w>x<h> of that size or of its shape,
// the folder overlay_init looks for.
int romfs_shaped_ready(unsigned w, unsigned h) { return shaped_folder_ready("romfs-patches", w, h, 1); }

// 1 when it has a prompts' folder (input_prompts_folder) with that layout too: <folder>-<w>x<h>, which overlay_init
// loads in its place with those prompts.
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h) { return shaped_folder_ready(folder, w, h, 1); }

// ---- missing folders, made in the background (the settings menu, ui/menu.cpp folders_tick, and the start,
// overlay_init)
// The setup writes the 16:9 prompts' folders on every install (installer/steps.py Prepare, PcPrompts) and the shaped
// folders for the displays connected when it ran (Shapes). An install by an older setup, a failed setup step, a
// monitor change or a change of resolution, HUD width, prompts or pad layout can ask for a folder it did not write.
// The game then starts the same generator: the setup's Python and tools/make_romfs_patches.py, which
// build-cache/rebuild.txt names (installer/steps.py write_rebuild_command: line 1 the Python, pythonw on Windows, so
// no console opens; line 4 the setup's folder; both relative to the install folder for the build kit,
// installer/layout.py), on the install folder's romfs/. Child processes the game does not wait for. With --background
// the generator writes into a folder of its own beside the output and renames it into place at the end, unless a
// folder with a manifest is there by then: a folder this game or another start loaded is never written into, and two
// generators for one folder (the menu and the start, or a restart while the last one runs) do not mix their files.
// The next start loads the finished folder.
// The Linux AppImage install names the AppImage file instead (line 1 the AppImage, line 2 --rebuild): its Python and
// tools sit in the AppImage's mount, which exists only while the AppImage runs. The generator then starts as the
// AppImage with APPIMAGE_TOOL first (tools/make_release_linux.py APPRUN runs the bundled make_romfs_patches.py for it),
// and script holds that argument in place of the script's path.
#define APPIMAGE_TOOL "--make-romfs-patches"
static int prepare_tools(char *python, size_t pcap, char *script, size_t scap, char *dir, size_t dcap) {
    char path[2400];
    index_folder(dir, dcap);
    uint64_t n = 0;
    snprintf(path, sizeof path, "%s/build-cache/rebuild.txt", dir);
    char *text = (char *)plat_file_read(path, &n);
    if (!text) return 0;
    char *lines[5] = {0};
    int k = 0;
    for (char *p = text; k < 5 && p < text + n;) {
        char *e = memchr(p, '\n', (size_t)(text + n - p));
        if (!e) e = text + n;
        if (e > p && e[-1] == '\r') e[-1] = 0;
        *e = 0;
        lines[k++] = p;
        p = e + 1;
    }
    int ok = k >= 4 && !strcmp(lines[1], "-c"), appimage = 0;
    if (ok) {   // the build kit's lines are relative to the install folder
        const char *at0 = plat_path_absolute(lines[0]) ? "" : dir, *at3 = plat_path_absolute(lines[3]) ? "" : dir;
        ok = snprintf(python, pcap, "%s%s%s", at0, *at0 ? "/" : "", lines[0]) < (int)pcap &&
             snprintf(script, scap, "%s%s%s/tools/make_romfs_patches.py", at3, *at3 ? "/" : "", lines[3]) < (int)scap;
    } else if (k >= 2 && !strcmp(lines[1], "--rebuild") && plat_path_absolute(lines[0])) {
        appimage = ok = snprintf(python, pcap, "%s", lines[0]) < (int)pcap &&
                        snprintf(script, scap, "%s", APPIMAGE_TOOL) < (int)scap;
    }
    free(text);
    snprintf(path, sizeof path, "%s/romfs/romfs.bin", dir);
    return ok && plat_file_exists(python) && (appimage || plat_file_exists(script)) && plat_file_exists(path);
}

// 1 when folder (a name next to romfs-index.bin) has a manifest.
static int plain_folder_ready(const char *folder) {
    char dir[2100], path[2400];
    index_folder(dir, sizeof dir);
    return snprintf(path, sizeof path, "%s/%s/manifest.tsv", dir, folder) < (int)sizeof path && plat_file_exists(path);
}

int romfs_folders_missing(unsigned w, unsigned h, const char *prompts_folder) {
    unsigned out[2] = {w, h};
    if (cfg_get("TOTK_ROMFS_PATCHES")) return 0;
    int need = prompts_folder && !plain_folder_ready(prompts_folder) ? ROMFS_NEED_PROMPTS : 0;
    if (!res_wants_wide_overlay(out)) return need;
    if (!shaped_folder_ready("romfs-patches", w, h, 0)) need |= ROMFS_NEED_LAYOUT;
    if (prompts_folder && !shaped_folder_ready(prompts_folder, w, h, 0)) need |= ROMFS_NEED_SHAPED_PROMPTS;
    return need;
}

int romfs_folders_can_prepare(void) {
    static int known = -1;
    if (known < 0) {
        char python[1024], script[1100], dir[2100];
        known = prepare_tools(python, sizeof python, script, sizeof script, dir, sizeof dir);
    }
    return known;
}

// The folders a generator was started for in this process, under shape_lock: the start (overlay_init) and the menu
// thread both start them. The game picks its overlay at start, so a folder is not started twice before the next start,
// even when its generator has ended: the same setting chosen again starts no second generator for it.
static PlatMutex shape_lock = PLAT_MUTEX_INIT;
static char (*shape_started)[160];
static int shape_started_n, shape_started_cap;

static int shape_was_started(const char *folder) {
    for (int i = 0; i < shape_started_n; i++)
        if (!strcmp(shape_started[i], folder)) return 1;
    return 0;
}

// Starts the generator for folder (a name in dir) unless one was started for it before. 1 when one runs for it, 0 when
// it could not start. plat_spawn starts it detached and closes its handles without waiting, so a start costs the
// calling thread one CreateProcess.
static int shape_spawn(const char *const *argv, const char *dir, const char *folder) {
    plat_mutex_lock(&shape_lock);
    int ok = 1;
    if (!shape_was_started(folder)) {
        if (shape_started_n == shape_started_cap) {
            int cap = shape_started_cap ? shape_started_cap * 2 : 8;
            void *grown = realloc(shape_started, (size_t)cap * sizeof *shape_started);
            if (grown) shape_started = grown, shape_started_cap = cap;
        }
        // never start a writer whose folder cannot be remembered for deduplication
        ok = shape_started_n < shape_started_cap && plat_spawn(argv, dir);
        if (ok) snprintf(shape_started[shape_started_n++], sizeof *shape_started, "%s", folder);
    }
    plat_mutex_unlock(&shape_lock);
    return ok;
}

int romfs_folders_prepare(unsigned w, unsigned h, const char *prompts_folder) {
    char python[1024], script[1100], dir[2100], romfs[2200], out[2300], reuse[2300], binds[2300], size[32], version[8],
        folder[160];
    int need = romfs_folders_missing(w, h, prompts_folder);
    if (!need || !prepare_tools(python, sizeof python, script, sizeof script, dir, sizeof dir)) return 0;
    unsigned s[2] = {w, h};
    int shaped = cfg_shape_size(w, h, s);
    snprintf(size, sizeof size, "%ux%u", s[0], s[1]);
    snprintf(version, sizeof version, "v%d", rt_game_version);
    snprintf(romfs, sizeof romfs, "%s/romfs", dir);
    const char *suffix = shaped ? hud_suffix(w, h) : "", *hud = *suffix ? cfg_value("TOTK_HUD_WIDTH") : "full";
    const char *style = prompts_folder ? prompts_folder + strlen("romfs-patches-") : NULL;
    // The keyboard and mouse prompts are drawn from totk.ini's bind_ lines, as the setup's PcPrompts and Shapes steps
    // draw them (installer/steps.py pc_binds); a file without such lines gives the keyboard defaults.
    snprintf(binds, sizeof binds, "%s/totk.ini", dir);
    int pc = style && !strcmp(style, "pc") && plat_file_exists(binds);
    static const int order[3] = {ROMFS_NEED_PROMPTS, ROMFS_NEED_LAYOUT, ROMFS_NEED_SHAPED_PROMPTS};
    int started = 0, failed = 0;
    for (int k = 0; k < 3; k++) {
        int what = order[k];
        if (!(need & what) || (what != ROMFS_NEED_PROMPTS && !shaped)) continue;
        if (what == ROMFS_NEED_PROMPTS) snprintf(folder, sizeof folder, "%s", prompts_folder);
        else if (what == ROMFS_NEED_LAYOUT) snprintf(folder, sizeof folder, "romfs-patches-%s%s", size, suffix);
        else snprintf(folder, sizeof folder, "%s-%s%s", prompts_folder, size, suffix);
        snprintf(out, sizeof out, "%s/%s", dir, folder);
        const char *argv[24] = {python, script, "--version", version, "--romfs", romfs, "--out", out, "--background"};
        int argc = 9;
        if (what != ROMFS_NEED_LAYOUT) argv[argc++] = "--prompts", argv[argc++] = style;
        if (what != ROMFS_NEED_PROMPTS) {
            argv[argc++] = "--aspect", argv[argc++] = size;
            argv[argc++] = "--hud", argv[argc++] = hud;
        }
        // The shaped prompts differ from their 16:9 folder in the UI archive alone, so its fonts are linked, not
        // compressed again; a 16:9 folder still being made has nothing to link yet.
        if (what == ROMFS_NEED_SHAPED_PROMPTS && !(need & ROMFS_NEED_PROMPTS)) {
            snprintf(reuse, sizeof reuse, "%s/%s", dir, prompts_folder);
            argv[argc++] = "--reuse", argv[argc++] = reuse;
        }
        if (pc && what != ROMFS_NEED_LAYOUT) argv[argc++] = "--binds", argv[argc++] = binds;
        argv[argc] = NULL;
        if (shape_spawn(argv, dir, folder)) started++;
        else failed++;
    }
    rt_log("RomFS overlay: making %d missing folder%s for %ux%u%s%s in the background (%d failed to start; %s)",
           started + failed, started + failed == 1 ? "" : "s", w, h, style ? ", prompts " : "", style ? style : "",
           failed, script);
    return started && !failed;
}

// ---- a mod's UI layout archive with the port's edits (overlay_init, after overlay_contest)
// The port's patches carry UI/LayoutArchive/Common.Product.<n>.Nin_NX_NVN.blarc.zs with the 60 fps quick-menu
// background fix and, at a game resolution of another shape than 16:9, the UI laid out for that shape
// (tools/make_romfs_patches.py, ultrawide_layout.py). A mod that ships its own copy of that archive (button prompt and
// logo mods, many overhauls) wins the contest, so the UI went back to the 16:9 layout stretched over the screen. Here
// the mod's copy gets the same edits: make_romfs_patches.py --archive edits the mod's file where it kept the game's
// values and leaves the parts the mod changed. The result is kept per mod file and shape in
// <profile>/layout/<shape>/<first 16 hex digits of the mod file's SHA-256>/ with the generator's manifest, whose
// original SHA-256 is the mod file's: a changed mod file has another folder. A folder with a complete manifest serves
// in place of the mod's file; without one, its generator starts in the background (as romfs_folders_prepare does) and
// the next start uses it. mod_layout = 0 (TOTK_MOD_LAYOUT) serves the mod's file as before.
#define LAYOUT_SUB "layout"

// 1 when <dir>/manifest.tsv lists rel with original_sha (the mod file's) and the file it names has that size and
// SHA-256. file gets the file's path.
static int layout_cached(const char *dir, const char *rel, const char *original_sha, char *file, size_t cap) {
    char path[2400], line[8192];
    if (snprintf(path, sizeof path, "%s/manifest.tsv", dir) >= (int)sizeof path) return 0;
    FILE *m = fopen(path, "rb");
    if (!m) return 0;
    int ok = 0;
    while (!ok && fgets(line, sizeof line, m)) {
        char name[4096], sha[65], orig[65], hex[65], setting[64] = {0};
        unsigned long long size = 0;
        if (line[0] == '#' || sscanf(line, "%4095[^\t]\t%llu\t%64[0-9a-f]\t%64[0-9a-f]", name, &size, sha, orig) != 4 ||
            strcmp(name, rel) || strcmp(orig, original_sha) || !romfs_path_valid_relative(name) ||
            snprintf(file, cap, "%s/%s", dir, name) >= (int)cap)
            continue;
        PlatFile *f = open_read(file);
        if (!f) break;
        Identity id = identity_of(f);
        if (id.size == size) sha_range(f, 0, size, hex, 0);
        plat_file_close(f);
        ok = id.size == size && !strcmp(hex, sha);
    }
    fclose(m);
    return ok;
}

static void layout_overlay(int port_has, unsigned w, unsigned h, int wide) {
    const char *flag = cfg_get("TOTK_MOD_LAYOUT");
    if (!port_has || (flag && !strcmp(flag, "0"))) return;
    Overlay *o = NULL;
    for (size_t k = 0; k < noverlay; k++)
        if (overlays[k].mod && is_layout_archive(overlays[k].name)) o = &overlays[k];
    if (!o) return;
    const char *mod = mods_at(o->mod - 1)->name;
    char sha[65], shape[64], dir[2400], file[2600];
    PlatFile *f = open_read(o->path);
    if (!f) {
        rt_log("RomFS overlay: %s: cannot read %s; the mod's UI layout stays as it ships", mod, o->path);
        return;
    }
    sha_range(f, 0, o->size, sha, 0);
    plat_file_close(f);
    unsigned s[2] = {w, h};
    const char *suffix = "";
    if (wide) {
        cfg_shape_size(w, h, s);
        suffix = hud_suffix(w, h);
        snprintf(shape, sizeof shape, "%ux%u%s", s[0], s[1], suffix);
    } else {
        snprintf(shape, sizeof shape, "16x9");
    }
    need(snprintf(dir, sizeof dir, "%s/" LAYOUT_SUB "/%s/%.16s", rt_config()->profile, shape, sha) < (int)sizeof dir,
         "layout overlay path");
    if (layout_cached(dir, o->name, sha, file, sizeof file)) {
        PlatFile *r = open_read(file);
        need(r != NULL, "layout overlay file");
        Identity id = identity_of(r);
        plat_file_close(r);
        char *copy = strdup(file);
        need(copy != NULL, "overlay path copy");
        free(o->path);
        o->path = copy;
        o->size = id.size;
        o->id = id;
        rt_log("RomFS overlay: %s: its %s with the port's %s edits (%s)", mod, o->name,
               wide ? "60 fps and UI layout" : "60 fps", file);
        return;
    }
    // Not made yet: the generator writes dir for the next start. This start keeps the mod's file as it ships.
    char python[1024], script[1100], idir[2100], romfs[2200], size[32], version[8], key[160];
    if (!prepare_tools(python, sizeof python, script, sizeof script, idir, sizeof idir)) {
        rt_log("RomFS overlay: %s replaces the UI layout archive; its UI keeps the mod's own layout (no setup tools "
               "next to the game to add the port's edits: tools/make_romfs_patches.py --archive)", mod);
        return;
    }
    snprintf(version, sizeof version, "v%d", rt_game_version);
    snprintf(romfs, sizeof romfs, "%s/romfs", idir);
    snprintf(size, sizeof size, "%ux%u", s[0], s[1]);
    snprintf(key, sizeof key, LAYOUT_SUB "/%s/%.16s", shape, sha);
    const char *hud = *suffix ? cfg_value("TOTK_HUD_WIDTH") : "full";
    const char *argv[20] = {python, script, "--version", version, "--romfs", romfs, "--out", dir, "--background",
                            "--archive", o->path};
    int argc = 11;
    if (wide) argv[argc++] = "--aspect", argv[argc++] = size, argv[argc++] = "--hud", argv[argc++] = hud;
    argv[argc] = NULL;
    char parent[2400];
    snprintf(parent, sizeof parent, "%s/" LAYOUT_SUB "/%s", rt_config()->profile, shape);
    plat_file_mkdir_p(parent);
    int started = shape_spawn(argv, idir, key);
    rt_log("RomFS overlay: %s replaces the UI layout archive; %s the port's %s edits on it in the background for the "
           "next start (%s)", mod, started ? "making" : "could not start making", wide ? "60 fps and UI layout" : "60 fps",
           dir);
}

static void load_index(void) {
    char path[2100];
    index_path(path, sizeof path);
    snprintf(index_dir, sizeof index_dir, "%s", path);
    char *sep = plat_last_sep(index_dir);
    if (sep) *sep = 0;
    else strcpy(index_dir, ".");
    uint64_t sz = 0;
    index_bytes = plat_file_read(path, &sz);
    if (!index_bytes) rt_fatal("RomFS index %s missing (tools/build_game.py writes it next to totk.exe)", path);
    need(sz >= 24 && sz < (128 << 20), "index size");
    index_size = (size_t)sz;
    uint8_t d[32];
    char hex[65];
    rt_sha256(index_bytes, index_size, d);
    hex32(d, hex);
    if (strcmp(hex, ROMFS_INDEX_SHA256))
        rt_fatal("RomFS index %s has SHA-256 %s, this build expects %s (rebuild with tools/build_game.py)", path, hex,
                 ROMFS_INDEX_SHA256);
    need(!memcmp(index_bytes, "TOTKRFS1", 8), "index format");
    memcpy(&file_count, index_bytes + 8, 8);
    memcpy(&strings_offset, index_bytes + 16, 8);
    need(file_count == ROMFS_FILE_COUNT && file_count < 1000000 && strings_offset == 24 + file_count * 24 &&
         strings_offset < index_size, "index layout");
    const char *previous = NULL;
    for (uint64_t i = 0; i < file_count; i++) {
        Entry e = entry(i);
        need(e.offset <= ROMFS_IMAGE_SIZE && e.size <= ROMFS_IMAGE_SIZE - e.offset, "file bounds");
        need(e.name < index_size - strings_offset && e.len > 1 && e.len <= index_size - strings_offset - e.name,
             "name bounds");
        const char *name = entry_name(e);
        need(name[e.len - 1] == 0 && strlen(name) == e.len - 1 && (!previous || strcmp(previous, name) < 0),
             "sorted paths");
        previous = name;
    }
    rt_log("RomFS index %s: SHA-256 ok, %llu files, %zu bytes", path, (unsigned long long)file_count, index_size);
}

static void init_once(void *param) {
    (void)param;
#ifdef ROMFS_MISSING
    rt_fatal("this build has no RomFS: tools/build_game.py found no index.json in its --romfs directory");
#else
    double t0 = now_s();
    lw_begin(LW_FILES);
    load_index();
    const char *dir = rt_config()->romfs;
    need(snprintf(image_file, sizeof image_file, "%s/romfs.bin", dir) < (int)sizeof image_file, "image path");
    image = open_read(image_file);
    if (!image) rt_fatal("RomFS image %s missing; put romfs.bin into the romfs folder next to totk or set TOTK_ROMFS",
                         image_file);
    PlatFileId sz;
    need(plat_file_id(image, &sz), "image size");
    if (sz.size != ROMFS_IMAGE_SIZE)
        rt_fatal("RomFS image %s has %llu bytes, the index was built for %llu", image_file,
                 (unsigned long long)sz.size, (unsigned long long)ROMFS_IMAGE_SIZE);
    rt_log("RomFS image %s: size ok (%llu bytes)", image_file, (unsigned long long)ROMFS_IMAGE_SIZE);
    verify_image(index_dir);
    const char *mm = cfg_get("TOTK_ROMFS_MMAP");
    if (mm && strcmp(mm, "0")) {
        const void *v = plat_file_map(image);
        if (v) {
            image_map = v;
            rt_log("RomFS: mapped read path enabled");
        } else {
            rt_log("RomFS: mapping failed; using positional reads");
        }
    }
    overlay_init();
#ifdef _WIN32
    // Keep harmless page prefetching available even when the experimental
    // travel transition is disabled. The overlay itself is gated in
    // travel_overlay() by TOTK_TRAVEL_FAST.
    if (rt_game_version == 143)
        travel_prefetch_enabled = travel_prefetch_init(image, image_map);
#endif
    lw_end(LW_FILES);
    rt_log("RomFS ready: %llu files, %zu overlays, %zu added, %.2f s", (unsigned long long)file_count, noverlay,
           nadded, now_s() - t0);
#endif
    return;
}

void fs_init(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, init_once, NULL);
}

// ---- the RomFS interface (fs.h)
void fs_trace(const char *what, const char *path) {
    static double t0;
    if (!(rt_trace & RT_TRACE_FS)) return;
    if (!t0) t0 = now_s();
    rt_log("fs %8.3f %s %s", now_s() - t0, what, path ? path : "(null)");
}

uint64_t romfs_file_count(void) { return file_count; }

const char *romfs_entry(uint64_t i, uint64_t *offset, uint64_t *size) {
    if (i >= file_count) return NULL;
    Entry e = entry(i);
    if (offset) *offset = e.offset;
    if (size) *size = e.size;
    return entry_name(e);
}

const char *romfs_image_path(void) { return image_file; }

size_t romfs_overlay_count(void) { return noverlay; }

int romfs_patches_loaded(void) { return patches_loaded; }

const char *romfs_overlay(size_t k, const char **file, uint64_t *size, int *is_added) {
    if (k >= noverlay) return NULL;
    *file = overlays[k].path;
    *size = overlays[k].size;
    *is_added = overlays[k].index >= file_count;
    return overlays[k].name;
}

// The RomFS mount whose name path starts with ("<name>:"), copied into name; 0 when none.
static int mount_of(const char *path, char name[32]) {
    int found = 0;
    if (!path) return 0;
    plat_mutex_lock_shared(&lock);
    for (int k = 0; k < ROMFS_MOUNTS && !found; k++) {
        size_t n = strlen(mount_names[k]);
        if (n && !strncmp(path, mount_names[k], n) && path[n] == ':') found = 1, memcpy(name, mount_names[k], 32);
    }
    plat_mutex_unlock_shared(&lock);
    return found;
}

// RomFS file rel as the game reads it (an overlay that replaces it, else the image), for host code that reads game
// data of its own (stats.c, ach_sound.c): malloc'd, NULL when missing, unreadable or 16 MiB or more (logged with `why`).
void *romfs_load(const char *rel, size_t *n, const char *why) {
    Overlay *base;
    return file_count ? read_served(rel, &base, n, why) : NULL;
}

// Calls cb for every RomFS image path that starts with prefix, in index order (sorted). Files a mod adds are not listed.
void romfs_image_list(const char *prefix, void (*cb)(const char *rel, void *ctx), void *ctx) {
    size_t n = strlen(prefix);
    for (uint64_t i = lower(prefix); i < file_count; i++) {
        const char *name = entry_name(entry(i));
        if (strncmp(name, prefix, n)) break;
        cb(name, ctx);
    }
}

int romfs_owns(const char *path) {
    char name[32];
    return mount_of(path, name);
}

// The RomFS path of "<mount>:/<path>" on any RomFS mount (romfs_path.h romfs_path_relative), or NULL.
static const char *relative(const char *path) {
    char name[32];
    return mount_of(path, name) ? romfs_path_relative(name, path) : NULL;
}

// The RomFS folder path names, into out without a trailing '/': "" for the mount's root ("<mount>:/",
// "<mount>://"). 0 when path is on no RomFS mount or is no valid RomFS path.
static int folder_of(const char *path, char *out, size_t cap) {
    char name[32];
    if (!mount_of(path, name)) return 0;
    size_t n = strlen(name);
    if (path[n + 1] != '/') return 0;
    const char *p = path + n + 1;
    while (*p == '/') p++;
    size_t len = strlen(p);
    while (len && p[len - 1] == '/') len--;
    if (len >= cap) return 0;
    memcpy(out, p, len);
    out[len] = 0;
    return !len || romfs_path_valid_relative(out);
}

int romfs_handle(uint64_t h) { return h > ROMFS_HANDLE_BASE && h < ROMFS_HANDLE_BASE + NH; }

uint32_t romfs_mount(const char *name) {
    fs_init();
    if (!name || !romfs_path_valid_relative(name) || strlen(name) >= sizeof mount_names[0] || strchr(name, '/') ||
        strchr(name, ':'))
        return FS_R_INVALID;
    if (fs_host_mounted(name)) return FS_R_ALREADY_EXISTS;   // a storage mount has the name
    int slot = -1;
    plat_mutex_lock(&lock);
    for (int k = 0; k < ROMFS_MOUNTS; k++) {
        if (!strcmp(mount_names[k], name)) {   // mounted already: the game mounts "content" once, the probe twice
            plat_mutex_unlock(&lock);
            return 0;
        }
        if (!*mount_names[k] && slot < 0) slot = k;
    }
    // slot 0 is taken first and never freed (romfs_unmount), so the game's mount stays [0]
    if (slot < 0) rt_fatal("RomFS mount table full (%d names): %s", ROMFS_MOUNTS, name);
    strcpy(mount_names[slot], name);
    plat_mutex_unlock(&lock);
    rt_log("fs mount %s: -> RomFS", name);
    return 0;
}

// The first RomFS mount is the game's and stays: the run time never unmounted it, and its paths are opened on every
// thread. A mod's further names go at Unmount; their open handles stay valid (a handle names an index row, no mount).
int romfs_unmount(const char *name) {
    int found = 0, kept = 0;
    if (!name) return 0;
    plat_mutex_lock(&lock);
    for (int k = 0; k < ROMFS_MOUNTS && !found; k++)
        if (*mount_names[k] && !strcmp(mount_names[k], name)) {
            found = 1, kept = !k;
            if (k) *mount_names[k] = 0;
        }
    plat_mutex_unlock(&lock);
    if (found) rt_log("fs unmount %s (RomFS)%s", name, kept ? ": kept, the game's mount" : "");
    return found;
}

// The last OPEN_RING RomFS opens and what served each: the crash report names the files the game read just before it,
// and whether a mod gave them (#1421: a model file of a mod merge that probably did not load). One slot per open, a
// fixed 3.5 KiB, written without a lock: a crash report may read a slot that another thread is writing at that moment,
// and seq tells it to skip that one.
#define OPEN_RING 16
typedef struct { volatile int32_t seq; const char *who; char path[200]; } OpenNote;
static OpenNote open_ring[OPEN_RING];
static volatile int32_t open_count;

static void open_note(const char *p, uint32_t ov) {
    int32_t n = plat_inc32(&open_count);
    OpenNote *o = &open_ring[(uint32_t)(n - 1) % OPEN_RING];
    __atomic_store_n(&o->seq, 0, __ATOMIC_RELEASE);
    o->who = ov ? owner_name(&overlays[ov - 1]) : "game";
    snprintf(o->path, sizeof o->path, "%s", p);
    __atomic_store_n(&o->seq, n, __ATOMIC_RELEASE);
}

void romfs_crash_report(void) {
    int32_t n = plat_cas32(&open_count, 0, 0);
    if (!n) return;
    int32_t from = n > OPEN_RING ? n - OPEN_RING : 0;
    rt_logf("  RomFS opens: %d this run, the last %d (oldest first) with what served them:\n", n, n - from);
    for (int32_t i = from; i < n; i++) {
        const OpenNote *o = &open_ring[(uint32_t)i % OPEN_RING];
        if (__atomic_load_n(&o->seq, __ATOMIC_ACQUIRE) == i + 1) rt_logf("    %s (%s)\n", o->path, o->who);
    }
}

const char *romfs_handle_name(uint64_t h) {
    if (!romfs_handle(h)) return NULL;
    plat_mutex_lock_shared(&lock);
    uint64_t i = handles[h - ROMFS_HANDLE_BASE];
    plat_mutex_unlock_shared(&lock);
    if (!i--) return NULL;
    return i < file_count ? entry_name(entry(i)) : i - file_count < nadded ? added[i - file_count] : NULL;
}

uint32_t romfs_open(uint64_t *out, const char *path, int mode) {
    fs_trace("rom", path);
    if (!out || mode != FS_OPEN_READ) return FS_R_UNSUPPORTED_OPEN;
    const char *p = relative(path);
    if (!p) return FS_R_PATH_NOT_FOUND;
    uint64_t i = file_index(p);
    if (i == UINT64_MAX) return FS_R_PATH_NOT_FOUND;
    uint32_t ov = overlay_slot(i);
    PlatFile *f = NULL;
    if (ov) {
        const Overlay *o = &overlays[ov - 1];
        f = open_read(o->path);
        Identity id;
        if (f) id = identity_of(f);
        if (!f || memcmp(&id, &o->id, sizeof id))
            rt_fatal("RomFS overlay %s is missing or changed since the start check (restart the game)", o->path);
    }
    // The handle keeps its sound category (audio_cat.c) even while the volume settings are at 100, so a stream opened
    // before a setting moves is classified by its later reads. A stream may start reading past its header (the
    // header came with the BARS bank), so the coefficients are taken from the image here.
    int cat = audio_cat_from_path(p);
    if (cat != AUDIO_CAT_UNKNOWN && !ov && image_map && audio_cat_active()) {
        Entry e = entry(i);
        if (e.size >= 0x40) audio_cat_scan_bwav(image_map + e.offset, e.size < 4096 ? e.size : 4096, cat);
    }
    plat_mutex_lock(&lock);
    for (unsigned j = 1; j < NH; j++)
        if (!handles[j]) {
            handles[j] = i + 1;
            handle_ovl[j] = ov;
            handle_file[j] = f;
            handle_audio_cat[j] = (uint8_t)cat;
            *out = ROMFS_HANDLE_BASE + j;
            plat_mutex_unlock(&lock);
            open_note(p, ov);
            return 0;
        }
    plat_mutex_unlock(&lock);
    rt_fatal("RomFS file handle table full (%d)", NH);
}

// The handle's index row (an added file's is empty: its bytes are all in its overlay), and where its bytes come from:
// the overlay file, or the original's range of the image.
static int handle_source(uint64_t h, PlatFile **f, uint64_t *base, uint64_t *size, uint64_t *index) {
    if (!romfs_handle(h)) return 0;
    uint64_t j = h - ROMFS_HANDLE_BASE;
    plat_mutex_lock_shared(&lock);
    uint64_t i = handles[j];
    uint32_t ov = handle_ovl[j];
    PlatFile *of = handle_file[j];
    plat_mutex_unlock_shared(&lock);
    if (!i) return 0;
    if (index) *index = i - 1;
    if (ov) {
        *f = of;
        *base = 0;
        *size = overlays[ov - 1].size;
    } else {
        Entry e = entry(i - 1);
        *f = image;
        *base = e.offset;
        *size = e.size;
    }
    return 1;
}

uint32_t romfs_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) {
    PlatFile *f;
    uint64_t base, fsize, index;
    if (!out || offset < 0 || !handle_source(h, &f, &base, &fsize, &index)) return FS_R_INVALID;
    if ((uint64_t)offset > fsize || (!buffer && size)) return FS_R_INVALID;
    uint64_t n = size < fsize - (uint64_t)offset ? size : fsize - (uint64_t)offset, done = 0;
#ifdef _WIN32
    if (travel_prefetch_enabled && n) travel_prefetch_read(index);
#endif
    if (f == image && image_map) {
        memcpy(buffer, image_map + base + (uint64_t)offset, (size_t)n);
        done = n;
    }
    while (done < n) {
        uint32_t chunk = n - done > READ_CHUNK ? READ_CHUNK : (uint32_t)(n - done);
        int64_t r = read_at(f, (uint8_t *)buffer + done, chunk, base + (uint64_t)offset + done);
        if (r <= 0) rt_fatal("RomFS read failure at %#llx", (unsigned long long)(base + offset + done));
        done += (uint64_t)r;
    }
    *out = done;
    uint64_t j = h - ROMFS_HANDLE_BASE;
    if (handle_audio_cat[j] != AUDIO_CAT_UNKNOWN && done && audio_cat_active()) {
        if (offset == 0) audio_cat_scan_bwav(buffer, done, handle_audio_cat[j]);
        audio_cat_tag_range((uint64_t)(uintptr_t)buffer, done, handle_audio_cat[j]);
    }
    return 0;
}

uint32_t romfs_size(int64_t *out, uint64_t h) {
    PlatFile *f;
    uint64_t base, size;
    if (!out || !handle_source(h, &f, &base, &size, NULL)) return FS_R_INVALID;
    *out = (int64_t)size;
    return 0;
}

void romfs_close(uint64_t h) {
    if (!romfs_handle(h))
        rt_fatal("RomFS: close of invalid file handle %#llx", (unsigned long long)h);
    uint64_t j = h - ROMFS_HANDLE_BASE;
    // Validate and free under one lock so concurrent closes of the same handle cannot both pass.
    plat_mutex_lock(&lock);
    if (!handles[j]) {
        plat_mutex_unlock(&lock);
        rt_fatal("RomFS: close of invalid file handle %#llx", (unsigned long long)h);
    }
    PlatFile *of = handle_ovl[j] ? handle_file[j] : NULL;
    handles[j] = 0;
    handle_ovl[j] = 0;
    handle_file[j] = NULL;
    handle_audio_cat[j] = 0;
    plat_mutex_unlock(&lock);
    if (of) plat_file_close(of);
}

// A path with a trailing '/' names a folder only; the mount's root ("<mount>:/") is a folder.
uint32_t romfs_entry_type(int *out, const char *path) {
    if (!out) return FS_R_INVALID;
    const char *p = relative(path);
    if (p && file_index(p) != UINT64_MAX) {
        *out = FS_ENTRY_FILE;
        return 0;
    }
    char dir[4096];
    if (!folder_of(path, dir, sizeof dir - 1)) return FS_R_PATH_NOT_FOUND;
    size_t n = strlen(dir);
    dir[n] = '/', dir[n + 1] = 0;
    if (!n || folder_exists(dir)) {
        *out = FS_ENTRY_DIRECTORY;
        return 0;
    }
    return FS_R_PATH_NOT_FOUND;
}

// ---- folder listings (romfs_list), made from the sorted index and the sorted added files at each OpenDirectory
typedef struct { const char *name; uint64_t size; } Child;
typedef struct { Child *e; size_t n, cap; } Children;

static void child_add(Children *c, const char *name, uint64_t size) {
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 64;
        c->e = realloc(c->e, c->cap * sizeof *c->e);
        need(c->e != NULL, "RomFS folder listing");
    }
    c->e[c->n++] = (Child){name, size};
}

static int child_order(const void *a, const void *b) { return strcmp(((const Child *)a)->name, ((const Child *)b)->name); }

// RomFS path p (index row or added file i) under the folder prefix of n bytes: a file right under the folder goes to
// files with the size it is served with (the overlay's when one replaces or adds it), the first component of a deeper
// path to dirs as a malloc'd copy, once per run of equal components (paths that share it are adjacent when sorted).
static void child_of(const char *p, uint64_t i, size_t n, Children *dirs, Children *files, const char **last,
                     size_t *last_n) {
    const char *rest = p + n, *slash = strchr(rest, '/');
    if (!slash) {
        uint32_t ov = overlay_slot(i);
        child_add(files, rest, ov ? overlays[ov - 1].size : entry(i).size);
        return;
    }
    size_t len = (size_t)(slash - rest);
    if (*last && *last_n == len && !memcmp(*last, rest, len)) return;
    *last = rest, *last_n = len;
    char *name = malloc(len + 1);
    need(name != NULL, "RomFS folder listing");
    memcpy(name, rest, len);
    name[len] = 0;
    child_add(dirs, name, 0);
}

uint32_t romfs_list(const char *path, int (*cb)(const char *name, int kind, uint64_t size, void *ctx), void *ctx) {
    char pre[4096];
    if (!folder_of(path, pre, sizeof pre - 1)) return FS_R_PATH_NOT_FOUND;
    size_t n = strlen(pre);
    if (n) pre[n++] = '/', pre[n] = 0;
    // a file or a missing folder: the sdk's RomFsFileSystem::DoOpenDirectory answers both with path not found
    if (n && !folder_exists(pre)) return FS_R_PATH_NOT_FOUND;
    Children dirs = {0}, files = {0};
    const char *last = NULL;
    size_t last_n = 0;
    for (uint64_t i = lower(pre); i < file_count; i++) {
        const char *p = entry_name(entry(i));
        if (strncmp(p, pre, n)) break;
        child_of(p, i, n, &dirs, &files, &last, &last_n);
    }
    last = NULL;
    for (size_t k = added_lower(pre); k < nadded && !strncmp(added[k], pre, n); k++)
        child_of(added[k], file_count + k, n, &dirs, &files, &last, &last_n);
    // the RomFS's folders and the added files' may share a name: sorted, a name given twice is adjacent. Folders come
    // first, as the sdk's RomFS directory reads them (RomFsFileSystem::DoOpenDirectory's directory, its read).
    if (dirs.n) qsort(dirs.e, dirs.n, sizeof *dirs.e, child_order);
    if (files.n) qsort(files.e, files.n, sizeof *files.e, child_order);
    int go = 1;
    for (size_t k = 0; k < dirs.n && go; k++)
        if (!k || strcmp(dirs.e[k].name, dirs.e[k - 1].name)) go = cb(dirs.e[k].name, PLAT_FS_DIR, 0, ctx);
    for (size_t k = 0; k < files.n && go; k++) go = cb(files.e[k].name, PLAT_FS_FILE, files.e[k].size, ctx);
    for (size_t k = 0; k < dirs.n; k++) free((void *)dirs.e[k].name);
    free(dirs.e);
    free(files.e);
    return 0;
}

// ---- overrides
// nn::Result nn::fs::MountRom(const char *name, void *cache, size_t cache_size)
static void ov_mount_rom(Cpu *c) {
    uint32_t r = romfs_mount(arg_p(c, 0));
    if (r) fs_failed(c, "MountRom", arg_p(c, 0), r, 0);
    ret_x(c, r);
}
// nn::Result nn::fs::MountRom(const char *name): the same without a cache buffer (the sdk runs one mount routine)
static void ov_mount_rom_nocache(Cpu *c) {
    uint32_t r = romfs_mount(arg_p(c, 0));
    if (r) fs_failed(c, "MountRom", arg_p(c, 0), r, 0);
    ret_x(c, r);
}
// nn::Result nn::fs::QueryMountRomCacheSize(size_t *out): no cache needed, the host reads the image directly
static void ov_query_cache(Cpu *c) {
    uint64_t *out = arg_p(c, 0);
    if (out) *out = 0;
    ret_x(c, out ? 0 : FS_R_INVALID);
}
// void nn::fs::InitializeForApplication(): SDK-internal; opens the index instead of the fs service session
static void ov_initialize(Cpu *c) {
    (void)c;
    fs_init();
}

HOST_OVERRIDE("_ZN2nn2fs8MountRomEPKcPvm", ov_mount_rom);
HOST_OVERRIDE("_ZN2nn2fs8MountRomEPKc", ov_mount_rom_nocache);
HOST_OVERRIDE("_ZN2nn2fs22QueryMountRomCacheSizeEPm", ov_query_cache);
HOST_OVERRIDE("_ZN2nn2fs24InitializeForApplicationEv", ov_initialize);
