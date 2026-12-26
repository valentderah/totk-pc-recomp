// Adapted from MacNativeGames games/totk/runtime/fs_host.c @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors); the probe follows MacNativeGames' romfs.c runtime_fs_probe and fs_host.c runtime_save_probe.
// nn::fs host implementation of the functions main imports. RomFS paths and
// handles go to the read-only backend (romfs.c); save, temporary and cache storage are host directories under the
// profile directory (rt_config()->profile, default build/profile):
//
//   <profile>/save/<uid hi><uid lo>/   committed application save data, created on first use as the system launcher
//                                      does for titles that declare save data
//   <profile>/save-tx/                 the save mount's working copy and Commit's staging (section "save
//                                      transactions")
//   <profile>/save-backup/<time>/      the three committed saves before the current one
//   <profile>/temp/                    emptied at start
//   <profile>/cache/<index>/           cache storage
//   <profile>/sdcard/                  the SD card a mod plugin mounts (MountSdCard, under any mount name: Zonai
//                                      Fieldworks keeps its settings and logs there); the game never mounts it
//
// The save mount is journaled as on Horizon: changes go to a working copy and become the committed save atomically at
// Commit; a crash or an Unmount before Commit leaves the previous committed save. Commit returns at once and the copy
// runs on a background thread (section "save transactions"); fs_save_flush lets the exit paths wait for it. Paths are
// UTF-8 (platform.h plat_fs_*).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fs.h"
#include "cfg.h"
#include "sha256.h"
#include "host.h"
#include "platform/platform.h"
#include "romfs_path.h"

#define TOTK_APPLICATION_ID 0x0100f2c0115b6000ull
#define FILE_BASE 0x200000000ull
#define DIR_BASE 0x300000000ull
#define NFILES 1024
#define NDIRS 256
#define NMOUNTS 16
#define PATH_CAP 1100

// M_SAVE: the working copy; M_SAVE_RO: the committed save; M_SDCARD: <profile>/sdcard
enum { M_FREE, M_SAVE, M_TEMP, M_CACHE, M_SAVE_RO, M_SDCARD };

typedef struct { int kind; char name[32]; char root[1024]; } Mount;
typedef struct { PlatFile *h; int mode, save; } File;   // h NULL = free; save: on a save-data mount
typedef struct { char *name; int kind; uint64_t size; } Listed;
typedef struct { Listed *e; int n, next, mode, used; } Dir;   // the directory's entries at open; used 0 = free

static Mount mounts[NMOUNTS];
static File files[NFILES];
static Dir dirs[NDIRS];
static PlatMutex lock = PLAT_MUTEX_INIT;
static char profile[1024], save_root[1100], work_root[1100];
static volatile int32_t storage_ready;

static void need(int c, const char *m) {
    if (!c) rt_fatal("fs: %s", m);
}

// ---- directory listings: every entry but "." and "..", taken whole before the caller changes the directory.
typedef struct { Listed *e; int n, cap; } Listing;

static int listing_add(const char *name, int kind, uint64_t size, void *ctx) {
    Listing *l = ctx;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 16;
        l->e = realloc(l->e, (size_t)l->cap * sizeof *l->e);
        need(l->e != NULL, "directory listing");
    }
    l->e[l->n].name = strdup(name);
    need(l->e[l->n].name != NULL, "directory listing");
    l->e[l->n].kind = kind, l->e[l->n].size = size;
    l->n++;
    return 1;
}

static int list_dir(const char *dir, Listing *l) {
    *l = (Listing){0};
    return plat_fs_list(dir, listing_add, l);
}

static void listing_free(Listed *e, int n) {
    for (int i = 0; i < n; i++) free(e[i].name);
    free(e);
}

// dir/name in a malloc'd string.
static char *join(const char *dir, const char *name) {
    size_t n = strlen(dir), k = strlen(name);
    char *p = malloc(n + k + 2);
    need(p != NULL, "path allocation");
    memcpy(p, dir, n);
    p[n] = '/';
    memcpy(p + n + 1, name, k + 1);
    return p;
}

// Save in progress: a save-data file open for writing, or save data changed in the last 3 s and not committed yet
// (TotK writes a slot's files back to back and then commits; between the files nothing is open for a moment).
static volatile int32_t save_writers, save_dirty;
static volatile int64_t save_changed_ns;
static void save_wait_commit(void);
static void save_touched(void) {
    save_wait_commit();   // every change to save data comes here first: none lands in a commit's snapshot
    plat_xchg64(&save_changed_ns, (int64_t)plat_now_ns());
    plat_xchg32(&save_dirty, 1);
}
int fs_save_busy(void) {
    if (plat_cas32(&save_writers, 0, 0) > 0) return 1;
    return plat_cas32(&save_dirty, 0, 0) &&
           plat_now_ns() - (uint64_t)plat_cas64(&save_changed_ns, 0, 0) < 3000000000ull;
}

// ---- host directories
static int make_dir(const char *p) {
    int e = plat_fs_mkdir(p);
    return !e || (e == PLAT_FS_EXISTS && plat_fs_kind(p) == PLAT_FS_DIR);
}

// p and every missing parent.
static void make_dirs(const char *p) {
    char buf[1100];
    need(snprintf(buf, sizeof buf, "%s", p) < (int)sizeof buf, "profile path");
    for (char *q = buf + 1; *q; q++)
        if ((*q == '/' || *q == '\\') && q[-1] != ':') {
            char c = *q;
            *q = 0;
            make_dir(buf);
            *q = c;
        }
    if (!make_dir(buf)) rt_fatal("fs: cannot create directory %s", buf);
}

// The first path remove_tree could not delete and the OS error code, for the message of a fatal.
static char remove_failed[1100];
static int remove_error;
static void remove_note(const char *path) {
    if (*remove_failed) return;
    snprintf(remove_failed, sizeof remove_failed, "%s", path);
    remove_error = plat_fs_os_error();
}

// Remove a directory tree; a link (symbolic link, junction) is removed as a link, never followed. 0 also when
// nothing is there.
static int remove_tree(const char *path) {
    int kind = plat_fs_kind(path);
    if (kind == PLAT_FS_MISSING) return 0;
    if (kind == PLAT_FS_FILE) {
        if (!plat_fs_unlink(path)) return 0;
        remove_note(path);
        return -1;
    }
    if (kind == PLAT_FS_LINK) {   // a link to a file goes by unlink, a link to a directory by rmdir
        if (!plat_fs_unlink(path) || !plat_fs_rmdir(path)) return 0;
        remove_note(path);
        return -1;
    }
    int bad = 0;
    if (kind == PLAT_FS_DIR) {
        Listing l;
        list_dir(path, &l);
        for (int i = 0; i < l.n; i++) {
            char *child = join(path, l.e[i].name);
            bad |= remove_tree(child);
            free(child);
        }
        listing_free(l.e, l.n);
    }
    if (plat_fs_rmdir(path)) {
        remove_note(path);
        bad |= -1;
    }
    return bad;
}

// remove_tree, tried again every 50 ms for up to 2 s while another process (the previous run still exiting, a virus
// scanner, a sync client) holds a file in the tree. The failing path and its OS error stay in remove_failed.
#define MOVE_TRIES 40   // 2 s, also move_dir's
static int remove_tree_retry(const char *path) {
    for (int i = 0;; i++) {
        *remove_failed = 0;
        if (!remove_tree(path)) return 0;
        if (i == MOVE_TRIES) return -1;
        plat_sleep_ms(50);
    }
}

// ---- save transactions
// The save mount's root is a working copy, made from the newest save when the first save mount appears. Commit copies
// it to a staging directory, which a rename makes a finished commit, and swaps that in for the committed save:
//
//   <profile>/save/<uid>/          committed save: what the next start loads when no finished commit waits
//   <profile>/save-tx/work/        working copy, the save mount's root; deleted at the last Unmount and at start
//                                  (work-<n> in a run that could not delete the one before)
//   <profile>/save-tx/new/         Commit's staging copy of the working copy
//   <profile>/save-tx/ready-<n>/   a finished commit not swapped in yet: the newest save
//   <profile>/save-tx/old/         the committed save a Commit replaced, on its way to save-backup
//
// Commit: (1) copy work to new and flush every file (FlushFileBuffers) and directory, a file equal to the newest
// save's as a hard link to it; (2) rename new to ready-<n>, the commit point, and delete the ready-<n> it supersedes;
// (3) rename save/<uid> to old; (4) rename ready-<n> to save/<uid>; (5) move old to save-backup/<UTC time> and keep
// the newest three. Every rename is durable (plat_fs_rename). Windows refuses (3) while any file under save/<uid> is
// open, in this or another process (a virus scanner, Explorer's preview, a sync tool), and a folder an elevated run
// made can refuse it too. ready-<n> then stays the newest save: later working copies are made from it, and the next
// Commit and the next start try (3) to (5) again. The game's Commit returns 0 once the steps are queued; a thread runs
// them (95-135 ms on the game thread before, in the 1.4.3 fight save) while every change to the working copy waits in
// save_touched, and Unmount and the next Commit wait too. A crash in that time loses this Commit only, and a failed
// one is logged instead of returned. The recovery rule at start (save_recover):
//   new present          an unfinished copy: deleted (rollback). An older build renamed save/<uid> away before its
//                        finished copy: with save/<uid> and ready-<n> absent, new is that copy and becomes save/<uid>;
//   ready-<n> present    the highest n is the newest save and (3) to (5) run (roll forward); the others are deleted;
//   save/<uid> absent    with no ready-<n> either, old goes back to save/<uid>.
// Then old, if present, goes to save-backup, and work (changes no Commit took) is deleted.
#define SAVE_BACKUPS 3
#define COPY_CHUNK (1u << 20)

static char tx_root[1100], backup_root[1100], new_root[1100], old_root[1100];
static char ready_root[1100];   // the newest finished commit not swapped in, empty when none
static unsigned ready_seq;      // the highest ready-<n> this run made or found
static Listing superseded;      // older ready directories to remove before swapping in ready_root
static PlatMutex tx_lock = PLAT_MUTEX_INIT;   // taken before lock, never inside it
static int save_mounts;                  // M_SAVE mounts: the working copy exists while this is above 0

// Probe hook: Commit stops at its tx_crash_at-th step (from 1) and leaves the disk as a process killed there would.
static int tx_crash_at, tx_step, tx_dead;
static int crashed(void) {
    if (tx_crash_at && ++tx_step == tx_crash_at) tx_dead = 1;
    return tx_dead;
}

static int exists(const char *p) { return plat_fs_kind(p) != PLAT_FS_MISSING; }

// Rename a directory, durably; retried every 50 ms, tries times in all, while another process (a virus scanner, the
// indexer) holds a file in it. 0 on success.
static int move_dir(const char *from, const char *to, int tries) {
    for (int i = 0; i < tries; i++) {
        int e = plat_fs_rename(from, to, 1);
        if (!e) return 0;
        if (e != PLAT_FS_BUSY) return -1;
        plat_sleep_ms(50);
    }
    return -1;
}

// Copy one file; the source may be open for writing (a save file the game has not closed). 0 on success.
static int copy_file(const char *src, const char *dst, int durable, uint64_t *bytes) {
    PlatFile *in = plat_fs_open(src, 0, NULL);
    if (!in) return -1;
    PlatFile *out = plat_fs_create(dst, NULL);
    if (!out) {
        plat_file_close(in);
        return -1;
    }
    uint8_t *buf = malloc(COPY_CHUNK);
    need(buf != NULL, "copy buffer");
    int ok = 1;
    for (uint64_t at = 0;;) {
        int64_t got = plat_file_pread(in, buf, COPY_CHUNK, at);
        if (got < 0) ok = 0;
        if (!ok || !got) break;
        if (plat_file_pwrite(out, buf, (uint32_t)got, at) != got) ok = 0;
        if (!ok) break;
        at += (uint64_t)got;
        *bytes += (uint64_t)got;
    }
    if (ok && durable) ok = plat_file_fsync(out);
    free(buf);
    plat_file_close(in);
    plat_file_close(out);
    return ok ? 0 : -1;
}

// Whether files a and b hold the same bytes; 0 when either cannot be read.
static int same_file(const char *a, const char *b) {
    PlatFile *h[2] = {plat_fs_open(a, 0, NULL), plat_fs_open(b, 0, NULL)};
    PlatFileId ia, ib;
    int same = h[0] && h[1] && plat_file_id(h[0], &ia) && plat_file_id(h[1], &ib) && ia.size == ib.size;
    uint8_t *buf = same ? malloc(2 * (size_t)COPY_CHUNK) : NULL;
    if (same) need(buf != NULL, "compare buffer");
    for (uint64_t at = 0; same;) {
        int64_t ga = plat_file_pread(h[0], buf, COPY_CHUNK, at), gb = plat_file_pread(h[1], buf + COPY_CHUNK, COPY_CHUNK, at);
        if (ga < 0 || ga != gb || memcmp(buf, buf + COPY_CHUNK, (size_t)ga)) same = 0;
        else if (!ga) break;
        at += (uint64_t)ga;
    }
    free(buf);
    for (int i = 0; i < 2; i++)
        if (h[i]) plat_file_close(h[i]);
    return same;
}

// The folder of the save (slot_00 ...) whose file the running commit wrote first, for quick save (fs_save_commits):
// note_changed takes the first path component under new_root of each file copy_tree copies instead of linking. Only a
// slot counts: photos written since the last commit (album/) come before the slots in the listing.
static char changed_slot[64], last_slot[64];
static uint32_t commits;   // commits that changed a file, under tx_lock
static void note_changed(const char *dst) {
    size_t n = strlen(new_root);
    if (changed_slot[0] || !n || strncmp(dst, new_root, n) || dst[n] != '/') return;
    const char *rel = dst + n + 1, *sl = strchr(rel, '/');
    if (strncmp(rel, "slot_", 5)) return;
    size_t len = sl ? (size_t)(sl - rel) : sizeof changed_slot;
    if (len < sizeof changed_slot) memcpy(changed_slot, rel, len), changed_slot[len] = 0;
}

// Copy the tree src to dst, which must not exist; links are skipped. durable: every file is flushed, and every
// directory as far as the file system allows. base (or NULL): the committed save; a file whose bytes equal base's file
// at the same path becomes a hard link to it instead of a copy (*nlinked), as committed files are never written in
// place (the game writes the working copy). A save commit then writes the 3-4 files of the slot the game saved instead
// of all 82 (300-380 ms of flushes on the game thread). 0 on success.
static int copy_tree(const char *src, const char *dst, const char *base, int durable, int *nfiles, int *nlinked,
                     uint64_t *bytes) {
    if (plat_fs_mkdir(dst)) return -1;
    Listing l;
    if (list_dir(src, &l)) return -1;
    int bad = 0;
    for (int i = 0; i < l.n && !bad; i++) {
        if (l.e[i].kind == PLAT_FS_LINK) continue;
        char *s = join(src, l.e[i].name), *d = join(dst, l.e[i].name);
        char *b = base ? join(base, l.e[i].name) : NULL;
        if (b && !exists(b)) free(b), b = NULL;
        if (l.e[i].kind == PLAT_FS_DIR) bad = copy_tree(s, d, b, durable, nfiles, nlinked, bytes);
        else {
            if (b && same_file(s, b) && !plat_fs_link(b, d)) bad = 0, ++*nlinked;
            else bad = copy_file(s, d, durable, bytes), note_changed(d);
            *nfiles += !bad;
            if (!bad && durable && crashed()) bad = -1;
        }
        free(s);
        free(d);
        free(b);
    }
    listing_free(l.e, l.n);
    if (!bad && durable) plat_fs_sync_dir(dst);
    return bad;
}

static int listed_cmp(const void *a, const void *b) {
    return strcmp(((const Listed *)a)->name, ((const Listed *)b)->name);
}

// Whether paths a and b are one file (hard links of it).
static int same_inode(const char *a, const char *b) {
    PlatFile *h[2] = {plat_fs_open(a, 0, NULL), plat_fs_open(b, 0, NULL)};
    PlatFileId ia, ib;
    int same = h[0] && h[1] && plat_file_id(h[0], &ia) && plat_file_id(h[1], &ib) && ia.volume == ib.volume &&
               ia.file_id == ib.file_id;
    for (int i = 0; i < 2; i++)
        if (h[i]) plat_file_close(h[i]);
    return same;
}

// Whether tree a holds the names and kinds of tree b and each file of it as a hard link: what copy_tree makes from a
// working copy whose every file equals base's.
static int same_tree(const char *a, const char *b) {
    Listing la, lb;
    int ea = list_dir(a, &la), eb = list_dir(b, &lb);
    int same = !ea && !eb && la.n == lb.n;
    if (same) {
        qsort(la.e, (size_t)la.n, sizeof *la.e, listed_cmp);
        qsort(lb.e, (size_t)lb.n, sizeof *lb.e, listed_cmp);
    }
    for (int i = 0; same && i < la.n; i++) {
        same = !strcmp(la.e[i].name, lb.e[i].name) && la.e[i].kind == lb.e[i].kind && la.e[i].kind != PLAT_FS_LINK;
        if (!same) break;
        char *pa = join(a, la.e[i].name), *pb = join(b, lb.e[i].name);
        same = la.e[i].kind == PLAT_FS_DIR ? same_tree(pa, pb) : same_inode(pa, pb);
        free(pa);
        free(pb);
    }
    listing_free(la.e, la.n);
    listing_free(lb.e, lb.n);
    return same;
}

// Only rotate names the game generates. A player's "1-before-update" or a renamed backup ending in
// "-manual" must neither set the next timestamp nor be recursively deleted as an old backup.
static int backup_name(const char *s) {
    const char *digits = "0123456789";
    if (strspn(s, digits) != 8 || s[8] != '-' || strspn(s + 9, digits) != 6 || s[15] != '-' ||
        strspn(s + 16, digits) != 3) return 0;
    int year, month, day, hour, minute, second;
    if (sscanf(s, "%4d%2d%2d-%2d%2d%2d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    if (!year || month < 1 || month > 12 || day < 1 || day > days[month] + (month == 2 && leap) ||
        hour > 23 || minute > 59 || second > 59) return 0;
    if (!s[19]) return 1;
    // Collisions use -001, -002, ...; older builds used -1, -2, ...
    if (s[19] != '-' || !s[20]) return 0;
    const char *suffix = s + 20;
    size_t n = strspn(suffix, digits);
    // Leave oversized counters alone. Eighteen digits leave room for the increment in rotate_backup.
    return !suffix[n] && n <= 18 && (suffix[0] != '0' || (n == 3 && strcmp(suffix, "000")));
}

// Only called on validated names. Order equal timestamps by collision number: -1000 follows -999,
// and older unpadded numbers such as -9 precede -010.
static unsigned long long backup_number(const char *name) {
    return name[19] ? strtoull(name + 20, NULL, 10) : 0;
}

static int backup_cmp(const void *a, const void *b) {
    int cmp = strncmp(a, b, 19);
    if (cmp) return cmp;
    unsigned long long x = backup_number(a), y = backup_number(b);
    return x == y ? strcmp(a, b) : x < y ? -1 : 1;
}

// A restored archive can contain more than 64 backups. Include every valid name when picking the newest
// and pruning, regardless of the order the filesystem returns them in.
typedef char BackupName[48];
static BackupName *backup_names(int *count) {
    Listing l;
    list_dir(backup_root, &l);
    BackupName *names = calloc((size_t)l.n + 1, sizeof *names);
    need(names != NULL, "save backup names");
    int n = 0;
    for (int i = 0; i < l.n; i++)
        if (l.e[i].kind == PLAT_FS_DIR && backup_name(l.e[i].name))
            strcpy(names[n++], l.e[i].name);
    listing_free(l.e, l.n);
    qsort(names, (size_t)n, sizeof *names, backup_cmp);
    *count = n;
    return names;
}

// Move old to save-backup/<UTC time> and delete all backups but the newest SAVE_BACKUPS. The name always sorts after
// every existing one: a commit in the same millisecond as the newest backup (or after the clock went back) takes its
// time and the next -NNN suffix. A name that sorted lower would be the first one pruned, losing the backup just made.
static void rotate_backup(void) {
    if (!exists(old_root)) return;
    int n;
    BackupName *names = backup_names(&n);
    uint64_t ns = plat_unix_time_ns();
    struct tm t;
    plat_gmtime((int64_t)(ns / 1000000000u), &t);
    char name[48];
    snprintf(name, sizeof name, "%04d%02d%02d-%02d%02d%02d-%03u", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
             t.tm_hour, t.tm_min, t.tm_sec, (unsigned)(ns / 1000000u % 1000u));
    if (n && strcmp(name, names[n - 1]) <= 0) {
        const char *newest = names[n - 1];
        snprintf(name, sizeof name, "%.19s-%03llu", newest, backup_number(newest) + 1);
    }
    char *dst = join(backup_root, name);
    if (move_dir(old_root, dst, MOVE_TRIES)) {
        rt_log("fs: cannot move the replaced save to save-backup; deleted");
        remove_tree(old_root);
    }
    free(dst);
    free(names);
    names = backup_names(&n);
    for (int i = 0; i + SAVE_BACKUPS < n; i++) {
        char *p = join(backup_root, names[i]);
        remove_tree(p);
        free(p);
    }
    free(names);
}

// The newest save: the finished commit waiting to be swapped in, else the committed save.
static const char *newest_save(void) { return *ready_root ? ready_root : save_root; }

// Steps (3) to (5): swap the finished commit ready_root in for the committed save. 0 on success; on failure
// ready_root stays the newest save. (3) is tried for 200 ms only: the commit is safe in ready_root, the next Commit
// or start tries again, and the game's next change to its save data waits for this one.
#define SWAP_TRIES 4
static int swap_in(void) {
    if (!*ready_root) return 0;
    // If cleanup leaves even part of an older ready directory, recovery would pick it once ready_root moved away.
    while (superseded.n) {
        char *path = superseded.e[superseded.n - 1].name;
        if (remove_tree(path)) {
            rt_log("fs: cannot remove superseded save %s; the newest save waits in %s", path, ready_root);
            return -1;
        }
        free(path);
        superseded.n--;
    }
    free(superseded.e);
    superseded = (Listing){0};
    rotate_backup();   // an old left by a failed (5): (3) needs its name
    if (exists(save_root) && move_dir(save_root, old_root, SWAP_TRIES)) {
        char why[512];
        plat_fs_busy_reason(save_root, why, sizeof why);
        rt_log("fs: save commit: the committed save cannot be replaced (%s); the commit waits in %s and the next "
               "Commit or start retries", *why ? why : "a file in it is in use", ready_root);
        return -1;
    }
    if (crashed()) return -1;
    if (move_dir(ready_root, save_root, MOVE_TRIES)) {
        rt_log("fs: save commit: cannot move the finished commit to the committed save; it waits in %s", ready_root);
        move_dir(old_root, save_root, MOVE_TRIES);   // else save/<uid> stays absent and the next start rolls forward
        return -1;
    }
    *ready_root = 0;
    if (crashed()) return -1;
    rotate_backup();
    return 0;
}

// The number n of a "ready-<n>" name, 0 for any other name.
static unsigned ready_number(const char *name) {
    char *end;
    if (strncmp(name, "ready-", 6) || name[6] < '0' || name[6] > '9') return 0;
    unsigned long n = strtoul(name + 6, &end, 10);
    return *end || n > 0xffffffffu ? 0 : (unsigned)n;
}

// Startup: the newest finished commit into ready_root; the older ones, which it supersedes, are deleted.
static void ready_scan(void) {
    Listing l;
    list_dir(tx_root, &l);
    *ready_root = 0, ready_seq = 0;
    for (int i = 0; i < l.n; i++)
        if (l.e[i].kind == PLAT_FS_DIR && ready_number(l.e[i].name) > ready_seq) ready_seq = ready_number(l.e[i].name);
    // Queue the deletions for swap_in so a failed removal keeps the newest commit in place.
    for (int i = 0; i < l.n; i++) {
        unsigned n = l.e[i].kind == PLAT_FS_DIR ? ready_number(l.e[i].name) : 0;
        char *p = n ? join(tx_root, l.e[i].name) : NULL;
        if (n == ready_seq && p) snprintf(ready_root, sizeof ready_root, "%s", p);
        else if (p) listing_add(p, PLAT_FS_DIR, 0, &superseded);
        free(p);
    }
    listing_free(l.e, l.n);
}

// Startup: delete the last run's working copy and any older work-<n> leftovers that can go now. If Windows refuses to
// remove one (for example OS error 5 from a prior elevated run or a file held by another program), leave it for a later
// start and work in save-tx/work-<n> instead of ending the game (adapted from mkw-recomp runtime/sdk/fs/fs_host.c, MIT).
static int work_clear(void) {
    Listing l;
    list_dir(tx_root, &l);
    for (int i = 0; i < l.n; i++)
        if (l.e[i].kind == PLAT_FS_DIR && !strncmp(l.e[i].name, "work-", 5)) {
            char *p = join(tx_root, l.e[i].name);
            remove_tree(p);
            free(p);
        }
    listing_free(l.e, l.n);
    if (!exists(work_root)) return 0;
    if (!remove_tree_retry(work_root)) return 1;
    for (int n = 2; exists(work_root); n++) snprintf(work_root, sizeof work_root, "%s/work-%d", tx_root, n);
    rt_log("fs: cannot delete the old save working copy: %s (OS error %d); this run's is %s", remove_failed, remove_error,
           work_root);
    return 1;
}

// Startup: finish or roll back an interrupted Commit and drop uncommitted changes (the rule above).
static void save_recover(void) {
    const char *did = "nothing to recover";
    listing_free(superseded.e, superseded.n);
    superseded = (Listing){0};
    ready_scan();
    int has_save = exists(save_root);
    if (exists(new_root) && !has_save && !*ready_root) {
        if (move_dir(new_root, save_root, MOVE_TRIES)) rt_fatal("fs: cannot complete an interrupted save commit");
        did = "completed an interrupted commit";
        has_save = 1;
    } else if (exists(new_root)) {
        if (remove_tree(new_root)) rt_fatal("fs: cannot delete an unfinished save commit");
        did = "rolled back an unfinished commit";
    }
    if (!has_save && !*ready_root && exists(old_root)) {
        if (move_dir(old_root, save_root, MOVE_TRIES)) rt_fatal("fs: cannot roll back an interrupted save commit");
        did = "rolled back an interrupted commit";
    } else if (exists(old_root))
        did = "moved the save an interrupted commit replaced to save-backup";
    rotate_backup();
    if (*ready_root)
        did = swap_in() ? "a finished commit still waits in save-tx; the game loads it from there"
                        : "completed a finished commit";
    if (work_clear() && !strcmp(did, "nothing to recover"))
        did = "dropped the last run's working copy (changes after its last Commit)";
    rt_log("host save recovery: %s", did);
}

// The first save mount: a fresh working copy of the newest save.
static void work_create(void) {
    int n = 0, linked = 0;
    uint64_t bytes = 0;
    if (remove_tree(work_root) || copy_tree(newest_save(), work_root, NULL, 0, &n, &linked, &bytes))
        rt_fatal("fs: cannot make the save working copy in %s: the game must be able to write there without "
                 "administrator rights (move its folder out of Program Files)", work_root);
    rt_log("host save working copy: %d files, %.1f MiB", n, bytes / 1048576.0);
}

// The last save unmount: changes no Commit took are dropped.
static void work_discard(void) {
    if (plat_xchg32(&save_dirty, 0)) rt_log("fs: save unmounted without Commit; changes discarded");
    if (remove_tree(work_root)) rt_log("fs: save working copy not fully deleted (a file still open?)");
}

// The manual slot is separate from the five rotating autosaves. Index on startup and
// publish only complete copies from the commit worker. The menu never scans the disk.
static char history_root[PATH_CAP];
static PlatMutex history_lock = PLAT_MUTEX_INIT;
static SavePoint *history;
static int history_count, history_gen;
static volatile int32_t history_error;

int fs_history_error(void) { return plat_cas32(&history_error, 0, 0); }

int fs_history_generation(void) { return __atomic_load_n(&history_gen, __ATOMIC_ACQUIRE); }

int fs_history_list(SavePoint **out) {
    plat_mutex_lock(&history_lock);
    int n = history_count;
    *out = n ? malloc(n * sizeof **out) : NULL;
    if (*out) memcpy(*out, history, n * sizeof **out);
    plat_mutex_unlock(&history_lock);
    return *out ? n : 0;
}

static int history_name(const char *s) {
    return strlen(s) == 43 && strspn(s, "0123456789") == 10 && s[10] == '-' &&
           strspn(s + 11, "0123456789abcdef") == 32;
}

static int64_t progress_play_seconds(const char *dir) {
    char path[PATH_CAP];
    if (snprintf(path, sizeof path, "%s/progress.sav", dir) >= (int)sizeof path ||
        plat_fs_kind(path) != PLAT_FS_FILE) return -1;
    PlatFile *f = plat_fs_open(path, 0, NULL);
    if (!f) return -1;
    // Fast path: TotK 1.4.3 stores PlayTime (hash 0xe573f564, integer seconds) at offset 0x3b988.
    uint32_t kv[2];
    if (plat_file_pread(f, kv, sizeof kv, 0x3b988) == sizeof kv && kv[0] == 0xe573f564u) {
        plat_file_close(f);
        return (int64_t)kv[1];
    }
    // Fallback: scan the key-value header [0x28 .. data_off).
    uint32_t hdr[3];
    int64_t result = -1;
    if (plat_file_pread(f, hdr, sizeof hdr, 0) == sizeof hdr) {
        uint32_t data_off = hdr[2];
        if (data_off >= 0x30 && data_off <= 1024u * 1024u) {
            size_t span = (size_t)(data_off - 0x28u);
            uint8_t *buf = malloc(span);
            if (buf && plat_file_pread(f, buf, span, 0x28) == (int64_t)span) {
                for (size_t off = 0; off + 8 <= span; off += 8) {
                    uint32_t h, v;
                    memcpy(&h, buf + off, 4);
                    if (h == 0xe573f564u) {
                        memcpy(&v, buf + off + 4, 4);
                        result = (int64_t)v;
                        break;
                    }
                }
            }
            free(buf);
        }
    }
    plat_file_close(f);
    return result;
}

static int history_add(const char *name) {
    SavePoint item = {.play_seconds = -1};
    strcpy(item.name, name);
    struct tm t;
    if (!plat_localtime(strtoll(name, NULL, 10), &t)) return 0;
    strftime(item.label, sizeof item.label, "%Y-%m-%d   %H:%M:%S", &t);
    char dir[PATH_CAP];
    if (snprintf(dir, sizeof dir, "%s/%s", history_root, name) < (int)sizeof dir)
        item.play_seconds = progress_play_seconds(dir);
    plat_mutex_lock(&history_lock);
    SavePoint *p = realloc(history, (history_count + 1) * sizeof item);
    if (p) {
        history = p;
        int i = history_count++;
        while (i && strcmp(p[i - 1].name, name) < 0) p[i] = p[i - 1], i--;
        p[i] = item;
        __atomic_add_fetch(&history_gen, 1, __ATOMIC_RELEASE);
    }
    plat_mutex_unlock(&history_lock);
    return p != NULL;
}

// Include all four 1.4.3 files in the fingerprint. Recheck before redirecting reads
// so a damaged checkpoint cannot silently mix files with the current game.
static int slot_digest(const char *dir, char hex[33]) {
    static const char *files[] = {"progress.sav", "caption.sav", "footprint.sav", "direct_file_save_related.sav"};
    Sha256 sha;
    sha256_init(&sha);
    if (plat_fs_kind(dir) != PLAT_FS_DIR) return 0;
    for (int i = 0; i < 4; i++) {
        char path[PATH_CAP];
        if (snprintf(path, sizeof path, "%s/%s", dir, files[i]) >= (int)sizeof path ||
            plat_fs_kind(path) != PLAT_FS_FILE) return 0;
        int64_t size = plat_file_size(path);
        if (size <= 0) return 0;
        PlatFile *f = plat_fs_open(path, 0, NULL);
        if (!f) return 0;
        sha256_update(&sha, &size, sizeof size);
        int64_t at = 0;
        while (at < size) {
            uint8_t buf[16384];
            int64_t n = plat_file_pread(f, buf, sizeof buf, at);
            if (n <= 0) break;
            sha256_update(&sha, buf, n);
            at += n;
        }
        plat_file_close(f);
        if (at != size) return 0;
    }
    uint8_t hash[32];
    sha256_final(&sha, hash);
    for (int i = 0; i < 16; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);
    return 1;
}

int fs_history_path(const char *name, char *out, size_t cap) {
    char hex[33];
    return history_name(name) && snprintf(out, cap, "%s/%s", history_root, name) < (int)cap &&
           slot_digest(out, hex) && !strcmp(hex, name + 11);
}

int fs_save_slot_digest(int slot_id, char hex[33]) {
    char dir[PATH_CAP];
    if (slot_id < 0 || slot_id >= 6) return 0;
    if (*work_root && snprintf(dir, sizeof dir, "%s/slot_%02d", work_root, slot_id) < (int)sizeof dir &&
        plat_fs_kind(dir) == PLAT_FS_DIR)
        return slot_digest(dir, hex);
    const char *root = newest_save();
    return *root && snprintf(dir, sizeof dir, "%s/slot_%02d", root, slot_id) < (int)sizeof dir &&
           slot_digest(dir, hex);
}

int64_t fs_save_slot_play_seconds(int slot_id) {
    char dir[PATH_CAP];
    if (slot_id < 0 || slot_id >= 6) return -1;
    if (*work_root && snprintf(dir, sizeof dir, "%s/slot_%02d", work_root, slot_id) < (int)sizeof dir &&
        plat_fs_kind(dir) == PLAT_FS_DIR)
        return progress_play_seconds(dir);
    const char *root = newest_save();
    return *root && snprintf(dir, sizeof dir, "%s/slot_%02d", root, slot_id) < (int)sizeof dir
               ? progress_play_seconds(dir)
               : -1;
}

static uint32_t cap_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static int parse_caption_file(const char *path, SaveCaption *out, uint8_t **jpeg_out, size_t *jpeg_len) {
    if (jpeg_out) *jpeg_out = NULL;
    if (jpeg_len) *jpeg_len = 0;
    if (out) memset(out, 0, sizeof *out);
    if (!out || plat_fs_kind(path) != PLAT_FS_FILE) return 0;
    int64_t fsize = plat_file_size(path);
    if (fsize < 0x1c0 || fsize > 256 * 1024) return 0;
    uint8_t *buf = malloc((size_t)fsize);
    if (!buf) return 0;
    PlatFile *f = plat_fs_open(path, 0, NULL);
    int64_t got = f ? plat_file_pread(f, buf, (size_t)fsize, 0) : -1;
    if (f) plat_file_close(f);
    if (got != fsize) { free(buf); return 0; }

    size_t len = (size_t)fsize;
    uint32_t data_off = cap_u32(buf + 8);
    if (data_off < 0x30 || data_off > len) { free(buf); return 0; }

    uint32_t loc_off = 0;
    int have_auto = 0;
    for (size_t off = 0x28; off + 8 <= data_off; off += 8) {
        uint32_t hash = cap_u32(buf + off), val = cap_u32(buf + off + 4);
        switch (hash) {
        case 0x25f03caa: out->is_auto_save = val != 0; have_auto = 1; break;
        case 0xc72044fc: out->is_cleared = val != 0; break;
        case 0x9811a3f7: out->year = (int32_t)val; break;
        case 0xdfd840d3: out->month = (int32_t)val; break;
        case 0xbd46f485: out->day = (int32_t)val; break;
        case 0x23f3d75e: out->hour = (int32_t)val; break;
        case 0x27853bf7: out->minute = (int32_t)val; break;
        case 0x5ee50bed: out->second = (int32_t)val; break;
        case 0xf74e0e8e: loc_off = val; break;
        }
    }
    if (!have_auto || out->year < 2002 || out->year > 2285 || out->month < 1 || out->month > 12 ||
        out->day < 1 || out->day > 31 || out->hour < 0 || out->hour >= 24 ||
        out->minute < 0 || out->minute >= 60 || out->second < 0 || out->second >= 60) {
        free(buf);
        return 0;
    }
    if (loc_off && loc_off < len) {
        size_t maxn = len - loc_off;
        if (maxn > sizeof out->location) maxn = sizeof out->location;
        size_t slen = strnlen((const char *)(buf + loc_off), maxn);
        if (slen < sizeof out->location) {
            memcpy(out->location, buf + loc_off, slen);
            out->location[slen] = 0;
        }
    }
    out->valid = 1;

    if (jpeg_out && jpeg_len) {
        size_t jstart = 0, jsize = 0;
        if (len > 0x478) {
            uint32_t declared = cap_u32(buf + 0x470);
            if (declared > 4 && 0x474u + declared <= len &&
                buf[0x474] == 0xff && buf[0x475] == 0xd8 && buf[0x476] == 0xff) {
                jstart = 0x474;
                jsize = declared;
            }
        }
        if (!jstart) {
            for (size_t i = data_off; i + 3 < len; i++) {
                if (buf[i] == 0xff && buf[i + 1] == 0xd8 && buf[i + 2] == 0xff) {
                    jstart = i;
                    break;
                }
            }
            if (jstart) {
                for (size_t i = len; i >= jstart + 2; i--) {
                    if (buf[i - 2] == 0xff && buf[i - 1] == 0xd9) {
                        jsize = i - jstart;
                        break;
                    }
                }
            }
        }
        if (jstart && jsize > 4 && jstart + jsize <= len) {
            uint8_t *copy = malloc(jsize);
            if (copy) {
                memcpy(copy, buf + jstart, jsize);
                *jpeg_out = copy;
                *jpeg_len = jsize;
            }
        }
    }
    free(buf);
    return 1;
}

int fs_history_caption(const char *name, SaveCaption *out, uint8_t **jpeg_out, size_t *jpeg_len) {
    char path[PATH_CAP];
    if (!history_name(name) || snprintf(path, sizeof path, "%s/%s/caption.sav", history_root, name) >= (int)sizeof path)
        return 0;
    return parse_caption_file(path, out, jpeg_out, jpeg_len);
}

// In 1.4.3 the caption's 0x25f03caa field distinguishes manual (0) from
// automatic (1) saves. Check the key too, so an unfamiliar layout fails closed.
static int manual_caption(const char *dir, int64_t *stamp) {
    char path[PATH_CAP];
    if (snprintf(path, sizeof path, "%s/caption.sav", dir) >= (int)sizeof path ||
        plat_fs_kind(path) != PLAT_FS_FILE) return 0;
    PlatFile *f = plat_fs_open(path, 0, NULL);
    if (!f) return 0;
    uint32_t field[2];
    int ok = plat_file_pread(f, field, sizeof field, 0x40) == sizeof field;
    // The game stamps the caption before the disk write. Its local date and
    // time values alternate with field keys, in month/second/year/day/hour/minute order.
    uint32_t v[12];
    if (stamp && plat_file_pread(f, v, sizeof v, 0x68) == sizeof v &&
        v[1] >= 1 && v[1] <= 12 && v[3] < 60 && v[5] >= 2002 && v[5] <= 2285 &&
        v[7] >= 1 && v[7] <= 31 && v[9] < 24 && v[11] < 60) {
        struct tm t = {.tm_year = (int)v[5] - 1900, .tm_mon = (int)v[1] - 1, .tm_mday = (int)v[7],
                       .tm_hour = (int)v[9], .tm_min = (int)v[11], .tm_sec = (int)v[3], .tm_isdst = -1};
        time_t local = mktime(&t);
        if (local > 0) *stamp = local;
    }
    plat_file_close(f);
    return ok && field[0] == 0x25f03caa && field[1] == 0;
}

static int archive_manual(const char *src, const char *path, int64_t stamp) {
    char hex[33], dst[PATH_CAP], tmp[PATH_CAP], name[44];
    if ((!stamp && !plat_fs_mtime(path, &stamp)) || !slot_digest(src, hex)) return 0;
    for (int i = 0; i < history_count; i++)
        if (!strcmp(history[i].name + 11, hex) && fs_history_path(history[i].name, dst, sizeof dst)) return 1;

    snprintf(name, sizeof name, "%010lld-%s", (long long)stamp, hex);
    snprintf(tmp, sizeof tmp, "%s/.pending", history_root);
    if (!history_name(name) || !make_dir(history_root) || remove_tree(tmp)) return 0;
    int n = 0, linked = 0;
    uint64_t bytes = 0;
    if (copy_tree(src, tmp, NULL, 1, &n, &linked, &bytes) || !slot_digest(tmp, hex) ||
        strcmp(hex, name + 11)) return 0;
    snprintf(dst, sizeof dst, "%s/%s", history_root, name);
    if (plat_fs_rename(tmp, dst, 1)) return 0;
    rt_log("fs: archived manual save %s", name);
    return history_add(name);
}

// On startup inspect every slot. During commit, unchanged progress files
// are hard linked to the preceding snapshot and need no further work.
static void history_update(const char *root, const char *base) {
    if (!RT_V143 || !*history_root || !cfg_bool("TOTK_MANUAL_SAVE_HISTORY")) return;
    for (int i = 0; i < 6; i++) {
        char src[PATH_CAP], path[PATH_CAP], old[PATH_CAP];
        snprintf(src, sizeof src, "%s/slot_%02d", root, i);
        snprintf(path, sizeof path, "%s/progress.sav", src);
        if (!exists(path)) continue;
        if (base) {
            snprintf(old, sizeof old, "%s/slot_%02d/progress.sav", base, i);
            if (same_inode(old, path)) continue;
        }
        int64_t stamp = 0;
        if (manual_caption(src, &stamp) && !archive_manual(src, path, stamp)) {
            plat_xchg32(&history_error, 1);
            rt_log("fs: could not archive manual save in %s", history_root);
        }
    }
}

static void history_init(void) {
    if (!RT_V143) return;
    snprintf(history_root, sizeof history_root, "%s/manual-history", profile);
    free(history);
    history = NULL;
    history_count = 0;
    __atomic_add_fetch(&history_gen, 1, __ATOMIC_RELEASE);
    plat_xchg32(&history_error, 0);
    Listing l;
    if (plat_fs_kind(history_root) == PLAT_FS_DIR && !list_dir(history_root, &l)) {
        for (int i = 0; i < l.n; i++)
            if (l.e[i].kind == PLAT_FS_DIR && history_name(l.e[i].name)) {
                char *dir = join(history_root, l.e[i].name);
                if (manual_caption(dir, NULL)) history_add(l.e[i].name);
                free(dir);
            }
        listing_free(l.e, l.n);
    }
    history_update(newest_save(), NULL);
}

// Commit of the save mount, tx_lock held. Steps (1) to (5) above; a failure before (2) leaves the newest save as it
// was, one after it leaves the commit waiting in ready_root.
static uint32_t save_commit_locked(void) {
    uint64_t t0 = plat_now_ns(), bytes = 0;
    int nfiles = 0, linked = 0;
    tx_step = tx_dead = 0;
    const char *base = exists(newest_save()) ? newest_save() : NULL;
    changed_slot[0] = 0;
    if (remove_tree(new_root) || copy_tree(work_root, new_root, base, 1, &nfiles, &linked, &bytes)) {
        if (tx_dead) return FS_R_INVALID_ARGUMENT;
        rt_log("fs: save commit: copying the working copy failed; the newest save is unchanged");
        remove_tree(new_root);
        return FS_R_INVALID_ARGUMENT;
    }
    if (crashed()) return FS_R_INVALID_ARGUMENT;
    if (base && linked == nfiles && same_tree(new_root, base)) {   // the game rewrote equal bytes: no save, no backup
        remove_tree(new_root);
        plat_xchg32(&save_dirty, 0);
        int waits = swap_in();
        if (tx_dead) return FS_R_INVALID_ARGUMENT;
        rt_log("fs commit save: %d files, none changed, in %.0f ms%s", nfiles, (plat_now_ns() - t0) / 1e6,
               waits ? "; the newest save waits in save-tx" : "");
        return 0;
    }
    char ready[1100];
    snprintf(ready, sizeof ready, "%s/ready-%010u", tx_root, ready_seq + 1);
    if (move_dir(new_root, ready, MOVE_TRIES)) {
        rt_log("fs: save commit: cannot finish the staging copy; the newest save is unchanged");
        remove_tree(new_root);
        return FS_R_INVALID_ARGUMENT;
    }
    history_update(ready, base);
    ready_seq++;
    if (*ready_root) listing_add(ready_root, PLAT_FS_DIR, 0, &superseded);
    snprintf(ready_root, sizeof ready_root, "%s", ready);
    commits++;
    memcpy(last_slot, changed_slot, sizeof last_slot);
    plat_xchg32(&save_dirty, 0);
    if (crashed()) return FS_R_INVALID_ARGUMENT;
    int waits = swap_in();
    if (tx_dead) return FS_R_INVALID_ARGUMENT;
    rt_log("fs commit save: %d files, %d changed (%.1f MiB written), %d unchanged linked, in %.0f ms%s", nfiles,
           nfiles - linked, bytes / 1048576.0, linked, (plat_now_ns() - t0) / 1e6, waits ? "; waits in save-tx" : "");
    return 0;
}

// The background commit: commit_pending from the game's Commit until the thread has run save_commit_locked.
static PlatMutex pend_lock = PLAT_MUTEX_INIT;
static PlatCond pend_cv = PLAT_COND_INIT;
static volatile int32_t commit_pending;

static void save_wait_commit(void) {
    if (!plat_cas32(&commit_pending, 0, 0)) return;
    plat_mutex_lock(&pend_lock);
    while (commit_pending) plat_cond_wait(&pend_cv, &pend_lock);
    plat_mutex_unlock(&pend_lock);
}

void fs_save_flush(void) { save_wait_commit(); }

// ---- quick save (quicksave.c): the save folder the last commit wrote, copied out of the newest save
uint32_t fs_save_commits(char *slot, size_t cap) {
    plat_mutex_lock(&tx_lock);
    uint32_t n = commits;
    snprintf(slot, cap, "%s", last_slot);
    plat_mutex_unlock(&tx_lock);
    return n;
}

int fs_save_try_commits(uint32_t *count, char *slot, size_t cap) {
    if (!plat_mutex_trylock(&tx_lock)) return 0;
    *count = commits;
    snprintf(slot, cap, "%s", last_slot);
    plat_mutex_unlock(&tx_lock);
    return 1;
}

// The folder slot of the newest save to dst (replaced). 0 on success.
static int slot_name_ok(const char *slot) {
    return slot[0] && slot[0] != '.' && !strchr(slot, '/') && !strchr(slot, '\\') && !strchr(slot, ':');
}

// dst and its .new/.old siblings belong to the quicksave caller, outside the regular save transaction.
static char *slot_copy_path(const char *dst, const char *suffix) {
    size_t n = strlen(dst) + strlen(suffix) + 1;
    char *p = malloc(n);
    need(p != NULL, "quick save path");
    snprintf(p, n, "%s%s", dst, suffix);
    return p;
}

// A process interrupted between the publication renames leaves the previous complete copy in .old.
// Never promote .new: it can be an unfinished copy. This relies on the host's durable directory operations,
// not on a guarantee against power loss on file systems that cannot flush directory entries.
static int slot_copy_recover_locked(const char *dst, const char *old) {
    int kind = plat_fs_kind(dst), old_kind = plat_fs_kind(old);
    if ((kind != PLAT_FS_DIR && kind != PLAT_FS_MISSING) ||
        (old_kind != PLAT_FS_DIR && old_kind != PLAT_FS_MISSING)) return -1;
    if (kind == PLAT_FS_MISSING && old_kind == PLAT_FS_DIR) {
        if (move_dir(old, dst, MOVE_TRIES)) {
            rt_log("quicksave: the previous copy waits for recovery in %s", old);
            return -1;
        }
    }
    return 0;
}

int fs_save_recover_slot(const char *dst) {
    char *old = slot_copy_path(dst, ".old");
    plat_mutex_lock(&tx_lock);
    int bad = slot_copy_recover_locked(dst, old);
    plat_mutex_unlock(&tx_lock);
    free(old);
    return bad;
}

int fs_save_copy_slot(const char *slot, const char *dst) {
    if (!*save_root || !slot_name_ok(slot)) return -1;
    save_wait_commit();
    plat_mutex_lock(&tx_lock);
    char *src = join(newest_save(), slot);
    char *staging = slot_copy_path(dst, ".new"), *old = slot_copy_path(dst, ".old");
    int n = 0, linked = 0;
    uint64_t bytes = 0;
    // Cleanup stays on the copy worker; quick load only restores a missing canonical directory.
    int bad = plat_fs_kind(src) != PLAT_FS_DIR || slot_copy_recover_locked(dst, old) ||
              remove_tree(staging) || remove_tree(old) || copy_tree(src, staging, NULL, 1, &n, &linked, &bytes);
    int moved = 0;
    if (!bad && exists(dst)) {
        bad = move_dir(dst, old, MOVE_TRIES);
        moved = !bad;
    }
    if (!bad && move_dir(staging, dst, MOVE_TRIES)) {
        bad = -1;
        if (moved && move_dir(old, dst, MOVE_TRIES))
            rt_log("quicksave: publication failed; the previous copy is preserved in %s", old);
    }
    if (bad) {
        remove_tree(staging);
    } else if (moved && remove_tree(old)) {
        rt_log("quicksave: saved; the replaced copy could not be cleaned up: %s", old);
    }
    plat_mutex_unlock(&tx_lock);
    free(src);
    free(staging);
    free(old);
    return bad ? -1 : 0;
}


static uint32_t commit_run(void) {
    plat_mutex_lock(&tx_lock);
    uint32_t r = save_commit_locked();
    plat_dec32(&save_writers);
    plat_mutex_unlock(&tx_lock);
    plat_mutex_lock(&pend_lock);
    commit_pending = 0;
    plat_mutex_unlock(&pend_lock);
    plat_cond_broadcast(&pend_cv);
    return r;
}

static void commit_main(void *arg) {
    (void)arg;
    commit_run();
    return;
}

static uint32_t save_commit(void) {
    save_wait_commit();   // the previous Commit
    static int quiet;
    if (!plat_cas32(&save_dirty, 0, 0)) {
        if (!quiet++) rt_log("fs commit save: nothing changed (logged once)");
        return 0;
    }
    plat_inc32(&save_writers);   // fs_save_busy until the thread is done
    plat_xchg32(&commit_pending, 1);
    if (plat_thread_spawn(commit_main, NULL, "save commit", 0)) {
        return 0;
    }
    rt_log("fs: cannot start the save commit thread; committing on the game thread");
    return commit_run();
}

// ---- storage roots
static void storage_init(void *param) {
    (void)param;
    if (!*profile)
        need(snprintf(profile, sizeof profile, "%s", rt_config()->profile) < (int)sizeof profile, "profile path");
    uint64_t uid[2];
    char p[PATH_CAP];
    make_dirs(profile);
    account_uid(uid);
    snprintf(p, sizeof p, "%s/save", profile);
    make_dirs(p);
    need(snprintf(save_root, sizeof save_root, "%s/save/%016llx%016llx", profile, (unsigned long long)uid[1],
                  (unsigned long long)uid[0]) < (int)sizeof save_root, "save path");
    need(snprintf(tx_root, sizeof tx_root, "%s/save-tx", profile) < (int)sizeof tx_root, "save path");
    snprintf(work_root, sizeof work_root, "%s/work", tx_root);
    snprintf(backup_root, sizeof backup_root, "%s/save-backup", profile);
    make_dirs(tx_root);
    make_dirs(backup_root);
    snprintf(new_root, sizeof new_root, "%s/new", tx_root);
    snprintf(old_root, sizeof old_root, "%s/old", tx_root);
    save_recover();   // before save_root is created: an absent save_root means a commit to complete
    make_dirs(save_root);
    history_init();
    snprintf(p, sizeof p, "%s/temp", profile);
    remove_tree(p);
    make_dirs(p);
    snprintf(p, sizeof p, "%s/cache", profile);
    make_dirs(p);
    plat_xchg32(&storage_ready, 1);
    rt_log("host save storage: %s", save_root);
    return;
}

static void ready(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, storage_init, NULL);
}

void fs_host_set_profile(const char *dir) {
    if (plat_cas32(&storage_ready, 0, 0)) rt_fatal("fs_host_set_profile after the first storage use");
    need(dir && snprintf(profile, sizeof profile, "%s", dir) < (int)sizeof profile, "profile path");
}

// ---- mounts and paths
static uint32_t mount_add(const char *name, int kind, const char *root) {
    if (!name || !*name || strlen(name) >= 32 || strchr(name, ':') || strchr(name, '/')) return FS_R_INVALID_ARGUMENT;
    char as_path[40];
    snprintf(as_path, sizeof as_path, "%s:", name);
    if (romfs_owns(as_path)) return FS_R_ALREADY_EXISTS;   // the RomFS mount's name
    plat_mutex_lock(&lock);
    int slot = -1;
    for (int i = 0; i < NMOUNTS; i++) {
        if (mounts[i].kind && !strcmp(mounts[i].name, name)) {
            plat_mutex_unlock(&lock);
            return FS_R_ALREADY_EXISTS;
        }
        if (!mounts[i].kind && slot < 0) slot = i;
    }
    if (slot < 0) rt_fatal("fs mount table full");
    mounts[slot].kind = kind;
    strcpy(mounts[slot].name, name);
    snprintf(mounts[slot].root, sizeof mounts[slot].root, "%s", root);
    plat_mutex_unlock(&lock);
    rt_log("fs mount %s: -> %s", name, root);
    return 0;
}

// A path component every host stores under exactly this name: not empty, ".", "..", no reserved character, no trailing
// dot or space (Windows strips those, which would alias two names).
static int component_ok(const char *c, size_t n) {
    if (!n || (n == 1 && c[0] == '.') || (n == 2 && c[0] == '.' && c[1] == '.')) return 0;
    if (c[n - 1] == '.' || c[n - 1] == ' ') return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)c[i] < 32 || strchr("\\:*?\"<>|", c[i])) return 0;
    return 1;
}

int fs_host_mounted(const char *name) {
    int found = 0;
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < NMOUNTS && name; i++) found |= mounts[i].kind && !strcmp(mounts[i].name, name);
    plat_mutex_unlock_shared(&lock);
    return found;
}

// path names its mount's root ("name:/", "name://"): the root is no file or folder to delete or rename.
static int is_root(const char *path) {
    const char *colon = path ? strchr(path, ':') : NULL;
    return colon && colon[1] == '/' && !colon[strspn(colon + 1, "/") + 1];
}

// "name:/a/b" -> host path; 0 on success; *kind = the mount's kind (M_SAVE ...) when kind is given.
static uint32_t host_path_kind(const char *path, char *out, size_t cap, int *kind) {
    if (!path) return FS_R_INVALID_PATH;
    const char *colon = strchr(path, ':');
    if (!colon || colon[1] != '/') return FS_R_INVALID_PATH;
    size_t n = (size_t)(colon - path);
    char root[1024];
    int k = M_FREE;
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < NMOUNTS; i++)
        if (mounts[i].kind && strlen(mounts[i].name) == n && !strncmp(mounts[i].name, path, n)) {
            strcpy(root, mounts[i].root);
            k = mounts[i].kind;
        }
    plat_mutex_unlock_shared(&lock);
    if (k == M_FREE) return FS_R_PATH_NOT_FOUND;
    if (kind) *kind = k;
    const char *rest = colon + 1;
    for (const char *q = rest + 1; *q;) {
        const char *e = strchr(q, '/');
        size_t len = e ? (size_t)(e - q) : strlen(q);
        if (!e && !len) break;
        if (!component_ok(q, len)) return FS_R_INVALID_PATH;
        q = e ? e + 1 : q + len;
    }
    if (snprintf(out, cap, "%s%s", root, rest) >= (int)cap) return FS_R_INVALID_PATH;
    size_t L = strlen(out);
    while (L > strlen(root) && out[L - 1] == '/') out[--L] = 0;
    return 0;
}

static uint32_t host_path(const char *path, char *out, size_t cap) { return host_path_kind(path, out, cap, NULL); }

// A change to save data through a path (create, delete, rename, directories) marks the save as in progress.
static uint32_t save_change_path(const char *path, char *out, size_t cap) {
    int kind = M_FREE;
    uint32_t r = host_path_kind(path, out, cap, &kind);
    if (!r && kind == M_SAVE_RO) return FS_R_UNSUPPORTED_OPEN;
    if (!r && kind == M_SAVE) save_touched();
    return r;
}

static uint32_t fs_result(int e) {
    switch (e) {
    case PLAT_FS_OK: return 0;
    case PLAT_FS_NOT_FOUND: return FS_R_PATH_NOT_FOUND;
    case PLAT_FS_EXISTS: return FS_R_ALREADY_EXISTS;
    case PLAT_FS_NOT_EMPTY: return FS_R_NOT_EMPTY;
    default: return FS_R_INVALID_ARGUMENT;
    }
}

// ---- storage mounts
static int my_uid(const uint64_t *uid) {
    uint64_t me[2];
    account_uid(me);
    return uid && uid[0] == me[0] && uid[1] == me[1];
}

static uint32_t mount_save(const char *name, const uint64_t *uid) {
    ready();
    if (!my_uid(uid)) return FS_R_TARGET_NOT_FOUND;
    plat_mutex_lock(&tx_lock);
    if (!save_mounts) work_create();
    uint32_t r = mount_add(name, M_SAVE, work_root);
    if (!r) save_mounts++;
    else if (!save_mounts) remove_tree(work_root);
    plat_mutex_unlock(&tx_lock);
    return r;
}

static uint8_t save_exists(uint64_t application, const uint64_t *uid) {
    ready();
    return application == TOTK_APPLICATION_ID && my_uid(uid);
}

// Other titles' save data (data-link bonuses) is not present on this host.
static uint32_t mount_save_ro(const char *name, uint64_t application, const uint64_t *uid) {
    if (!save_exists(application, uid)) return FS_R_TARGET_NOT_FOUND;
    return mount_add(name, M_SAVE_RO, save_root);
}

static uint32_t mount_temp(const char *name) {
    ready();
    char p[PATH_CAP];
    snprintf(p, sizeof p, "%s/temp", profile);
    return mount_add(name, M_TEMP, p);
}

static uint32_t mount_sdcard(const char *name) {
    ready();
    char p[PATH_CAP];
    snprintf(p, sizeof p, "%s/sdcard", profile);
    make_dirs(p);
    return mount_add(name, M_SDCARD, p);
}

static void cache_dir(int index, char *out, size_t cap) { snprintf(out, cap, "%s/cache/%d", profile, index); }

static uint32_t create_cache(int index, int64_t size, int64_t journal) {
    ready();
    if (index < 0 || size < 0 || journal < 0) return FS_R_INVALID_ARGUMENT;
    char p[PATH_CAP];
    cache_dir(index, p, sizeof p);
    return fs_result(plat_fs_mkdir(p));
}

static uint32_t delete_cache(int index) {
    ready();
    char p[PATH_CAP];
    cache_dir(index, p, sizeof p);
    return remove_tree(p) ? FS_R_TARGET_NOT_FOUND : 0;
}

static uint32_t mount_cache(const char *name, int index) {
    ready();
    char p[PATH_CAP];
    cache_dir(index, p, sizeof p);
    if (plat_fs_kind(p) != PLAT_FS_DIR) return FS_R_TARGET_NOT_FOUND;
    return mount_add(name, M_CACHE, p);
}

typedef struct { int32_t index; uint8_t reserved[0x1c]; } CacheStorageInfo;
_Static_assert(sizeof(CacheStorageInfo) == 0x20, "nn::fs::CacheStorageInfo");
typedef struct { int list[64]; int count, next; } CacheList;

static uint32_t open_cache_list(uint64_t *out) {
    ready();
    if (!out) return FS_R_INVALID_ARGUMENT;
    CacheList *l = calloc(1, sizeof *l);
    need(l != NULL, "cache list allocation");
    char p[PATH_CAP];
    snprintf(p, sizeof p, "%s/cache", profile);
    Listing ls;
    list_dir(p, &ls);
    for (int i = 0; i < ls.n; i++) {
        char *end;
        long v = strtol(ls.e[i].name, &end, 10);
        if (ls.e[i].kind == PLAT_FS_DIR && *ls.e[i].name && !*end && v >= 0 && l->count < 64) l->list[l->count++] = (int)v;
    }
    listing_free(ls.e, ls.n);
    *out = (uint64_t)(uintptr_t)l;
    return 0;
}

static uint32_t read_cache_list(int *count, CacheStorageInfo *out, uint64_t h, int max) {
    CacheList *l = (CacheList *)(uintptr_t)h;
    if (!l || !count || max < 0 || (!out && max)) return FS_R_INVALID_ARGUMENT;
    int n = 0;
    while (n < max && l->next < l->count) {
        memset(&out[n], 0, sizeof *out);
        out[n++].index = l->list[l->next++];
    }
    *count = n;
    return 0;
}

static void close_cache_list(uint64_t h) { free((void *)(uintptr_t)h); }

static void unmount(const char *name) {
    save_wait_commit();   // else the working copy could go before a Commit queued just now has copied it
    plat_mutex_lock(&tx_lock);
    plat_mutex_lock(&lock);
    for (int i = 0; i < NMOUNTS; i++)
        if (name && mounts[i].kind && !strcmp(mounts[i].name, name)) {
            int save = mounts[i].kind == M_SAVE;
            mounts[i].kind = M_FREE;
            plat_mutex_unlock(&lock);
            if (save && !--save_mounts) work_discard();
            plat_mutex_unlock(&tx_lock);
            rt_log("fs unmount %s", name);
            return;
        }
    plat_mutex_unlock(&lock);
    plat_mutex_unlock(&tx_lock);
    if (!romfs_unmount(name)) rt_fatal("fs: unmount of unknown mount %s", name ? name : "(null)");
}

static uint32_t commit(const char *name) {
    int found = 0, save = 0;
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < NMOUNTS; i++)
        if (name && mounts[i].kind && !strcmp(mounts[i].name, name)) found = 1, save = mounts[i].kind == M_SAVE;
    plat_mutex_unlock_shared(&lock);
    if (!found) return FS_R_PATH_NOT_FOUND;
    if (save) return save_commit();   // durability comes from the staging copy, not the working copy's handles
    plat_mutex_lock_shared(&lock);
    for (int i = 0; i < NFILES; i++)
        if (files[i].h && (files[i].mode & FS_OPEN_WRITE)) plat_file_fsync(files[i].h);
    plat_mutex_unlock_shared(&lock);
    return 0;
}

// ---- files
static File *file_of(uint64_t h, PlatFile **fh, int *mode) {
    if (h < FILE_BASE || h >= FILE_BASE + NFILES) return NULL;
    plat_mutex_lock_shared(&lock);
    File *f = &files[h - FILE_BASE];
    PlatFile *v = f->h;
    if (fh) *fh = f->h;
    if (mode) *mode = f->mode;
    plat_mutex_unlock_shared(&lock);
    return v ? f : NULL;
}

// Positional reads: bytes read at off, 0 at the end, -1 on an error.
static int64_t host_read_at(PlatFile *f, void *buf, uint32_t n, uint64_t off) {
    mem_thaw((uintptr_t)buf, n);   // the kernel's write would fail on a frozen page instead of faulting
    int64_t got = plat_file_pread(f, buf, n, off);
    if (got == -2)   // a read-only page in the buffer: a frozen region missed its thaw
        rt_log("fs: read of %u bytes into %p refused: the buffer is not writable", n, buf);
    return got < 0 ? -1 : got;
}

// Quick load (quicksave.c, fs_save_read_from): while set, a read-only open of a file of any slot folder of the save
// mount (save:/slot_NN/<file>) opens <file> of this folder instead, so the game loads the quick save whichever slot it
// was asked to load, and no slot of the save is written for it. A missing snapshot file must not fall back to another
// save's file: loading part of each would mix two save generations.
static char read_from[PATH_CAP];
static volatile int32_t read_from_on, read_from_hits;

void fs_save_read_from(const char *dir) {
    if (dir) {
        if (snprintf(read_from, sizeof read_from, "%s", dir) >= (int)sizeof read_from) read_from[0] = 0;
        plat_xchg32(&read_from_hits, 0);
    }
    plat_xchg32(&read_from_on, dir != NULL);
}

int fs_save_read_from_hits(void) { return plat_cas32(&read_from_hits, 0, 0); }

// 1 redirected, 0 outside the flat slot-file contract, -1 a missing/invalid snapshot file.
static int redirect_slot_read(const char *path, char *p, size_t cap) {
    const char *rest = strstr(path, ":/slot_");
    if (!rest) return 0;
    const char *d = rest + 7, *file;
    while (*d >= '0' && *d <= '9') d++;
    if (d == rest + 7 || *d != '/' || !d[1] || strchr(d + 1, '/')) return 0;
    file = d + 1;
    char q[PATH_CAP];
    if (!read_from[0]) return -1;
    int n = snprintf(q, sizeof q, "%s/%s", read_from, file);
    if (n < 0 || (size_t)n >= sizeof q || (size_t)n >= cap || plat_fs_kind(q) != PLAT_FS_FILE) return -1;
    memcpy(p, q, (size_t)n + 1);
    return 1;
}

static uint32_t open_file(uint64_t *out, const char *path, int mode) {
    if (romfs_owns(path)) return romfs_open(out, path, mode);
    fs_trace(mode & FS_OPEN_WRITE ? "write" : "read", path);
    if (!out || !(mode & (FS_OPEN_READ | FS_OPEN_WRITE)) || (mode & ~7)) return FS_R_INVALID_ARGUMENT;
    char p[PATH_CAP];
    int kind = M_FREE;
    uint32_t r = host_path_kind(path, p, sizeof p, &kind);
    if (r) return r;
    int redirected = 0;
    if (kind == M_SAVE && !(mode & FS_OPEN_WRITE) && plat_cas32(&read_from_on, 0, 0)) {
        redirected = redirect_slot_read(path, p, sizeof p);
        if (redirected < 0) return FS_R_PATH_NOT_FOUND;
    }
    if (plat_fs_kind(p) != PLAT_FS_FILE) return FS_R_PATH_NOT_FOUND;
    if (kind == M_SAVE_RO && (mode & FS_OPEN_WRITE)) return FS_R_UNSUPPORTED_OPEN;
    int save_writer = kind == M_SAVE && (mode & FS_OPEN_WRITE);
    int err = 0;
    PlatFile *f = plat_fs_open(p, (mode & FS_OPEN_WRITE) != 0, &err);
    if (!f) return fs_result(err);
    plat_mutex_lock(&lock);
    for (int i = 0; i < NFILES; i++)
        if (!files[i].h) {
            files[i] = (File){f, mode, save_writer};
            *out = FILE_BASE + (uint64_t)i;
            plat_mutex_unlock(&lock);
            if (redirected) {
                rt_log("fs: quick load: %s read from %s", path, p);
                plat_inc32(&read_from_hits);
            }
            if (save_writer) {
                plat_inc32(&save_writers);
                save_touched();
            }
            return 0;
        }
    plat_mutex_unlock(&lock);
    rt_fatal("fs: host file handle table full (%d)", NFILES);
}

static uint32_t read_file(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size) {
    if (romfs_handle(h)) return romfs_read(out, h, offset, buffer, size);
    PlatFile *f;
    int mode;
    if (!out || offset < 0 || (!buffer && size) || !file_of(h, &f, &mode)) return FS_R_INVALID_ARGUMENT;
    if (!(mode & FS_OPEN_READ)) return FS_R_OPEN_MODE;
    uint64_t done = 0;
    while (done < size) {
        uint32_t chunk = size - done > 0x40000000 ? 0x40000000 : (uint32_t)(size - done);
        int64_t n = host_read_at(f, (uint8_t *)buffer + done, chunk, (uint64_t)offset + done);
        if (n < 0) rt_fatal("fs: host save read failure");
        if (!n) break;
        done += (uint64_t)n;
    }
    *out = done;
    return 0;
}

// ReadFile without a size out: reading less than size is the sdk's out-of-range (sdk nn::fs::ReadFile(FileHandle,
// long, void*, unsigned long, ReadOption const&)).
static uint32_t read_exact(uint64_t h, int64_t off, void *buf, uint64_t size) {
    uint64_t n = 0;
    uint32_t r = read_file(&n, h, off, buf, size);
    return r ? r : n == size ? 0 : FS_R_OUT_OF_RANGE;
}

static uint32_t write_file(uint64_t h, int64_t offset, const void *buffer, uint64_t size, const int32_t *option) {
    PlatFile *f;
    int mode;
    File *file = offset < 0 || (!buffer && size) ? NULL : file_of(h, &f, &mode);
    if (!file) return FS_R_INVALID_ARGUMENT;
    if (!(mode & FS_OPEN_WRITE)) return FS_R_OPEN_MODE;
    PlatFileId id;
    if (!plat_file_id(f, &id)) rt_fatal("fs: host save size");
    if ((uint64_t)offset + size > id.size && !(mode & FS_OPEN_APPEND)) return FS_R_APPEND_REQUIRED;
    if (file->save) save_touched();
    mem_heap_commit((uintptr_t)buffer, size);   // TOTK_HEAP_LAZY: the kernel reads the buffer, so its chunks must exist
    for (uint64_t done = 0; done < size;) {
        uint32_t chunk = size - done > 0x40000000 ? 0x40000000 : (uint32_t)(size - done);
        int64_t put = plat_file_pwrite(f, (const uint8_t *)buffer + done, chunk, (uint64_t)offset + done);
        if (put <= 0) rt_fatal("fs: host save write failure");
        done += (uint64_t)put;
    }
    if (option && (*option & 1)) plat_file_fsync(f);   // WriteOptionFlag_Flush
    return 0;
}

static uint32_t file_size(int64_t *out, uint64_t h) {
    if (romfs_handle(h)) return romfs_size(out, h);
    PlatFile *f;
    PlatFileId id;
    if (!out || !file_of(h, &f, NULL) || !plat_file_id(f, &id)) return FS_R_INVALID_ARGUMENT;
    *out = (int64_t)id.size;
    return 0;
}

static uint32_t set_file_size(uint64_t h, int64_t size) {
    PlatFile *f;
    int mode;
    File *file = size < 0 ? NULL : file_of(h, &f, &mode);
    if (!file) return FS_R_INVALID_ARGUMENT;
    if (!(mode & FS_OPEN_WRITE)) return FS_R_OPEN_MODE;
    if (file->save) save_touched();
    return fs_result(plat_file_set_size(f, (uint64_t)size));
}

static uint32_t flush_file(uint64_t h) {
    PlatFile *f;
    int mode;
    if (!file_of(h, &f, &mode)) return FS_R_INVALID_ARGUMENT;
    if (mode & FS_OPEN_WRITE) plat_file_fsync(f);
    return 0;
}

static void close_file(uint64_t h) {
    if (romfs_handle(h)) {
        romfs_close(h);
        return;
    }
    if (h < FILE_BASE || h >= FILE_BASE + NFILES)
        rt_fatal("fs: close of invalid file handle %#llx", (unsigned long long)h);
    // Validate and free under one lock so concurrent closes of the same handle cannot both pass.
    plat_mutex_lock(&lock);
    File *slot = &files[h - FILE_BASE];
    PlatFile *f = slot->h;
    if (!f) {
        plat_mutex_unlock(&lock);
        rt_fatal("fs: close of invalid file handle %#llx", (unsigned long long)h);
    }
    int save = slot->save;
    *slot = (File){0};
    plat_mutex_unlock(&lock);
    plat_file_close(f);
    if (save) {
        save_touched();
        plat_dec32(&save_writers);
    }
}

static uint32_t create_file(const char *path, int64_t size) {
    if (romfs_owns(path)) return FS_R_ROMFS_WRITE;
    char p[PATH_CAP];
    uint32_t r = save_change_path(path, p, sizeof p);
    if (r) return r;
    if (size < 0) return FS_R_INVALID_ARGUMENT;
    int err = 0;
    PlatFile *f = plat_fs_create(p, &err);
    if (!f) return fs_result(err);
    err = size ? plat_file_set_size(f, (uint64_t)size) : 0;
    plat_file_close(f);
    return fs_result(err);
}

static uint32_t delete_file(const char *path) {
    if (romfs_owns(path)) return FS_R_ROMFS_WRITE;
    char p[PATH_CAP];
    uint32_t r = save_change_path(path, p, sizeof p);
    if (r) return r;
    if (plat_fs_kind(p) == PLAT_FS_DIR) return FS_R_INVALID_ARGUMENT;   // DeleteFile on a directory
    return fs_result(plat_fs_unlink(p));
}

// A rename on the RomFS changes it; one from or to the RomFS crosses mounts.
static uint32_t rename_romfs(const char *from, const char *to) {
    int a = romfs_owns(from), b = romfs_owns(to);
    return a && b ? FS_R_ROMFS_WRITE : a || b ? FS_R_INVALID_PATH : 0;
}

static uint32_t rename_file(const char *from, const char *to) {
    uint32_t rr = rename_romfs(from, to);
    if (rr) return rr;
    char a[PATH_CAP], b[PATH_CAP];
    uint32_t r = save_change_path(from, a, sizeof a);
    if (!r) r = host_path(to, b, sizeof b);
    if (r) return r;
    size_t n = strcspn(from, ":");
    if (strcspn(to, ":") != n || strncmp(from, to, n)) return FS_R_INVALID_PATH;   // across mounts
    if (exists(b)) return FS_R_ALREADY_EXISTS;
    return fs_result(plat_fs_rename(a, b, 0));
}

static uint32_t entry_type(int *out, const char *path) {
    if (romfs_owns(path)) return romfs_entry_type(out, path);
    char p[PATH_CAP];
    uint32_t r = host_path(path, p, sizeof p);
    if (r) return r;
    if (!out) return FS_R_INVALID_ARGUMENT;
    int kind = plat_fs_kind(p);
    if (kind == PLAT_FS_MISSING) return FS_R_PATH_NOT_FOUND;
    *out = kind == PLAT_FS_DIR ? FS_ENTRY_DIRECTORY : FS_ENTRY_FILE;
    return 0;
}

// ---- directories
typedef struct { char name[769]; uint8_t pad0[3]; int8_t type; uint8_t pad1[3]; int64_t size; } DirectoryEntry;
_Static_assert(sizeof(DirectoryEntry) == 0x310, "nn::fs::DirectoryEntry");

static uint32_t create_directory(const char *path) {
    if (romfs_owns(path)) return FS_R_ROMFS_WRITE;
    char p[PATH_CAP];
    uint32_t r = save_change_path(path, p, sizeof p);
    if (r) return r;
    return fs_result(plat_fs_mkdir(p));
}

// A folder, not a file or a mount's root: the host path of what DeleteDirectory and its kin may delete or rename.
static uint32_t folder_change_path(const char *path, char *p, size_t cap) {
    if (romfs_owns(path)) return FS_R_ROMFS_WRITE;
    uint32_t r = save_change_path(path, p, cap);
    if (r) return r;
    if (is_root(path)) return FS_R_INVALID_PATH;
    return plat_fs_kind(p) == PLAT_FS_DIR ? 0 : FS_R_PATH_NOT_FOUND;
}

static uint32_t delete_recursive(const char *path) {
    char p[PATH_CAP];
    uint32_t r = folder_change_path(path, p, sizeof p);
    if (r) return r;
    return remove_tree(p) ? FS_R_INVALID_ARGUMENT : 0;
}

// An empty folder; FS_R_NOT_EMPTY otherwise.
static uint32_t delete_directory(const char *path) {
    char p[PATH_CAP];
    uint32_t r = folder_change_path(path, p, sizeof p);
    return r ? r : fs_result(plat_fs_rmdir(p));
}

// Everything under a folder goes, the folder stays; a mount's root may be cleaned.
static uint32_t clean_recursive(const char *path) {
    if (romfs_owns(path)) return FS_R_ROMFS_WRITE;
    char p[PATH_CAP];
    uint32_t r = save_change_path(path, p, sizeof p);
    if (r) return r;
    if (plat_fs_kind(p) != PLAT_FS_DIR) return FS_R_PATH_NOT_FOUND;
    Listing l;
    int e = list_dir(p, &l), bad = 0;
    for (int i = 0; i < l.n && !e; i++) {
        char *child = join(p, l.e[i].name);
        bad |= remove_tree(child);
        free(child);
    }
    listing_free(l.e, l.n);
    return e ? fs_result(e) : bad ? FS_R_INVALID_ARGUMENT : 0;
}

static uint32_t rename_directory(const char *from, const char *to) {
    uint32_t rr = rename_romfs(from, to);
    if (rr) return rr;
    char a[PATH_CAP], b[PATH_CAP];
    uint32_t r = folder_change_path(from, a, sizeof a);
    if (!r) r = host_path(to, b, sizeof b);
    if (r) return r;
    size_t n = strcspn(from, ":"), k = strlen(a);
    if (strcspn(to, ":") != n || strncmp(from, to, n) || is_root(to)) return FS_R_INVALID_PATH;   // across mounts
    if (exists(b)) return FS_R_ALREADY_EXISTS;
    if (!strncmp(b, a, k) && b[k] == '/') return FS_R_INVALID_PATH;   // into itself
    return fs_result(plat_fs_rename(a, b, 0));
}

// Whether ReadDirectory lists entry e of directory d: of a kind the open mode asks for, with a name nn::fs can hold
// (768 bytes).
static int dir_lists(const Dir *d, const Listed *e) {
    return strlen(e->name) < 769 && (d->mode & (e->kind == PLAT_FS_DIR ? FS_DIR_DIRECTORIES : FS_DIR_FILES));
}

// The folder's entries are taken whole at open, from the host directory or the RomFS index with its overlays
// (romfs.c romfs_list). The open mode check is the sdk's (FileSystemAccessor::OpenDirectory): a directory or file bit,
// no bit but those and FS_DIR_NO_FILE_SIZE.
static uint32_t open_directory(uint64_t *out, const char *path, int mode) {
    fs_trace("dir", path);
    if (!out) return FS_R_NULLPTR;
    int rom = romfs_owns(path);
    char p[PATH_CAP];
    uint32_t r = rom ? 0 : host_path(path, p, sizeof p);
    if (r) return r;
    if (!(mode & (FS_DIR_DIRECTORIES | FS_DIR_FILES)) ||
        (mode & ~(FS_DIR_DIRECTORIES | FS_DIR_FILES | FS_DIR_NO_FILE_SIZE)))
        return FS_R_DIR_OPEN_MODE;
    Listing l = {0};
    if (rom) {
        r = romfs_list(path, listing_add, &l);
    } else if (plat_fs_kind(p) != PLAT_FS_DIR) {
        r = FS_R_PATH_NOT_FOUND;
    } else {
        int e = list_dir(p, &l);
        r = e ? fs_result(e) : 0;
    }
    if (r) {
        listing_free(l.e, l.n);
        return r;
    }
    plat_mutex_lock(&lock);
    for (int i = 0; i < NDIRS; i++)
        if (!dirs[i].used) {
            dirs[i] = (Dir){l.e, l.n, 0, mode, 1};
            *out = DIR_BASE + (uint64_t)i;
            plat_mutex_unlock(&lock);
            return 0;
        }
    plat_mutex_unlock(&lock);
    rt_fatal("fs: host directory handle table full (%d)", NDIRS);
}

static Dir *dir_of(uint64_t h) {
    return h >= DIR_BASE && h < DIR_BASE + NDIRS && dirs[h - DIR_BASE].used ? &dirs[h - DIR_BASE] : NULL;
}

// The argument checks are the sdk's (DirectoryAccessor::Read): max 0 reads nothing, a negative one is refused.
static uint32_t read_directory_locked(int64_t *count, DirectoryEntry *out, uint64_t h, int64_t max) {
    Dir *d = dir_of(h);
    if (!d) return FS_R_INVALID_ARGUMENT;
    if (!count || (!out && max)) return FS_R_NULLPTR;
    if (max < 0) return FS_R_INVALID_ARGUMENT;
    int64_t n = 0;
    while (n < max && d->next < d->n) {
        const Listed *e = &d->e[d->next++];
        if (!dir_lists(d, e)) continue;
        int is_dir = e->kind == PLAT_FS_DIR;
        memset(&out[n], 0, sizeof *out);
        memcpy(out[n].name, e->name, strlen(e->name) + 1);
        out[n].type = is_dir ? FS_ENTRY_DIRECTORY : FS_ENTRY_FILE;
        out[n].size = is_dir ? 0 : (int64_t)e->size;
        n++;
    }
    *count = n;
    return 0;
}

// All the entries the handle lists, wherever its reads stand: the sdk's RomFS directory counts from its first
// position (its GetEntryCount reads a copy of it).
static uint32_t entry_count_locked(int64_t *out, uint64_t h) {
    Dir *d = dir_of(h);
    if (!d) return FS_R_INVALID_ARGUMENT;
    if (!out) return FS_R_NULLPTR;
    int64_t n = 0;
    for (int i = 0; i < d->n; i++) n += dir_lists(d, &d->e[i]);
    *out = n;
    return 0;
}

static uint32_t read_directory(int64_t *count, DirectoryEntry *out, uint64_t h, int64_t max) {
    plat_mutex_lock(&lock);
    uint32_t result = read_directory_locked(count, out, h, max);
    plat_mutex_unlock(&lock);
    return result;
}

static uint32_t entry_count(int64_t *out, uint64_t h) {
    plat_mutex_lock_shared(&lock);
    uint32_t result = entry_count_locked(out, h);
    plat_mutex_unlock_shared(&lock);
    return result;
}

static void close_directory(uint64_t h) {
    plat_mutex_lock(&lock);
    if (!dir_of(h)) {
        plat_mutex_unlock(&lock);
        rt_fatal("fs: close of invalid directory handle %#llx", (unsigned long long)h);
    }
    Dir d = dirs[h - DIR_BASE];
    dirs[h - DIR_BASE] = (Dir){0};
    plat_mutex_unlock(&lock);
    listing_free(d.e, d.n);
}

// ---- the rest of nn::fs an application or a mod calls: each answered as the sdk's own code answers it (read in
// Ghidra), or as its RomFS does for RomFS paths
static int open_mode(uint64_t h) {
    int mode = 0;
    if (romfs_handle(h)) return FS_OPEN_READ;
    return file_of(h, NULL, &mode) ? mode : 0;
}

// QueryRange: no range of a host file or the RomFS is encrypted or speed-emulated, so the 0x40-byte
// nn::fs::QueryRangeInfo is all zero. Offsets are checked as the sdk's RomFsFile::DoOperateRange checks them.
static uint32_t query_range(void *info, uint64_t h, int64_t offset, int64_t size) {
    int64_t fsize = 0;
    (void)size;
    if (file_size(&fsize, h)) return FS_R_INVALID_ARGUMENT;
    if (!info) return FS_R_NULLPTR;
    if (offset < 0) return FS_R_INVALID_OFFSET;
    if (offset > fsize) return FS_R_OUT_OF_RANGE;
    memset(info, 0, 0x40);
    return 0;
}

// nn::fs::FileTimeStampRaw (0x20 bytes) and FileTimeStamp (its first 0x19 bytes, as the sdk's
// GetFileTimeStampForDebug copies them): three POSIX times, then a local-time flag. Which time is which is not in the
// sdk code, so all three are the last write time. The RomFS has none (the sdk's fsa::IFileSystem default).
typedef struct { int64_t time[3]; uint8_t is_local_time, pad[7]; } FileTimeStampRaw;
_Static_assert(sizeof(FileTimeStampRaw) == 0x20, "nn::fs::FileTimeStampRaw");

static uint32_t time_stamp(FileTimeStampRaw *out, const char *path) {
    if (!out) return FS_R_NULLPTR;
    if (romfs_owns(path)) return FS_R_NOT_IMPLEMENTED;
    char p[PATH_CAP];
    int64_t t = 0;
    uint32_t r = host_path(path, p, sizeof p);
    if (r) return r;
    if (plat_fs_kind(p) == PLAT_FS_MISSING || !plat_fs_mtime(p, &t)) return FS_R_PATH_NOT_FOUND;
    *out = (FileTimeStampRaw){{t, t, t}, 0, {0}};
    return 0;
}

static uint32_t time_stamp_debug(void *out, const char *path) {
    FileTimeStampRaw raw;
    if (!out) return FS_R_NULLPTR;
    uint32_t r = time_stamp(&raw, path);
    if (!r) memcpy(out, &raw, 0x19);
    return r;
}

// GetFreeSpaceSize takes a mount name ("save") or its root ("save:/"); a path below the root is the sdk's invalid
// mount name. The RomFS has 0 bytes free (the sdk's RomFsFileSystem); a host mount has its volume's free bytes.
static uint32_t free_space(int64_t *out, const char *name) {
    char root[64];
    if (!out || !name) return FS_R_NULLPTR;
    const char *colon = strchr(name, ':');
    if (colon && colon[1] && colon[strspn(colon + 1, "/") + 1]) return FS_R_INVALID_MOUNT_NAME;
    size_t n = colon ? (size_t)(colon - name) : strlen(name);
    if (!n || n >= 32) return FS_R_INVALID_MOUNT_NAME;
    snprintf(root, sizeof root, "%.*s:/", (int)n, name);
    if (romfs_owns(root)) {
        *out = 0;
        return 0;
    }
    char p[PATH_CAP];
    uint64_t avail, total;
    uint32_t r = host_path(root, p, sizeof p);
    if (r) return r;
    if (!plat_fs_space(p, &avail, &total)) return FS_R_INVALID_ARGUMENT;
    *out = (int64_t)avail;
    return 0;
}

// The RomFS refuses GetTotalSpaceSize (the sdk's RomFsFileSystem); a host mount gives its volume's size.
static uint32_t total_space(int64_t *out, const char *path) {
    if (!out) return FS_R_NULLPTR;
    if (romfs_owns(path)) return FS_R_ROMFS_TOTAL_SPACE;
    char p[PATH_CAP];
    uint64_t avail, total;
    uint32_t r = host_path(path, p, sizeof p);
    if (r) return r;
    if (plat_fs_kind(p) == PLAT_FS_MISSING) return FS_R_PATH_NOT_FOUND;
    if (!plat_fs_space(p, &avail, &total)) return FS_R_INVALID_ARGUMENT;
    *out = (int64_t)total;
    return 0;
}

static int is_mounted(const char *name) {
    char as_path[40];
    if (!name || !*name || strlen(name) >= 32) return 0;
    snprintf(as_path, sizeof as_path, "%s:", name);
    return fs_host_mounted(name) || romfs_owns(as_path);
}

// The mount a path names is mounted; "@Host" paths and paths without a mount name are not (the 1.4.3 sdk's
// IsPathMounted).
static int is_path_mounted(const char *path) {
    char name[32];
    const char *colon = path ? strchr(path, ':') : NULL;
    if (!colon || !strncmp(path, "@Host", 5) || colon == path || colon - path >= 32) return 0;
    memcpy(name, path, (size_t)(colon - path));
    name[colon - path] = 0;
    return is_mounted(name);
}

static uint32_t save_exists_out(uint8_t *out, const uint64_t *uid) {
    if (!out) return FS_R_NULLPTR;
    *out = save_exists(TOTK_APPLICATION_ID, uid);
    return 0;
}

// ReadFileAtOnce and CreateAndWriteFileAtOnce as the 1.4.3 sdk composes them: open, size check, one exact read,
// close; create with the size, open for writing, one flushed write, close.
static uint32_t read_file_at_once(const char *path, void *buf, uint64_t size) {
    uint64_t h = 0;
    int64_t fsize = 0;
    uint32_t r = open_file(&h, path, FS_OPEN_READ);
    if (r) return r;
    r = file_size(&fsize, h);
    if (!r) r = (uint64_t)fsize != size ? FS_R_INVALID_SIZE : read_exact(h, 0, buf, size);
    close_file(h);
    return r;
}

static uint32_t create_and_write_file_at_once(const char *path, const void *buf, uint64_t size) {
    uint64_t h = 0;
    int32_t flush = 1;   // WriteOptionFlag_Flush
    uint32_t r = create_file(path, (int64_t)size);
    if (!r) r = open_file(&h, path, FS_OPEN_WRITE);
    if (r) return r;
    r = write_file(h, 0, buf, size, &flush);
    close_file(h);
    return r;
}

// ---- failed calls
// A mod that cannot find its files fails later somewhere else (#1486: a plugin's merge file was missing, its actors
// were never made, and the crash named only an offset in the plugin). So every override that returns a failure notes
// it here with the module that asked. The game itself fails many calls by design: a boot to play without mods fails
// about 1,400 opens and 1,000 GetEntryType calls (optional files such as content:/Model/<actor>.anim.bfres.zs, tried
// compressed and then plain), and about 150 more per minute of play. So only a failure with a mod plugin behind it is
// logged (the first FAIL_LOGGED distinct paths of failed opens); the game's own are counted (fs_failed_summary, at
// exit). The crash report prints the last FAIL_RING failures of any caller and, in a ring of their own that the game's
// probes cannot push out, the last PLUGIN_RING with a plugin behind them (fs_crash_report). TOTK_TRACE=fs logs every
// failure. Only failures pay: a successful call costs one compare of its result. The memory is fixed (the rings and
// the table of logged paths' hashes), however long the session runs.
#define FAIL_RING 32
#define PLUGIN_RING 16
#define FAIL_LOGGED 32
#define FAIL_FRAMES 16   // guest frames searched for a plugin behind a game call

typedef struct {
    volatile int32_t seq;   // the failure's number in its ring + 1, written last; 0 while the slot is written
    uint32_t result;
    const char *call;
    char path[200], caller[112];
} FsFail;

typedef struct { FsFail *slot; uint32_t cap; volatile int32_t count; } FailRing;

static FsFail fail_slots[FAIL_RING], plugin_slots[PLUGIN_RING];
static FailRing fail_all = {fail_slots, FAIL_RING, 0}, fail_plugin = {plugin_slots, PLUGIN_RING, 0};
static volatile int32_t fail_opens, fail_plugin_opens;
static uint32_t fail_logged[FAIL_LOGGED];
static int fail_nlogged, fail_closed;
static PlatMutex fail_lock = PLAT_MUTEX_INIT;

// Who made the call: the module the guest returns to ("main", "sdk", "plugin4 (Zonai Fieldworks)"). A game function
// that a plugin called opens the plugin's files too, so when the return address is in the game, the frame-pointer
// chain is searched for a plugin frame: "main for plugin4 (Zonai Fieldworks)". Returns 1 when a plugin is involved.
static int fail_caller(const Cpu *c, char *out, size_t cap) {
    int plugin = 0;
    // A plugin's import call reaches the override through rt_original, which returns into the host: the plugin's
    // own return address is kept by plugin_init.c plugin_import.
    uint64_t lr = c ? c->x[30] : 0, import = c && lr == RT_RET_HOST ? plugins_import_caller() : 0;
    const char *who = c ? ldr_label(import ? import : lr, &plugin) : NULL;
    snprintf(out, cap, "%s", who ? who : c ? "host" : "-");
    if (!c || plugin) return plugin;
    uint64_t fp = c->x[29];
    for (int n = 0; n < FAIL_FRAMES && fp && !(fp & 7) && plat_mem_readable(fp, 16); n++) {
        uint64_t next = LD64(fp), lr = LD64(fp + 8);
        const char *m = ldr_label(lr, &plugin);
        if (plugin) {   // a return into host code (a hook's entry tail-called the call) names the plugin alone
            size_t k = who ? strlen(out) : 0;
            snprintf(out + k, cap - k, who ? " for %s" : "%s", m);
            return 1;
        }
        if (next <= fp || next - fp > (64u << 20)) break;
        fp = next;
    }
    return 0;
}

static void ring_put(FailRing *r, const char *call, const char *path, uint32_t result, const char *caller) {
    int32_t n = plat_inc32(&r->count);
    FsFail *f = &r->slot[(uint32_t)(n - 1) % r->cap];
    __atomic_store_n(&f->seq, 0, __ATOMIC_RELEASE);
    f->result = result;
    f->call = call;
    snprintf(f->path, sizeof f->path, "%s", path);
    snprintf(f->caller, sizeof f->caller, "%s", caller);
    __atomic_store_n(&f->seq, n, __ATOMIC_RELEASE);
}

static uint32_t path_hash(const char *s) {
    uint32_t h = 0x811C9DC5u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 0x01000193u;
    return h;
}

void fs_failed(const Cpu *c, const char *call, const char *path, uint32_t result, int open) {
    char caller[112];
    int plugin = fail_caller(c, caller, sizeof caller);
    if (!path) path = "(null)";
    ring_put(&fail_all, call, path, result, caller);
    if (plugin) ring_put(&fail_plugin, call, path, result, caller);
    if (rt_trace & RT_TRACE_FS) rt_log("fs: %s failed %s: %#x (%s)", call, path, result, caller);
    if (!open) return;
    plat_inc32(&fail_opens);
    if (!plugin) return;
    plat_inc32(&fail_plugin_opens);
    uint32_t h = path_hash(path);   // each distinct path once
    int fresh = 0, full = 0;
    plat_mutex_lock(&fail_lock);
    int k = 0;
    while (k < fail_nlogged && fail_logged[k] != h) k++;
    if (k == fail_nlogged) {
        if (fail_nlogged < FAIL_LOGGED) fail_logged[fail_nlogged++] = h, fresh = 1;
        else if (!fail_closed) fail_closed = full = 1;   // the closing line once
    }
    plat_mutex_unlock(&fail_lock);
    if (fresh) rt_log("fs: open failed %s: %#x (%s)", path, result, caller);
    else if (full) rt_log("fs: %d failed opens of mod plugins logged; further ones are only counted", FAIL_LOGGED);
}

// A call on an open file or directory: the RomFS path when it is a RomFS file, else the handle (host storage keeps no
// path per handle).
void fs_failed_handle(const Cpu *c, const char *call, uint64_t handle, uint32_t result) {
    char what[64];
    const char *path = romfs_handle_name(handle);
    if (!path) snprintf(what, sizeof what, "handle %#llx", (unsigned long long)handle), path = what;
    fs_failed(c, call, path, result, 0);
}

void fs_failed_summary(void) {
    int32_t n = plat_cas32(&fail_all.count, 0, 0);
    if (n)
        rt_log("fs: %d nn::fs calls failed this run (%d with a mod plugin behind them), %d of them opens (%d of a "
               "plugin)", n, plat_cas32(&fail_plugin.count, 0, 0), plat_cas32(&fail_opens, 0, 0),
               plat_cas32(&fail_plugin_opens, 0, 0));
}

// The crash report reads the rings without a lock (the crashed thread may hold one); a slot being written at the crash
// (seq 0 or a newer number) is left out.
static void ring_report(FailRing *r, const char *what) {
    int32_t n = plat_cas32(&r->count, 0, 0);
    if (!n) {
        rt_logf("  failed nn::fs calls%s: none this run\n", what);
        return;
    }
    int32_t from = n > (int32_t)r->cap ? n - (int32_t)r->cap : 0;
    rt_logf("  failed nn::fs calls%s: %d this run, the last %d (oldest first):\n", what, n, n - from);
    for (int32_t i = from; i < n; i++) {
        const FsFail *f = &r->slot[(uint32_t)i % r->cap];
        if (__atomic_load_n(&f->seq, __ATOMIC_ACQUIRE) == i + 1)
            rt_logf("    %s %s: %#x (%s)\n", f->call, f->path, f->result, f->caller);
    }
}

void fs_crash_report(void) {
    if (ldr_plugin_count()) ring_report(&fail_plugin, " with a mod plugin behind them");
    ring_report(&fail_all, "");
    romfs_crash_report();
}

// ---- overrides: AAPCS64 thunks. FileHandle, DirectoryHandle, CacheStorageListHandle
// and ApplicationId are 8-byte structs passed in one register; Uid, ReadOption and WriteOption by reference.
#define I32(i) ((int32_t)arg_x(c, i))
#define I64(i) ((int64_t)arg_x(c, i))
// The result goes back to the guest as before; a failure is noted first (fs_failed) with the path in argument i, or
// with the handle in argument i for a call on an open file or directory. NOTE_OPEN also counts it as an open.
#define NOTE_AS(call, open, i, expr) \
    do { uint32_t r_ = (expr); if (r_) fs_failed(c, call, arg_p(c, i), r_, open); ret_x(c, r_); } while (0)
#define NOTE(call, i, expr) NOTE_AS(call, 0, i, expr)
#define NOTE_OPEN(call, i, expr) NOTE_AS(call, 1, i, expr)
#define NOTE_HANDLE(call, i, expr) \
    do { uint32_t r_ = (expr); if (r_) fs_failed_handle(c, call, arg_x(c, i), r_); ret_x(c, r_); } while (0)
static void ov_open_file(Cpu *c) { NOTE_OPEN("OpenFile", 1, open_file(arg_p(c, 0), arg_p(c, 1), I32(2))); }
static void ov_file_size(Cpu *c) { NOTE_HANDLE("GetFileSize", 1, file_size(arg_p(c, 0), arg_x(c, 1))); }
static void ov_close_file(Cpu *c) { close_file(arg_x(c, 0)); }
static void ov_entry_type(Cpu *c) { NOTE("GetEntryType", 1, entry_type(arg_p(c, 0), arg_p(c, 1))); }
static void ov_read_file(Cpu *c) { NOTE_HANDLE("ReadFile", 1, read_file(arg_p(c, 0), arg_x(c, 1), I64(2), arg_p(c, 3), arg_x(c, 4))); }
static void ov_read_options(Cpu *c) { NOTE_HANDLE("ReadFile", 1, read_file(arg_p(c, 0), arg_x(c, 1), I64(2), arg_p(c, 3), arg_x(c, 4))); }
static void ov_read_exact(Cpu *c) { NOTE_HANDLE("ReadFile", 0, read_exact(arg_x(c, 0), I64(1), arg_p(c, 2), arg_x(c, 3))); }
static void ov_write_file(Cpu *c) { NOTE_HANDLE("WriteFile", 0, write_file(arg_x(c, 0), I64(1), arg_p(c, 2), arg_x(c, 3), arg_p(c, 4))); }
static void ov_set_file_size(Cpu *c) { NOTE_HANDLE("SetFileSize", 0, set_file_size(arg_x(c, 0), I64(1))); }
static void ov_flush_file(Cpu *c) { NOTE_HANDLE("FlushFile", 0, flush_file(arg_x(c, 0))); }
static void ov_create_file(Cpu *c) { NOTE("CreateFile", 0, create_file(arg_p(c, 0), I64(1))); }
static void ov_delete_file(Cpu *c) { NOTE("DeleteFile", 0, delete_file(arg_p(c, 0))); }
static void ov_rename_file(Cpu *c) { NOTE("RenameFile", 0, rename_file(arg_p(c, 0), arg_p(c, 1))); }
static void ov_create_directory(Cpu *c) { NOTE("CreateDirectory", 0, create_directory(arg_p(c, 0))); }
static void ov_delete_recursive(Cpu *c) { NOTE("DeleteDirectoryRecursively", 0, delete_recursive(arg_p(c, 0))); }
static void ov_open_directory(Cpu *c) { NOTE_OPEN("OpenDirectory", 1, open_directory(arg_p(c, 0), arg_p(c, 1), I32(2))); }
static void ov_read_directory(Cpu *c) { NOTE_HANDLE("ReadDirectory", 2, read_directory(arg_p(c, 0), arg_p(c, 1), arg_x(c, 2), I64(3))); }
static void ov_close_directory(Cpu *c) { close_directory(arg_x(c, 0)); }
static void ov_mount_save(Cpu *c) { NOTE("MountSaveData", 0, mount_save(arg_p(c, 0), arg_p(c, 1))); }
static void ov_mount_save_ro(Cpu *c) { NOTE("MountSaveDataReadOnly", 0, mount_save_ro(arg_p(c, 0), arg_x(c, 1), arg_p(c, 2))); }
static void ov_save_exists(Cpu *c) { ret_x(c, save_exists(arg_x(c, 0), arg_p(c, 1))); }
static void ov_mount_temp(Cpu *c) { NOTE("MountTemporaryStorage", 0, mount_temp(arg_p(c, 0))); }
static void ov_mount_sdcard(Cpu *c) { NOTE("MountSdCard", 0, mount_sdcard(arg_p(c, 0))); }
static void ov_unmount(Cpu *c) { unmount(arg_p(c, 0)); }
static void ov_commit(Cpu *c) { NOTE("Commit", 0, commit(arg_p(c, 0))); }
static void ov_create_cache(Cpu *c) { ret_x(c, create_cache(I32(0), I64(1), I64(2))); }
static void ov_delete_cache(Cpu *c) { ret_x(c, delete_cache(I32(0))); }
static void ov_mount_cache(Cpu *c) { NOTE("MountCacheStorage", 0, mount_cache(arg_p(c, 0), I32(1))); }
static void ov_open_cache_list(Cpu *c) { ret_x(c, open_cache_list(arg_p(c, 0))); }
static void ov_read_cache_list(Cpu *c) { ret_x(c, read_cache_list(arg_p(c, 0), arg_p(c, 1), arg_x(c, 2), I32(3))); }
static void ov_close_cache_list(Cpu *c) { close_cache_list(arg_x(c, 0)); }
static void ov_entry_count(Cpu *c) { NOTE_HANDLE("GetDirectoryEntryCount", 1, entry_count(arg_p(c, 0), arg_x(c, 1))); }
static void ov_delete_directory(Cpu *c) { NOTE("DeleteDirectory", 0, delete_directory(arg_p(c, 0))); }
static void ov_clean_recursive(Cpu *c) { NOTE("CleanDirectoryRecursively", 0, clean_recursive(arg_p(c, 0))); }
static void ov_rename_directory(Cpu *c) { NOTE("RenameDirectory", 0, rename_directory(arg_p(c, 0), arg_p(c, 1))); }
// CreateFile's option (CreateOption_BigFile) splits a file over 4 GiB on FAT; a host file needs no split
static void ov_create_file_opt(Cpu *c) { NOTE("CreateFile", 0, create_file(arg_p(c, 0), I64(1))); }
static void ov_read_exact_opt(Cpu *c) { NOTE_HANDLE("ReadFile", 0, read_exact(arg_x(c, 0), I64(1), arg_p(c, 2), arg_x(c, 3))); }
static void ov_read_at_once(Cpu *c) { NOTE_OPEN("ReadFileAtOnce", 0, read_file_at_once(arg_p(c, 0), arg_p(c, 1), arg_x(c, 2))); }
static void ov_write_at_once(Cpu *c) { NOTE("CreateAndWriteFileAtOnce", 0, create_and_write_file_at_once(arg_p(c, 0), arg_p(c, 1), arg_x(c, 2))); }
static void ov_open_mode(Cpu *c) { ret_x(c, (uint32_t)open_mode(arg_x(c, 0))); }
static void ov_query_range(Cpu *c) { NOTE_HANDLE("QueryRange", 1, query_range(arg_p(c, 0), arg_x(c, 1), I64(2), I64(3))); }
static void ov_time_stamp(Cpu *c) { NOTE("GetFileTimeStampForDebug", 1, time_stamp_debug(arg_p(c, 0), arg_p(c, 1))); }
static void ov_time_stamp_raw(Cpu *c) { NOTE("GetFileTimeStampRawForDebug", 1, time_stamp(arg_p(c, 0), arg_p(c, 1))); }
static void ov_free_space(Cpu *c) { NOTE("GetFreeSpaceSize", 1, free_space(arg_p(c, 0), arg_p(c, 1))); }
static void ov_total_space(Cpu *c) { NOTE("GetTotalSpaceSize", 1, total_space(arg_p(c, 0), arg_p(c, 1))); }
static void ov_is_mounted(Cpu *c) { ret_x(c, (uint64_t)is_mounted(arg_p(c, 0))); }
static void ov_is_path_mounted(Cpu *c) { ret_x(c, (uint64_t)is_path_mounted(arg_p(c, 0))); }
// CommitSaveData is Commit under another name in the sdk (both tail-call one routine)
static void ov_commit_save(Cpu *c) { NOTE("CommitSaveData", 0, commit(arg_p(c, 0))); }
// MountCacheStorage(name): the sdk mounts this application's cache storage index 0
static void ov_mount_cache0(Cpu *c) { NOTE("MountCacheStorage", 0, mount_cache(arg_p(c, 0), 0)); }
static void ov_save_exists_uid(Cpu *c) { ret_x(c, save_exists(TOTK_APPLICATION_ID, arg_p(c, 0))); }
static void ov_save_exists_out(Cpu *c) { ret_x(c, save_exists_out(arg_p(c, 0), arg_p(c, 1))); }
// The fs priority only orders I/O inside the system fs process; host I/O is unordered.
static void ov_set_priority(Cpu *c) { (void)c; }
#undef I32
#undef I64
#undef NOTE_AS
#undef NOTE
#undef NOTE_OPEN
#undef NOTE_HANDLE

#define S_OPEN_FILE "_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci"
#define S_FILE_SIZE "_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE"
#define S_CLOSE_FILE "_ZN2nn2fs9CloseFileENS0_10FileHandleE"
#define S_ENTRY_TYPE "_ZN2nn2fs12GetEntryTypeEPNS0_18DirectoryEntryTypeEPKc"
#define S_READ_FILE "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm"
#define S_READ_OPTIONS "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE"
#define S_READ_EXACT "_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm"
#define S_WRITE_FILE "_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE"
#define S_SET_FILE_SIZE "_ZN2nn2fs11SetFileSizeENS0_10FileHandleEl"
#define S_FLUSH_FILE "_ZN2nn2fs9FlushFileENS0_10FileHandleE"
#define S_CREATE_FILE "_ZN2nn2fs10CreateFileEPKcl"
#define S_DELETE_FILE "_ZN2nn2fs10DeleteFileEPKc"
#define S_RENAME_FILE "_ZN2nn2fs10RenameFileEPKcS2_"
#define S_CREATE_DIRECTORY "_ZN2nn2fs15CreateDirectoryEPKc"
#define S_DELETE_RECURSIVE "_ZN2nn2fs26DeleteDirectoryRecursivelyEPKc"
#define S_OPEN_DIRECTORY "_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci"
#define S_READ_DIRECTORY "_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl"
#define S_CLOSE_DIRECTORY "_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE"
#define S_MOUNT_SAVE "_ZN2nn2fs13MountSaveDataEPKcRKNS_7account3UidE"
#define S_MOUNT_SAVE_RO "_ZN2nn2fs21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE"
#define S_SAVE_EXISTS "_ZN2nn2fs18IsSaveDataExistingENS_13ApplicationIdERKNS_7account3UidE"
#define S_MOUNT_TEMP "_ZN2nn2fs21MountTemporaryStorageEPKc"
#define S_MOUNT_SDCARD "_ZN2nn2fs11MountSdCardEPKc"
#define S_UNMOUNT "_ZN2nn2fs7UnmountEPKc"
#define S_COMMIT "_ZN2nn2fs6CommitEPKc"
#define S_CREATE_CACHE "_ZN2nn2fs18CreateCacheStorageEill"
#define S_DELETE_CACHE "_ZN2nn2fs18DeleteCacheStorageEi"
#define S_MOUNT_CACHE "_ZN2nn2fs17MountCacheStorageEPKci"
#define S_OPEN_CACHE_LIST "_ZN2nn2fs20OpenCacheStorageListEPNS0_22CacheStorageListHandleE"
#define S_READ_CACHE_LIST "_ZN2nn2fs20ReadCacheStorageListEPiPNS0_16CacheStorageInfoENS0_22CacheStorageListHandleEi"
#define S_CLOSE_CACHE_LIST "_ZN2nn2fs21CloseCacheStorageListENS0_22CacheStorageListHandleE"
#define S_SET_PRIORITY "_ZN2nn2fs26SetPriorityOnCurrentThreadENS0_8PriorityE"
// romfs.c
#define S_ENTRY_COUNT "_ZN2nn2fs22GetDirectoryEntryCountEPlNS0_15DirectoryHandleE"
#define S_DELETE_DIRECTORY "_ZN2nn2fs15DeleteDirectoryEPKc"
#define S_CLEAN_RECURSIVE "_ZN2nn2fs25CleanDirectoryRecursivelyEPKc"
#define S_RENAME_DIRECTORY "_ZN2nn2fs15RenameDirectoryEPKcS2_"
#define S_CREATE_FILE_OPT "_ZN2nn2fs10CreateFileEPKcli"
#define S_READ_EXACT_OPT "_ZN2nn2fs8ReadFileENS0_10FileHandleElPvmRKNS0_10ReadOptionE"
#define S_READ_AT_ONCE "_ZN2nn2fs14ReadFileAtOnceEPKcPvm"
#define S_WRITE_AT_ONCE "_ZN2nn2fs24CreateAndWriteFileAtOnceEPKcPKvm"
#define S_OPEN_MODE "_ZN2nn2fs15GetFileOpenModeENS0_10FileHandleE"
#define S_QUERY_RANGE "_ZN2nn2fs10QueryRangeEPNS0_14QueryRangeInfoENS0_10FileHandleEll"
#define S_TIME_STAMP "_ZN2nn2fs24GetFileTimeStampForDebugEPNS0_13FileTimeStampEPKc"
#define S_TIME_STAMP_RAW "_ZN2nn2fs27GetFileTimeStampRawForDebugEPNS0_16FileTimeStampRawEPKc"
#define S_FREE_SPACE "_ZN2nn2fs16GetFreeSpaceSizeEPlPKc"
#define S_TOTAL_SPACE "_ZN2nn2fs17GetTotalSpaceSizeEPlPKc"
#define S_IS_MOUNTED "_ZN2nn2fs9IsMountedEPKc"
#define S_IS_PATH_MOUNTED "_ZN2nn2fs13IsPathMountedEPKc"
#define S_COMMIT_SAVE "_ZN2nn2fs14CommitSaveDataEPKc"
#define S_MOUNT_CACHE0 "_ZN2nn2fs17MountCacheStorageEPKc"
#define S_SAVE_EXISTS_UID "_ZN2nn2fs18IsSaveDataExistingERKNS_7account3UidE"
#define S_SAVE_EXISTS_OUT "_ZN2nn2fs18IsSaveDataExistingEPbRKNS_7account3UidE"
// romfs.c
#define S_MOUNT_ROM "_ZN2nn2fs8MountRomEPKcPvm"
#define S_MOUNT_ROM_NOCACHE "_ZN2nn2fs8MountRomEPKc"
#define S_QUERY_CACHE "_ZN2nn2fs22QueryMountRomCacheSizeEPm"
#define S_INITIALIZE "_ZN2nn2fs24InitializeForApplicationEv"

HOST_OVERRIDE(S_OPEN_FILE, ov_open_file);
HOST_OVERRIDE(S_FILE_SIZE, ov_file_size);
HOST_OVERRIDE(S_CLOSE_FILE, ov_close_file);
HOST_OVERRIDE(S_ENTRY_TYPE, ov_entry_type);
HOST_OVERRIDE(S_READ_FILE, ov_read_file);
HOST_OVERRIDE(S_READ_OPTIONS, ov_read_options);
HOST_OVERRIDE(S_READ_EXACT, ov_read_exact);
HOST_OVERRIDE(S_WRITE_FILE, ov_write_file);
HOST_OVERRIDE(S_SET_FILE_SIZE, ov_set_file_size);
HOST_OVERRIDE(S_FLUSH_FILE, ov_flush_file);
HOST_OVERRIDE(S_CREATE_FILE, ov_create_file);
HOST_OVERRIDE(S_DELETE_FILE, ov_delete_file);
HOST_OVERRIDE(S_RENAME_FILE, ov_rename_file);
HOST_OVERRIDE(S_CREATE_DIRECTORY, ov_create_directory);
HOST_OVERRIDE(S_DELETE_RECURSIVE, ov_delete_recursive);
HOST_OVERRIDE(S_OPEN_DIRECTORY, ov_open_directory);
HOST_OVERRIDE(S_READ_DIRECTORY, ov_read_directory);
HOST_OVERRIDE(S_CLOSE_DIRECTORY, ov_close_directory);
HOST_OVERRIDE(S_MOUNT_SAVE, ov_mount_save);
HOST_OVERRIDE(S_MOUNT_SAVE_RO, ov_mount_save_ro);
HOST_OVERRIDE(S_SAVE_EXISTS, ov_save_exists);
HOST_OVERRIDE(S_MOUNT_TEMP, ov_mount_temp);
HOST_OVERRIDE(S_MOUNT_SDCARD, ov_mount_sdcard);
HOST_OVERRIDE(S_UNMOUNT, ov_unmount);
HOST_OVERRIDE(S_COMMIT, ov_commit);
HOST_OVERRIDE(S_CREATE_CACHE, ov_create_cache);
HOST_OVERRIDE(S_DELETE_CACHE, ov_delete_cache);
HOST_OVERRIDE(S_MOUNT_CACHE, ov_mount_cache);
HOST_OVERRIDE(S_OPEN_CACHE_LIST, ov_open_cache_list);
HOST_OVERRIDE(S_READ_CACHE_LIST, ov_read_cache_list);
HOST_OVERRIDE(S_CLOSE_CACHE_LIST, ov_close_cache_list);
HOST_OVERRIDE(S_SET_PRIORITY, ov_set_priority);
HOST_OVERRIDE(S_ENTRY_COUNT, ov_entry_count);
HOST_OVERRIDE(S_DELETE_DIRECTORY, ov_delete_directory);
HOST_OVERRIDE(S_CLEAN_RECURSIVE, ov_clean_recursive);
HOST_OVERRIDE(S_RENAME_DIRECTORY, ov_rename_directory);
HOST_OVERRIDE(S_CREATE_FILE_OPT, ov_create_file_opt);
HOST_OVERRIDE(S_READ_EXACT_OPT, ov_read_exact_opt);
HOST_OVERRIDE(S_READ_AT_ONCE, ov_read_at_once);
HOST_OVERRIDE(S_WRITE_AT_ONCE, ov_write_at_once);
HOST_OVERRIDE(S_OPEN_MODE, ov_open_mode);
HOST_OVERRIDE(S_QUERY_RANGE, ov_query_range);
HOST_OVERRIDE(S_TIME_STAMP, ov_time_stamp);
HOST_OVERRIDE(S_TIME_STAMP_RAW, ov_time_stamp_raw);
HOST_OVERRIDE(S_FREE_SPACE, ov_free_space);
HOST_OVERRIDE(S_TOTAL_SPACE, ov_total_space);
HOST_OVERRIDE(S_IS_MOUNTED, ov_is_mounted);
HOST_OVERRIDE(S_IS_PATH_MOUNTED, ov_is_path_mounted);
HOST_OVERRIDE(S_COMMIT_SAVE, ov_commit_save);
HOST_OVERRIDE(S_MOUNT_CACHE0, ov_mount_cache0);
HOST_OVERRIDE(S_SAVE_EXISTS_UID, ov_save_exists_uid);
HOST_OVERRIDE(S_SAVE_EXISTS_OUT, ov_save_exists_out);

// ---- --probe-fs
// Every check calls the overrides the way guest code does: by synthetic address through rt_call, with AAPCS64
// arguments in a Cpu, on this (probe) thread. Prints counts only, never RomFS paths.
static const char *const probe_symbols[] = {
    S_OPEN_FILE, S_FILE_SIZE, S_CLOSE_FILE, S_ENTRY_TYPE, S_READ_FILE, S_READ_OPTIONS, S_READ_EXACT, S_WRITE_FILE,
    S_SET_FILE_SIZE, S_FLUSH_FILE, S_CREATE_FILE, S_DELETE_FILE, S_RENAME_FILE, S_CREATE_DIRECTORY, S_DELETE_RECURSIVE,
    S_OPEN_DIRECTORY, S_READ_DIRECTORY, S_CLOSE_DIRECTORY, S_MOUNT_SAVE, S_MOUNT_SAVE_RO, S_SAVE_EXISTS, S_MOUNT_TEMP,
    S_UNMOUNT, S_COMMIT, S_CREATE_CACHE, S_DELETE_CACHE, S_MOUNT_CACHE, S_OPEN_CACHE_LIST, S_READ_CACHE_LIST,
    S_CLOSE_CACHE_LIST, S_SET_PRIORITY, S_MOUNT_ROM, S_QUERY_CACHE, S_INITIALIZE, S_ENTRY_COUNT, S_DELETE_DIRECTORY,
    S_CLEAN_RECURSIVE, S_RENAME_DIRECTORY, S_CREATE_FILE_OPT, S_READ_EXACT_OPT, S_READ_AT_ONCE, S_WRITE_AT_ONCE,
    S_OPEN_MODE, S_QUERY_RANGE, S_TIME_STAMP, S_TIME_STAMP_RAW, S_FREE_SPACE, S_TOTAL_SPACE, S_IS_MOUNTED,
    S_IS_PATH_MOUNTED, S_COMMIT_SAVE, S_MOUNT_CACHE0, S_SAVE_EXISTS_UID, S_SAVE_EXISTS_OUT, S_MOUNT_ROM_NOCACHE,
    S_MOUNT_SDCARD};
#define NPROBE ((int)(sizeof probe_symbols / sizeof *probe_symbols))
#define SAMPLES 64
#define HEAD_BYTES (8u << 20)      // a sampled file is compared whole up to this size, else head and tail
#define TAIL_BYTES (64u << 10)

static uint64_t probe_addr[NPROBE];
static Cpu *pcpu;
static int failures, checks;
#define CHECK(cond, ...) \
    do { checks++; if (!(cond)) { failures++; printf("  FAIL: " __VA_ARGS__); putchar('\n'); } } while (0)

static uint64_t U(const void *p) { return (uint64_t)(uintptr_t)p; }
static int files_open(int i) { return files[i].h != NULL; }

// The override registered for sym, called through its synthetic address with up to 6 arguments. Returns x0.
static uint64_t fs_call(const char *sym, const uint64_t a[6]) {
    for (int i = 0; i < NPROBE; i++)
        if (!strcmp(probe_symbols[i], sym)) {
            for (int r = 0; r < 19; r++) pcpu->x[r] = 0xdead0000 + r;   // caller-saved garbage
            return rt_call(pcpu, probe_addr[i], 6, a[0], a[1], a[2], a[3], a[4], a[5]);
        }
    rt_fatal("probe-fs: %s is not a probed symbol", sym);
}
#define CALL(sym, ...) fs_call(sym, (const uint64_t[6]){__VA_ARGS__})
#define RES(sym, ...) ((uint32_t)CALL(sym, __VA_ARGS__))

static int64_t independent_read(PlatFile *f, uint8_t *buf, uint64_t n, uint64_t off) {
    uint64_t done = 0;
    while (done < n) {
        int64_t r = host_read_at(f, buf + done, (uint32_t)(n - done), off + done);
        if (r <= 0) return -1;
        done += (uint64_t)r;
    }
    return (int64_t)done;
}

// Read [pos, pos+n) of the open RomFS handle h through one of the three ReadFile overloads, and compare it with an
// independent read of romfs.bin at the index offset.
static int compare_range(PlatFile *image, uint64_t h, uint64_t offset, uint64_t pos, uint64_t n, int variant,
                         uint8_t *a, uint8_t *b) {
    uint64_t got = ~0ull;
    uint32_t r;
    int32_t option = 0;
    if (variant == 0) r = RES(S_READ_FILE, U(&got), h, pos, U(a), n);
    else if (variant == 1) r = RES(S_READ_OPTIONS, U(&got), h, pos, U(a), n, U(&option));
    else r = RES(S_READ_EXACT, h, pos, U(a), n), got = r ? ~0ull : n;
    if (r || got != n) return 0;
    if (independent_read(image, b, n, offset + pos) != (int64_t)n) return 0;
    return !memcmp(a, b, n);
}

static void probe_paths(void) {
    static const struct { const char *path, *want; } cases[] = {
        {"rom:/a/b.bin", "a/b.bin"}, {"rom://a/b.bin", "a/b.bin"}, {"rom:///a/b.bin", "a/b.bin"},
        {"rom:/a", "a"},             {"rom:/../main", NULL},       {"rom://../a", NULL},
        {"rom:/a/../b", NULL},       {"rom:/a/./b", NULL},         {"rom:/a//b", NULL},
        {"rom:/a\\b", NULL},         {"rom:/", NULL},              {"rom://", NULL},
        {"rom:a", NULL},             {"ro:/a", NULL},              {"romx:/a", NULL},
        {"rom:/.", NULL},            {"rom:/..", NULL},            {"ROM:/a", NULL},
    };
    int bad = 0;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; i++) {
        const char *got = romfs_path_relative("rom", cases[i].path);
        if (cases[i].want ? !got || strcmp(got, cases[i].want) : got != NULL) {
            bad++;
            printf("  FAIL: romfs_path_relative(\"rom\", \"%s\") = %s%s%s\n", cases[i].path, got ? "\"" : "",
                   got ? got : "NULL", got ? "\"" : "");
        }
    }
    checks++;
    failures += bad > 0;
    CHECK(!romfs_path_relative(NULL, "rom:/a") && !romfs_path_relative("", ":/a") && !romfs_path_relative("rom", NULL),
          "romfs_path_relative accepts an empty mount or path");
    printf("paths: %u romfs_path.h normalisation cases: %s\n", (unsigned)(sizeof cases / sizeof *cases),
           bad ? "FAIL" : "ok");
}

static uint64_t probe_romfs(void) {
    uint64_t count = romfs_file_count(), cache = ~0ull;
    CHECK(RES(S_QUERY_CACHE, U(&cache)) == 0 && cache == 0, "QueryMountRomCacheSize");
    CHECK(RES(S_MOUNT_ROM, U("rom"), 0, 0) == 0, "MountRom(\"rom\")");
    CHECK(RES(S_MOUNT_ROM, U("rom"), 0, 0) == 0, "MountRom(\"rom\") again");
    CHECK(RES(S_MOUNT_ROM, U("../x"), 0, 0) == FS_R_INVALID, "MountRom with a bad name");
    probe_paths();

    PlatFile *image = plat_file_open(romfs_image_path());
    if (!image) rt_fatal("probe-fs: cannot open the RomFS image");
    uint8_t *a = malloc(HEAD_BYTES), *b = malloc(HEAD_BYTES);
    need(a && b, "probe buffers");
    uint64_t step = count / SAMPLES, bytes = 0, sampled = 0, deep = 0, high = 0, largest = 0, lsize = 0;
    char path[4200], sample[4200] = "";
    for (uint64_t i = 0, size; i < count; i++)
        if (romfs_entry(i, NULL, &size) && size > lsize) largest = i, lsize = size;
    for (uint64_t k = 0; k <= SAMPLES && step; k++) {   // k == SAMPLES: the largest file, beyond the 64
        uint64_t i = k < SAMPLES ? k * step : largest, off, size, h = 0;
        int64_t fsize = -1;
        int type = -1;
        const char *name = romfs_entry(i, &off, &size);
        snprintf(path, sizeof path, "rom:/%s", name);
        if (!*sample && strchr(name, '/') && size >= 256) snprintf(sample, sizeof sample, "%s", name);
        int ok = RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 && type == FS_ENTRY_FILE;
        ok = ok && RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ) == 0 && romfs_handle(h);
        ok = ok && RES(S_FILE_SIZE, U(&fsize), h) == 0 && (uint64_t)fsize == size;
        uint64_t head = size < HEAD_BYTES ? size : HEAD_BYTES;
        ok = ok && compare_range(image, h, off, 0, head, (int)(k % 3), a, b);
        bytes += head;
        if (size > HEAD_BYTES) {
            uint64_t tail = size - TAIL_BYTES;
            ok = ok && compare_range(image, h, off, tail, TAIL_BYTES, (int)((k + 1) % 3), a, b);
            bytes += TAIL_BYTES;
            deep += k < SAMPLES;
        }
        high += k < SAMPLES && off >= (1ull << 32);
        uint64_t got = ~0ull;
        ok = ok && RES(S_READ_FILE, U(&got), h, size, U(a), 1) == 0 && got == 0;          // at EOF: 0 bytes
        ok = ok && RES(S_READ_FILE, U(&got), h, size + 1, U(a), 1) == FS_R_INVALID;      // past EOF
        if (h) CALL(S_CLOSE_FILE, h);
        CHECK(ok, "sampled RomFS file %llu (index row %llu)", (unsigned long long)k, (unsigned long long)i);
        sampled += ok && k < SAMPLES;
    }
    printf("romfs: %llu of %d sampled files equal romfs.bin at their index offset (%llu at offsets past 4 GiB, %llu "
           "over 8 MiB compared by head and tail, %.1f MiB compared), EOF reads ok\n", (unsigned long long)sampled,
           SAMPLES, (unsigned long long)high, (unsigned long long)deep, bytes / 1048576.0);
    printf("romfs: largest file (%.1f MiB): head and tail equal romfs.bin\n", lsize / 1048576.0);

    // The same file under "rom:/", "rom://" and "rom:///"; its folder is a directory; traversal and writes refused.
    uint64_t h = 0, off, size, got = 0;
    int type = -1;
    need(*sample, "no sampled file in a folder");
    uint64_t si = 0;
    while (strcmp(romfs_entry(si, &off, &size), sample)) si++;
    int same = 1;
    for (int slashes = 1; slashes <= 3; slashes++) {
        snprintf(path, sizeof path, "rom:%.*s%s", slashes, "///", sample);
        same &= RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 && type == FS_ENTRY_FILE;
        if (RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ)) {
            same = 0;
            continue;
        }
        same &= RES(S_READ_FILE, U(&got), h, 0, U(a), 256) == 0 && got == 256;
        same &= independent_read(image, b, 256, off) == 256 && !memcmp(a, b, 256);
        CALL(S_CLOSE_FILE, h);
    }
    CHECK(same, "rom:/, rom:// and rom:/// do not open the same file");
    snprintf(path, sizeof path, "rom:/%.*s", (int)(strrchr(sample, '/') - sample), sample);
    CHECK(RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 && type == FS_ENTRY_DIRECTORY, "a sampled file's folder");
    snprintf(path, sizeof path, "rom://../%s", sample);
    CHECK(RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ) == FS_R_PATH_NOT_FOUND, "rom://../<file> opens");
    snprintf(path, sizeof path, "rom:/%s.absent", sample);
    CHECK(RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ) == FS_R_PATH_NOT_FOUND, "an absent file opens");
    uint32_t traversal = RES(S_OPEN_FILE, U(&h), U("rom:/../main"), FS_OPEN_READ);
    uint32_t write_open = RES(S_OPEN_FILE, U(&h), U("rom:/absent"), FS_OPEN_WRITE);
    snprintf(path, sizeof path, "rom:/%s", sample);
    uint32_t write_existing = RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ | FS_OPEN_WRITE);
    printf("romfs: rom:/, rom://, rom:/// same file: %s; rom:/../main -> %#x; write open -> %#x, %#x\n",
           same ? "ok" : "FAIL", traversal, write_open, write_existing);
    CHECK(traversal == FS_R_PATH_NOT_FOUND, "rom:/../main -> %#x, expected 0x202", traversal);
    CHECK(write_open == FS_R_UNSUPPORTED_OPEN && write_existing == FS_R_UNSUPPORTED_OPEN,
          "write open -> %#x/%#x, expected 0x6402", write_open, write_existing);

    // Overlays (TOTK_ROMFS_PATCHES, TOTK_ROMFS_MODS): served in place of the original, added files and their folders
    // exist, bytes equal the overlay file.
    size_t nov = romfs_overlay_count(), ovok = 0;
    for (size_t k = 0; k < nov; k++) {
        const char *file;
        uint64_t osize;
        int is_added;
        const char *name = romfs_overlay(k, &file, &osize, &is_added);
        snprintf(path, sizeof path, "rom:/%s", name);
        int ok = RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 && type == FS_ENTRY_FILE;
        char *slash = strrchr(path, '/');
        if (is_added && slash > path + 5) {
            *slash = 0;
            ok = ok && RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 && type == FS_ENTRY_DIRECTORY;
            *slash = '/';
        }
        int64_t fsize = -1;
        uint64_t n = osize < HEAD_BYTES ? osize : HEAD_BYTES;
        ok = ok && RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ) == 0;
        if (ok) {
            ok = RES(S_FILE_SIZE, U(&fsize), h) == 0 && (uint64_t)fsize == osize &&
                 RES(S_READ_FILE, U(&got), h, 0, U(a), n) == 0 && got == n;
            CALL(S_CLOSE_FILE, h);
        }
        PlatFile *of = plat_file_open(file);
        ok = ok && of && independent_read(of, b, n, 0) == (int64_t)n && !memcmp(a, b, n);
        if (of) plat_file_close(of);
        CHECK(ok, "overlay %zu (%s)", k, is_added ? "added" : "replacement");
        ovok += ok;
    }
    if (nov) printf("romfs: %zu of %zu overlay files served from their overlay\n", ovok, nov);
    plat_file_close(image);
    free(a);
    free(b);
    return count;
}

// ---- RomFS folders: every listing against an independent scan of the index rows and the overlays
// The expected entries of RomFS folder rel ("" = root) into dirs and files (Listing, name order not kept): every index
// row and every added overlay file under it, a file with the size it is served with.
static void rom_expect_add(Listing *dirs, Listing *files, const char *name, size_t n, uint64_t i, int added,
                           uint64_t size) {
    const char *rest = name + n, *slash = strchr(rest, '/');
    if (!slash) {
        if (!added) {   // a replacement overlay serves its own size
            size_t nov = romfs_overlay_count();
            for (size_t k = 0; k < nov; k++) {
                const char *file;
                uint64_t osize;
                int is_added;
                if (!strcmp(romfs_overlay(k, &file, &osize, &is_added), name) && !is_added) size = osize;
            }
        }
        listing_add(rest, PLAT_FS_FILE, size, files);
        return;
    }
    char comp[800];
    size_t len = (size_t)(slash - rest);
    if (len >= sizeof comp) return;
    memcpy(comp, rest, len);
    comp[len] = 0;
    for (int k = 0; k < dirs->n; k++)
        if (!strcmp(dirs->e[k].name, comp)) return;
    listing_add(comp, PLAT_FS_DIR, 0, dirs);
    (void)i;
}

static void rom_expect(const char *rel, Listing *dirs, Listing *files) {
    char pre[4200];
    size_t n = (size_t)snprintf(pre, sizeof pre, "%s%s", rel, *rel ? "/" : "");
    *dirs = (Listing){0}, *files = (Listing){0};
    uint64_t count = romfs_file_count(), size;
    for (uint64_t i = 0; i < count; i++) {
        const char *name = romfs_entry(i, NULL, &size);
        if (!strncmp(name, pre, n)) rom_expect_add(dirs, files, name, n, i, 0, size);
    }
    size_t nov = romfs_overlay_count();
    for (size_t k = 0; k < nov; k++) {
        const char *file;
        uint64_t osize;
        int is_added;
        const char *name = romfs_overlay(k, &file, &osize, &is_added);
        if (is_added && !strncmp(name, pre, n)) rom_expect_add(dirs, files, name, n, k, 1, osize);
    }
}

// One RomFS folder listed through the overrides and compared with rom_expect: the same names, kinds and sizes, folders
// before files, GetDirectoryEntryCount the total before, during and after the reads, the mode bits.
static int rom_dir_check(const char *mount, const char *rel, int *ndirs, int *nfiles) {
    char path[4300];
    snprintf(path, sizeof path, "%s:/%s", mount, rel);
    Listing dirs, files;
    rom_expect(rel, &dirs, &files);
    int want = dirs.n + files.n, ok = 1, got = 0, seen_file = 0, order = 1;
    *ndirs = dirs.n, *nfiles = files.n;
    uint64_t d = 0;
    int64_t count = -1, n = -1;
    static DirectoryEntry ents[5];
    ok &= RES(S_OPEN_DIRECTORY, U(&d), U(path), FS_DIR_DIRECTORIES | FS_DIR_FILES) == 0;
    ok &= ok && RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == want;
    char *used = calloc((size_t)want + 1, 1);
    need(used != NULL, "probe listing");
    while (ok && RES(S_READ_DIRECTORY, U(&n), U(ents), d, 5) == 0 && n > 0) {
        for (int64_t k = 0; k < n; k++) {
            int dir = ents[k].type == FS_ENTRY_DIRECTORY, found = 0;
            Listing *l = dir ? &dirs : &files;
            seen_file |= !dir;
            order &= !(dir && seen_file);
            for (int j = 0; j < l->n && !found; j++)
                if (!strcmp(l->e[j].name, ents[k].name) && (dir || (uint64_t)ents[k].size == l->e[j].size)) {
                    int slot = dir ? j : dirs.n + j;
                    found = !used[slot];
                    used[slot] = 1;
                }
            ok &= found;
            got++;
        }
        if (got == 5) ok &= RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == want;   // mid-read: still the total
    }
    ok &= got == want && order && RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == want;
    ok &= RES(S_READ_DIRECTORY, U(&n), U(ents), d, 5) == 0 && n == 0;
    if (d) CALL(S_CLOSE_DIRECTORY, d);
    free(used);
    ok &= RES(S_OPEN_DIRECTORY, U(&d), U(path), FS_DIR_DIRECTORIES) == 0 && RES(S_ENTRY_COUNT, U(&count), d) == 0 &&
          count == dirs.n;
    CALL(S_CLOSE_DIRECTORY, d);
    ok &= RES(S_OPEN_DIRECTORY, U(&d), U(path), FS_DIR_FILES | FS_DIR_NO_FILE_SIZE) == 0 &&
          RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == files.n;
    CALL(S_CLOSE_DIRECTORY, d);
    listing_free(dirs.e, dirs.n);
    listing_free(files.e, files.n);
    return ok;
}

// No RomFS index row lies under folder rel: only the overlays make it.
static int rom_overlay_only(const char *rel) {
    char pre[4200];
    size_t n = (size_t)snprintf(pre, sizeof pre, "%s/", rel);
    uint64_t lo = 0, hi = romfs_file_count();   // the index is sorted: the first row not below pre
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (strcmp(romfs_entry(mid, NULL, NULL), pre) < 0) lo = mid + 1;
        else hi = mid;
    }
    return lo == romfs_file_count() || strncmp(romfs_entry(lo, NULL, NULL), pre, n);
}

static void probe_romfs_dirs(void) {
    // the folders: the root, a top folder, a deep game folder, a folder only an added overlay file makes and a game
    // folder an added file joins, when the overlays have them
    char game[4200] = "", top[4200] = "", only[4200] = "", mixed[4200] = "";
    uint64_t count = romfs_file_count();
    const char *mid = romfs_entry(count / 2, NULL, NULL);
    snprintf(game, sizeof game, "%.*s", (int)(strrchr(mid, '/') - mid), mid);
    snprintf(top, sizeof top, "%.*s", (int)strcspn(mid, "/"), mid);
    size_t nov = romfs_overlay_count();
    for (size_t k = 0; k < nov; k++) {
        const char *file, *name;
        uint64_t osize;
        int is_added;
        name = romfs_overlay(k, &file, &osize, &is_added);
        const char *slash = strrchr(name, '/');
        if (!is_added || !slash) continue;
        char folder[4200];
        snprintf(folder, sizeof folder, "%.*s", (int)(slash - name), name);
        char *target = rom_overlay_only(folder) ? only : mixed;
        if (!*target) snprintf(target, 4200, "%s", folder);
    }
    const char *names[5] = {"", top, game, only, mixed};
    const char *what[5] = {"root", "top folder", "game folder", "overlay-only folder", "game folder with added files"};
    int listed = 0;
    for (int k = 0; k < 5; k++) {
        if (k >= 3 && !*names[k]) {
            printf("romfs dirs: no %s among the overlays (TOTK_ROMFS_MODS adds one)\n", what[k]);
            continue;
        }
        int nd = 0, nf = 0, ok = rom_dir_check("rom", names[k], &nd, &nf);
        CHECK(ok, "RomFS %s listing", what[k]);
        printf("romfs dirs: %s: %d folders, %d files: %s\n", what[k], nd, nf, ok ? "ok" : "FAIL");
        listed += ok;
    }

    // paths: the root with any number of '/', a trailing '/', the exact case only, a file is no folder
    char path[4300], file[4300];
    uint64_t d = 0, h = 0;
    int64_t n = -1;
    int type = -1;
    static DirectoryEntry ents[2];
    CHECK(RES(S_ENTRY_TYPE, U(&type), U("rom:/")) == 0 && type == FS_ENTRY_DIRECTORY, "GetEntryType(rom:/)");
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U("rom://"), 3) == 0, "OpenDirectory(rom://)");
    CALL(S_CLOSE_DIRECTORY, d);
    snprintf(path, sizeof path, "rom:/%s/", game);
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U(path), 3) == 0 && RES(S_ENTRY_TYPE, U(&type), U(path)) == 0 &&
          type == FS_ENTRY_DIRECTORY, "a RomFS folder with a trailing '/'");
    CALL(S_CLOSE_DIRECTORY, d);
    snprintf(path, sizeof path, "rom:/%s", game);
    char *letter = path + 5;
    while (*letter && !((*letter >= 'a' && *letter <= 'z') || (*letter >= 'A' && *letter <= 'Z'))) letter++;
    if (*letter) {
        *letter ^= 0x20;
        CHECK(RES(S_OPEN_DIRECTORY, U(&d), U(path), 3) == FS_R_PATH_NOT_FOUND &&
              RES(S_ENTRY_TYPE, U(&type), U(path)) == FS_R_PATH_NOT_FOUND, "a RomFS folder in another case");
        *letter ^= 0x20;
    }
    snprintf(file, sizeof file, "rom:/%s", mid);
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U(file), 3) == FS_R_PATH_NOT_FOUND, "OpenDirectory on a RomFS file");
    snprintf(file + strlen(file), sizeof file - strlen(file), "/");
    CHECK(RES(S_ENTRY_TYPE, U(&type), U(file)) == FS_R_PATH_NOT_FOUND, "GetEntryType on a RomFS file with '/'");
    snprintf(file, sizeof file, "rom:/%s", mid);
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U("rom:/absent-folder"), 3) == FS_R_PATH_NOT_FOUND, "an absent RomFS folder");
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U("rom:/../x"), 3) == FS_R_PATH_NOT_FOUND, "rom:/../x");
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U(path), 0) == FS_R_DIR_OPEN_MODE &&
          RES(S_OPEN_DIRECTORY, U(&d), U(path), 4) == FS_R_DIR_OPEN_MODE &&
          RES(S_OPEN_DIRECTORY, U(&d), U(path), 3 | 8) == FS_R_DIR_OPEN_MODE &&
          RES(S_OPEN_DIRECTORY, 0, U(path), 3) == FS_R_NULLPTR, "OpenDirectory mode and argument checks");
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U(path), 3) == 0 && RES(S_READ_DIRECTORY, U(&n), U(ents), d, 0) == 0 &&
          n == 0 && RES(S_READ_DIRECTORY, U(&n), U(ents), d, -1) == FS_R_INVALID_ARGUMENT &&
          RES(S_READ_DIRECTORY, U(&n), 0, d, 2) == FS_R_NULLPTR && RES(S_ENTRY_COUNT, 0, d) == FS_R_NULLPTR,
          "ReadDirectory and GetDirectoryEntryCount argument checks");
    CALL(S_CLOSE_DIRECTORY, d);
    // handles are freed at close: many more opens than the table holds
    int opened = 0;
    for (int k = 0; k < 4 * NDIRS; k++)
        if (!RES(S_OPEN_DIRECTORY, U(&d), U("rom:/"), 3)) opened++, CALL(S_CLOSE_DIRECTORY, d);
    CHECK(opened == 4 * NDIRS, "RomFS folder opens and closes: %d of %d", opened, 4 * NDIRS);

    // read-only: every change is refused with the sdk's RomFsFileSystem code
    snprintf(path, sizeof path, "rom:/%s", game);
    uint32_t w[10] = {RES(S_CREATE_FILE, U("rom:/new.bin"), 0), RES(S_CREATE_FILE_OPT, U("rom:/new.bin"), 0, 0),
                      RES(S_DELETE_FILE, U(file)), RES(S_CREATE_DIRECTORY, U("rom:/newdir")),
                      RES(S_DELETE_DIRECTORY, U(path)), RES(S_DELETE_RECURSIVE, U(path)),
                      RES(S_CLEAN_RECURSIVE, U(path)), RES(S_RENAME_FILE, U(file), U("rom:/moved")),
                      RES(S_RENAME_DIRECTORY, U(path), U("rom:/moved")),
                      RES(S_WRITE_AT_ONCE, U("rom:/new.bin"), U(ents), 4)};
    int refused = 0;
    for (int k = 0; k < 10; k++) refused += w[k] == FS_R_ROMFS_WRITE;
    CHECK(refused == 10, "RomFS changes refused with %#x: %d of 10", FS_R_ROMFS_WRITE, refused);

    // files: open mode, QueryRange, the exact ReadFile with a ReadOption, ReadFileAtOnce, timestamps
    uint64_t size = 0, off = 0;
    romfs_entry(count / 2, &off, &size);
    static uint8_t info[0x40], whole[1 << 16], cmp[1 << 16];
    int32_t option = 0;
    int64_t fsize = 0;
    CHECK(RES(S_OPEN_FILE, U(&h), U(file), FS_OPEN_READ) == 0 && (CALL(S_OPEN_MODE, h) & 0xffffffff) == FS_OPEN_READ &&
          RES(S_FILE_SIZE, U(&fsize), h) == 0, "a RomFS file's open mode");
    memset(info, 0xff, sizeof info);
    int zero = 1;
    uint32_t qr = RES(S_QUERY_RANGE, U(info), h, 0, fsize);
    for (unsigned k = 0; k < sizeof info; k++) zero &= !info[k];
    CHECK(qr == 0 && zero && RES(S_QUERY_RANGE, U(info), h, -1, 1) == FS_R_INVALID_OFFSET &&
          RES(S_QUERY_RANGE, U(info), h, fsize + 1, 1) == FS_R_OUT_OF_RANGE &&
          RES(S_QUERY_RANGE, 0, h, 0, 1) == FS_R_NULLPTR, "QueryRange on a RomFS file");
    uint64_t take = fsize < (int64_t)sizeof whole ? (uint64_t)fsize : sizeof whole;
    CHECK(RES(S_READ_EXACT_OPT, h, 0, U(whole), take, U(&option)) == 0 &&
          RES(S_READ_EXACT_OPT, h, fsize - 1, U(info), 2, U(&option)) == FS_R_OUT_OF_RANGE,
          "ReadFile(FileHandle, ..., ReadOption) on a RomFS file");
    CALL(S_CLOSE_FILE, h);
    if ((uint64_t)fsize <= sizeof whole) {
        memset(cmp, 0, sizeof cmp);
        CHECK(RES(S_READ_AT_ONCE, U(file), U(cmp), fsize) == 0 && !memcmp(cmp, whole, (size_t)fsize) &&
              RES(S_READ_AT_ONCE, U(file), U(cmp), fsize + 1) == FS_R_INVALID_SIZE &&
              RES(S_READ_AT_ONCE, U("rom:/absent.bin"), U(cmp), 1) == FS_R_PATH_NOT_FOUND, "ReadFileAtOnce on the RomFS");
    }
    FileTimeStampRaw ts = {{0}, 0, {0}};
    CHECK(RES(S_TIME_STAMP_RAW, U(&ts), U(file)) == FS_R_NOT_IMPLEMENTED &&
          RES(S_TIME_STAMP, U(&ts), U(file)) == FS_R_NOT_IMPLEMENTED, "RomFS timestamps");

    // space and mounts
    int64_t space = -1;
    CHECK(RES(S_FREE_SPACE, U(&space), U("rom")) == 0 && space == 0 && RES(S_FREE_SPACE, U(&space), U("rom:/")) == 0 &&
          RES(S_FREE_SPACE, U(&space), U(path)) == FS_R_INVALID_MOUNT_NAME &&
          RES(S_TOTAL_SPACE, U(&space), U("rom:/")) == FS_R_ROMFS_TOTAL_SPACE &&
          RES(S_FREE_SPACE, 0, U("rom")) == FS_R_NULLPTR, "RomFS free and total space");
    CHECK((CALL(S_IS_MOUNTED, U("rom")) & 0xff) == 1 && (CALL(S_IS_MOUNTED, U("absent")) & 0xff) == 0 &&
          (CALL(S_IS_PATH_MOUNTED, U(file)) & 0xff) == 1 && (CALL(S_IS_PATH_MOUNTED, U("absent:/x")) & 0xff) == 0 &&
          (CALL(S_IS_PATH_MOUNTED, U("@Host:/x")) & 0xff) == 0 && (CALL(S_IS_PATH_MOUNTED, 0) & 0xff) == 0,
          "IsMounted, IsPathMounted (RomFS)");
    // a second RomFS name (MountRom without a cache): the same files and folders; Unmount takes it, not the first
    char file2[4300];
    snprintf(file2, sizeof file2, "rom2:/%s", mid);
    int nd = 0, nf = 0;
    CHECK(RES(S_MOUNT_ROM_NOCACHE, U("rom2")) == 0 && (CALL(S_IS_MOUNTED, U("rom2")) & 0xff) == 1 &&
          RES(S_OPEN_FILE, U(&h), U(file2), FS_OPEN_READ) == 0 && rom_dir_check("rom2", game, &nd, &nf),
          "a second RomFS mount name");
    if (h) CALL(S_CLOSE_FILE, h);
    CALL(S_UNMOUNT, U("rom2"));
    CALL(S_UNMOUNT, U("rom"));
    CHECK((CALL(S_IS_MOUNTED, U("rom2")) & 0xff) == 0 && RES(S_OPEN_FILE, U(&h), U(file2), FS_OPEN_READ) ==
          FS_R_PATH_NOT_FOUND && (CALL(S_IS_MOUNTED, U("rom")) & 0xff) == 1, "Unmount of RomFS names");
    printf("romfs dirs: %d folders listed equal to the index scan; paths, modes, %d handle reuses, read-only refusals, "
           "QueryRange, exact reads, ReadFileAtOnce, timestamps, space, IsMounted, a second mount name: %s\n", listed,
           4 * NDIRS, failures ? "see FAIL lines" : "ok");
}

// ---- save transactions: restarts, uncommitted and committed changes, a crash at every step of a Commit
// The process dies here: the save mount goes without Unmount, and the next start runs save_recover and mounts again.
static void probe_restart(const uint64_t *uid) {
    plat_mutex_lock(&lock);
    for (int i = 0; i < NMOUNTS; i++)
        if (mounts[i].kind == M_SAVE) mounts[i].kind = M_FREE;
    plat_mutex_unlock(&lock);
    save_mounts = tx_crash_at = tx_dead = 0;
    plat_xchg32(&save_dirty, 0);
    save_recover();
    CHECK(RES(S_MOUNT_SAVE, U("save"), U(uid)) == 0, "MountSaveData after a restart");
}

// Commit through the override, then wait for its background thread, as the checks read the disk next.
static uint32_t tx_commit(void) {
    uint32_t r = RES(S_COMMIT, U("save"));
    fs_save_flush();
    return r;
}

#define TX_SIZE 4096
static uint8_t tx_buf[TX_SIZE];

// Fill a save file, created when absent, with byte g through the overrides.
static int tx_write(const char *path, int g) {
    uint64_t h = 0;
    int32_t no_flush = 0;
    memset(tx_buf, g, sizeof tx_buf);
    uint32_t r = RES(S_CREATE_FILE, U(path), TX_SIZE);
    if ((r && r != FS_R_ALREADY_EXISTS) || RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_WRITE)) return 0;
    int ok = RES(S_WRITE_FILE, h, 0, U(tx_buf), TX_SIZE, U(&no_flush)) == 0;
    CALL(S_CLOSE_FILE, h);
    return ok;
}

static int tx_byte(int ok) {
    for (int i = 1; ok && i < TX_SIZE; i++) ok = tx_buf[i] == tx_buf[0];
    return ok ? tx_buf[0] : -2;
}

// The byte a save file is filled with, read through the overrides; -1 absent, -2 short or mixed.
static int tx_read(const char *path) {
    uint64_t h = 0, got = 0;
    if (RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_READ)) return -1;
    int ok = RES(S_READ_FILE, U(&got), h, 0, U(tx_buf), TX_SIZE) == 0 && got == TX_SIZE;
    CALL(S_CLOSE_FILE, h);
    return tx_byte(ok);
}

// The same, read from the committed save on disk.
static int tx_read_committed(const char *name) {
    char *p = join(save_root, name);
    PlatFile *f = plat_file_open(p);
    free(p);
    if (!f) return -1;
    int ok = independent_read(f, tx_buf, TX_SIZE, 0) == TX_SIZE;
    plat_file_close(f);
    return tx_byte(ok);
}

// Hard links of a file of the committed save on disk; 0 when absent.
static int tx_links_committed(const char *name) {
    char *p = join(save_root, name);
    int links = plat_fs_links(p);
    free(p);
    return links;
}

static int count_dirs(const char *dir) {
    Listing l;
    list_dir(dir, &l);
    int n = 0;
    for (int i = 0; i < l.n; i++) n += l.e[i].kind == PLAT_FS_DIR && l.e[i].name[0] != '.';
    listing_free(l.e, l.n);
    return n;
}

static void probe_save_tx(const uint64_t *uid) {
    const char *a = "save:/tx_a.sav", *b = "save:/tx_b.sav";
    uint64_t h = 0;
    CHECK(tx_write(a, 1) && tx_write(b, 1) && tx_commit() == 0 && tx_read_committed("tx_a.sav") == 1,
          "Commit of generation 1");

    // uncommitted changes: the game reads them; the committed save and the next start do not see them
    CHECK(tx_write(a, 2) && tx_write("save:/tx_c.sav", 2), "uncommitted writes");
    CHECK(tx_read(a) == 2 && tx_read("save:/tx_c.sav") == 2, "reads do not see the game's uncommitted writes");
    CHECK(tx_read_committed("tx_a.sav") == 1 && tx_read_committed("tx_c.sav") == -1,
          "an uncommitted write reached the committed save");
    probe_restart(uid);
    CHECK(tx_read(a) == 1 && tx_read("save:/tx_c.sav") == -1, "an uncommitted write survived a restart");

    // committed changes survive a restart; an Unmount without Commit drops changes
    CHECK(tx_write(a, 3) && tx_write(b, 3) && tx_commit() == 0, "Commit of generation 3");
    probe_restart(uid);
    CHECK(tx_read(a) == 3 && tx_read(b) == 3, "a commit lost in a restart");
    CHECK(tx_write(a, 4), "write before Unmount");
    CALL(S_UNMOUNT, U("save"));
    CHECK(RES(S_MOUNT_SAVE, U("save"), U(uid)) == 0 && tx_read(a) == 3, "Unmount without Commit kept the change");

    // a crash at step k of a Commit, k = 1, 2, ... until a Commit completes: the next start sees all of the old
    // generation or all of the new one
    int committed = 3, gen = 4, steps = 0, olds = 0, news = 0, mixed = 0;
    for (int k = 1; k < 64; k++) {
        int next = ++gen, ok = tx_write(a, next) && tx_write(b, next);
        tx_crash_at = k;
        uint32_t r = tx_commit();
        int died = tx_dead;
        tx_crash_at = 0;
        if (!died) {
            steps = k - 1;
            CHECK(ok && r == 0 && tx_read_committed("tx_a.sav") == next && tx_read_committed("tx_b.sav") == next,
                  "Commit after the crash points");
            committed = next;
            break;
        }
        probe_restart(uid);
        int va = tx_read(a), vb = tx_read(b);
        if (va == committed && vb == committed) olds++;
        else if (va == next && vb == next) news++, committed = next;
        else mixed++;
        CHECK(ok && (va == vb) && (va == committed), "crash at commit step %d: tx_a %d, tx_b %d (old %d, new %d)", k,
              va, vb, committed, next);
        CHECK(!exists(new_root) && !exists(old_root) && !*ready_root, "crash at commit step %d: staging left after "
              "recovery", k);
    }
    CHECK(steps >= 4 && olds && news && !mixed, "crash points: %d (%d old, %d new, %d mixed)", steps, olds, news,
          mixed);
    int backups = count_dirs(backup_root);
    CHECK(backups == SAVE_BACKUPS, "save-backup holds %d saves", backups);

    CHECK(backup_name("20240229-235959-999") && backup_name("20240229-235959-999-1") &&
          backup_name("20240229-235959-999-001") && !backup_name("20230229-235959-999") &&
          !backup_name("20240229-235959-999-") && !backup_name("20240229-235959-999-000"),
          "save backup timestamp and collision suffixes");
    CHECK(backup_cmp("20240229-235959-999-9", "20240229-235959-999-010") < 0 &&
          backup_cmp("20240229-235959-999-99999", "20240229-235959-999-100000") < 0 &&
          backup_cmp("20240229-235959-999-99999", "20240301-000000-000") < 0,
          "save backup order across a collision or date change");
    char *manual = join(backup_root, "1-before-update");
    char *renamed = join(backup_root, "20000101-000000-000-manual");
    make_dirs(manual);
    make_dirs(renamed);
    // A restored archive may contain more automatic backups than one directory listing batch.
    for (int i = 0; i < 70; i++) {
        char name[48];
        snprintf(name, sizeof name, "20000101-000000-%03d", i);
        char *path = join(backup_root, name);
        make_dirs(path);
        free(path);
    }

    // a Commit writes the changed file and links the unchanged one to the committed save it replaces
    int kept = committed;
    CHECK(tx_write(a, ++gen) && tx_commit() == 0 && tx_read_committed("tx_a.sav") == gen &&
          tx_read_committed("tx_b.sav") == kept && tx_links_committed("tx_b.sav") >= 2 &&
          tx_links_committed("tx_a.sav") == 1, "Commit of one changed file: tx_a %d links, tx_b %d links",
          tx_links_committed("tx_a.sav"), tx_links_committed("tx_b.sav"));
    committed = gen;
    CHECK(exists(manual) && exists(renamed) && count_dirs(backup_root) == SAVE_BACKUPS + 2,
          "save rotation pruned a manual folder or retained too many automatic backups");
    free(manual);
    free(renamed);

    // a Commit that changed no byte (the game rewrites its files at start) makes no new save and no backup
    int nbefore, nafter;
    BackupName *before = backup_names(&nbefore);
    CHECK(tx_write(a, committed) && tx_commit() == 0 && tx_read_committed("tx_a.sav") == committed,
          "Commit of unchanged bytes");
    BackupName *after = backup_names(&nafter);
    CHECK(nafter == nbefore && !memcmp(before, after, (size_t)nbefore * sizeof *before),
          "a Commit of unchanged bytes made a backup");
    free(before);
    free(after);

    // the background commit: a write right after Commit waits for it and stays out of it; an Unmount right after
    // Commit waits for it and keeps it
    int queued = ++gen;
    CHECK(tx_write(a, queued) && RES(S_COMMIT, U("save")) == 0 && tx_write(a, ++gen) && tx_read(a) == gen &&
          tx_read_committed("tx_a.sav") == queued, "a write right after Commit: committed tx_a %d, expected %d",
          tx_read_committed("tx_a.sav"), queued);
    CHECK(RES(S_COMMIT, U("save")) == 0, "Commit before Unmount");
    CALL(S_UNMOUNT, U("save"));
    CHECK(tx_read_committed("tx_a.sav") == gen && RES(S_MOUNT_SAVE, U("save"), U(uid)) == 0 && tx_read(a) == gen,
          "an Unmount right after Commit lost it");
    committed = gen;

    // a file of the committed save held open by another program (a virus scanner, Explorer's preview, a sync tool):
    // Windows refuses to rename a directory with an open file under it, so the committed save cannot be swapped out.
    // The game and a restart still see every Commit, and the first start after the file is closed swaps them in.
    char *held_path = join(save_root, "tx_b.sav");
    PlatFile *held = plat_fs_open(held_path, 0, NULL);
    free(held_path);
    int pending = ++gen;
    CHECK(held && tx_write(a, pending) && tx_commit() == 0, "Commit with a committed file held open");
    probe_restart(uid);
    CHECK(tx_read(a) == pending, "a Commit made while a committed file was held open, after a restart: tx_a %d, "
          "expected %d", tx_read(a), pending);
    pending = ++gen;
    CHECK(tx_write(a, pending) && tx_commit() == 0 && tx_read(a) == pending, "a second Commit while held open");
    if (held) plat_file_close(held);
    probe_restart(uid);
    CHECK(tx_read(a) == pending && tx_read_committed("tx_a.sav") == pending && tx_read_committed("tx_b.sav") == kept,
          "the held-open Commits after the file was closed and a restart: tx_a %d, on disk %d, expected %d",
          tx_read(a), tx_read_committed("tx_a.sav"), pending);
    committed = pending;

    // A file held without delete sharing leaves a partly deleted older commit. It must never win a later restart.
    char *older = join(tx_root, "ready-0000000001");
    CHECK(!move_dir(save_root, older, MOVE_TRIES), "stage a pending save");
    ready_scan();
    held_path = join(older, "tx_a.sav");
    held = plat_file_open(held_path);
    free(held_path);
    free(older);
    committed = ++gen;
    CHECK(held && tx_write(a, committed) && tx_write(b, committed) && tx_commit() == 0, "supersede a held save");
    probe_restart(uid);
    CHECK(tx_read(a) == committed && tx_read(b) == committed, "a held older commit displaced the newest save");
    if (held) plat_file_close(held);
    probe_restart(uid);
    CHECK(tx_read_committed("tx_a.sav") == committed && tx_read_committed("tx_b.sav") == committed,
          "a superseded commit survived recovery");

    // the read-only mount shows the committed save and refuses changes
    CHECK(tx_write(a, 99) && RES(S_MOUNT_SAVE_RO, U("ro"), TOTK_APPLICATION_ID, U(uid)) == 0 &&
          tx_read("ro:/tx_a.sav") == committed && RES(S_OPEN_FILE, U(&h), U("ro:/tx_a.sav"), FS_OPEN_WRITE) ==
          FS_R_UNSUPPORTED_OPEN && RES(S_CREATE_FILE, U("ro:/x"), 0) == FS_R_UNSUPPORTED_OPEN &&
          RES(S_RENAME_FILE, U("save:/tx_a.sav"), U("ro:/y")) == FS_R_INVALID_PATH, "MountSaveDataReadOnly");
    CALL(S_UNMOUNT, U("ro"));
    CHECK(RES(S_DELETE_FILE, U(a)) == 0 && RES(S_DELETE_FILE, U(b)) == 0 && tx_commit() == 0 &&
          tx_read_committed("tx_a.sav") == -1, "Commit of deletions");
    // a run that left read-only folders and files in the working copy (attributes another emulator's save carried):
    // the next start deletes them and names the failing path if it cannot
    char *ro_dir = join(work_root, "ro_dir"), *ro_file = join(ro_dir, "ro.sav");
    CHECK(!plat_fs_mkdir(ro_dir) && plat_file_write(ro_file, "x", 1) && plat_file_set_readonly(ro_file, 1) &&
          plat_file_set_readonly(ro_dir, 1), "read-only leftovers in the working copy");
    probe_restart(uid);
    CHECK(!exists(ro_dir), "the next start deleted a working copy with read-only folders");
    free(ro_dir);
    free(ro_file);
    printf("save tx: uncommitted writes visible to the game and dropped by a restart and by Unmount, commits kept; a "
           "crash at each of %d commit steps recovers to the old save %d times, the new one %d times, mixed %d "
           "times; %d backups\n", steps, olds, news, mixed, backups);
}

// ---- the folder and file calls on one storage mount (save, temporary, cache, SD card), error paths with them
static void probe_mount_ops(const char *m) {
    char p[16][128];
    const char *const leaf[16] = {"d", "d/a", "d/b", "d/sub", "d/sub/c", "d/w", "absent", "d/sub2", "d/sub2/x", "",
                                  "d/w2", "e", "d/absent", "", "", ""};
    for (int k = 0; k < 16; k++) snprintf(p[k], sizeof p[k], "%s:/%s", m, leaf[k]);
    static uint8_t data[100], back[100], info[0x40];
    for (unsigned k = 0; k < sizeof data; k++) data[k] = (uint8_t)(k * 13 + 1);
    uint64_t d = 0, h = 0;
    int64_t count = -1, space = -1, total = -1;
    int type = -1;
    int32_t option = 0;
    static DirectoryEntry ents[4];
    int ok = 1, step = 0;
#define STEP(c) do { step++; if (!(c)) { ok = 0; printf("  FAIL: %s: step %d: %s\n", m, step, #c); } } while (0)
    STEP(RES(S_CREATE_DIRECTORY, U(p[0])) == 0 && RES(S_CREATE_FILE, U(p[1]), 10) == 0 &&
         RES(S_CREATE_FILE_OPT, U(p[2]), 0, 0) == 0 && RES(S_CREATE_DIRECTORY, U(p[3])) == 0 &&
         RES(S_CREATE_FILE, U(p[4]), 1) == 0);
    STEP(RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 3) == 0 && RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == 3 &&
         RES(S_READ_DIRECTORY, U(&count), U(ents), d, 4) == 0 && count == 3 && RES(S_ENTRY_COUNT, U(&count), d) == 0 &&
         count == 3);
    CALL(S_CLOSE_DIRECTORY, d);
    STEP(RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 1) == 0 && RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == 1);
    CALL(S_CLOSE_DIRECTORY, d);
    STEP(RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 2 | FS_DIR_NO_FILE_SIZE) == 0 && RES(S_ENTRY_COUNT, U(&count), d) == 0 &&
         count == 2);
    CALL(S_CLOSE_DIRECTORY, d);
    STEP(RES(S_OPEN_DIRECTORY, U(&d), U(p[1]), 3) == FS_R_PATH_NOT_FOUND &&
         RES(S_OPEN_DIRECTORY, U(&d), U(p[6]), 3) == FS_R_PATH_NOT_FOUND &&
         RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 0) == FS_R_DIR_OPEN_MODE &&
         RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 5) == FS_R_DIR_OPEN_MODE);

    // whole-file calls
    STEP(RES(S_WRITE_AT_ONCE, U(p[5]), U(data), sizeof data) == 0 &&
         RES(S_WRITE_AT_ONCE, U(p[5]), U(data), sizeof data) == FS_R_ALREADY_EXISTS);
    memset(back, 0, sizeof back);
    STEP(RES(S_READ_AT_ONCE, U(p[5]), U(back), sizeof back) == 0 && !memcmp(back, data, sizeof data) &&
         RES(S_READ_AT_ONCE, U(p[5]), U(back), sizeof back - 1) == FS_R_INVALID_SIZE &&
         RES(S_READ_AT_ONCE, U(p[6]), U(back), 1) == FS_R_PATH_NOT_FOUND);
    STEP(RES(S_WRITE_AT_ONCE, U(p[10]), 0, 0) == 0 && RES(S_READ_AT_ONCE, U(p[10]), 0, 0) == 0);

    // a handle's open mode, QueryRange, the exact read with a ReadOption
    STEP(RES(S_OPEN_FILE, U(&h), U(p[5]), FS_OPEN_READ) == 0 && (CALL(S_OPEN_MODE, h) & 0xffffffff) == FS_OPEN_READ);
    memset(info, 0xff, sizeof info);
    int zero = 1;
    uint32_t qr = RES(S_QUERY_RANGE, U(info), h, 0, 10);
    for (unsigned k = 0; k < sizeof info; k++) zero &= !info[k];
    STEP(qr == 0 && zero && RES(S_QUERY_RANGE, U(info), h, sizeof data + 1, 1) == FS_R_OUT_OF_RANGE &&
         RES(S_QUERY_RANGE, U(info), h, -1, 1) == FS_R_INVALID_OFFSET);
    STEP(RES(S_READ_EXACT_OPT, h, 0, U(back), sizeof back, U(&option)) == 0 &&
         RES(S_READ_EXACT_OPT, h, 1, U(back), sizeof back, U(&option)) == FS_R_OUT_OF_RANGE);
    CALL(S_CLOSE_FILE, h);
    STEP(RES(S_OPEN_FILE, U(&h), U(p[5]), FS_OPEN_WRITE | FS_OPEN_APPEND) == 0 &&
         (CALL(S_OPEN_MODE, h) & 0xffffffff) == (FS_OPEN_WRITE | FS_OPEN_APPEND));
    CALL(S_CLOSE_FILE, h);
    STEP(RES(S_QUERY_RANGE, U(info), FILE_BASE + NFILES - 1, 0, 1) == FS_R_INVALID_ARGUMENT &&
         (CALL(S_OPEN_MODE, FILE_BASE + NFILES - 1) & 0xffffffff) == 0);

    // timestamps: every time the last write, the local-time flag clear; FileTimeStamp takes 0x19 bytes
    FileTimeStampRaw ts;
    static uint8_t dbg[0x20];
    memset(&ts, 0xee, sizeof ts);
    memset(dbg, 0xee, sizeof dbg);
    int64_t now = (int64_t)time(NULL);
    STEP(RES(S_TIME_STAMP_RAW, U(&ts), U(p[5])) == 0 && ts.time[0] == ts.time[1] && ts.time[1] == ts.time[2] &&
         ts.time[0] > now - 86400 && ts.time[0] < now + 86400 && !ts.is_local_time);
    STEP(RES(S_TIME_STAMP_RAW, U(&ts), U(p[0])) == 0 && RES(S_TIME_STAMP, U(dbg), U(p[0])) == 0 &&
         !memcmp(dbg, &ts, 0x19) && dbg[0x19] == 0xee);
    STEP(RES(S_TIME_STAMP_RAW, U(&ts), U(p[6])) == FS_R_PATH_NOT_FOUND && RES(S_TIME_STAMP, 0, U(p[5])) == FS_R_NULLPTR);

    // space, mounts
    STEP(RES(S_FREE_SPACE, U(&space), U(m)) == 0 && space > 0 && RES(S_FREE_SPACE, U(&space), U(p[9])) == 0 &&
         RES(S_TOTAL_SPACE, U(&total), U(p[9])) == 0 && total >= space &&
         RES(S_FREE_SPACE, U(&space), U(p[0])) == FS_R_INVALID_MOUNT_NAME &&
         RES(S_TOTAL_SPACE, U(&total), U(p[6])) == FS_R_PATH_NOT_FOUND);
    STEP((CALL(S_IS_MOUNTED, U(m)) & 0xff) == 1 && (CALL(S_IS_PATH_MOUNTED, U(p[6])) & 0xff) == 1 &&
         RES(S_MOUNT_ROM, U(m), 0, 0) == FS_R_ALREADY_EXISTS);

    // DeleteDirectory, RenameDirectory, CleanDirectoryRecursively
    STEP(RES(S_DELETE_DIRECTORY, U(p[0])) == FS_R_NOT_EMPTY && RES(S_DELETE_DIRECTORY, U(p[1])) == FS_R_PATH_NOT_FOUND &&
         RES(S_DELETE_DIRECTORY, U(p[6])) == FS_R_PATH_NOT_FOUND && RES(S_DELETE_DIRECTORY, U(p[9])) == FS_R_INVALID_PATH &&
         RES(S_DELETE_RECURSIVE, U(p[9])) == FS_R_INVALID_PATH);
    STEP(RES(S_RENAME_DIRECTORY, U(p[3]), U(p[7])) == 0 && RES(S_ENTRY_TYPE, U(&type), U(p[7])) == 0 &&
         type == FS_ENTRY_DIRECTORY && RES(S_ENTRY_TYPE, U(&type), U(p[3])) == FS_R_PATH_NOT_FOUND);
    STEP(RES(S_RENAME_DIRECTORY, U(p[1]), U(p[11])) == FS_R_PATH_NOT_FOUND &&
         RES(S_RENAME_DIRECTORY, U(p[0]), U(p[8])) == FS_R_INVALID_PATH &&
         RES(S_RENAME_DIRECTORY, U(p[7]), U(p[1])) == FS_R_ALREADY_EXISTS &&
         RES(S_RENAME_DIRECTORY, U(p[12]), U(p[11])) == FS_R_PATH_NOT_FOUND &&
         RES(S_RENAME_DIRECTORY, U(p[0]), U("nomount:/e")) == FS_R_PATH_NOT_FOUND);
    STEP(RES(S_CLEAN_RECURSIVE, U(p[0])) == 0 && RES(S_OPEN_DIRECTORY, U(&d), U(p[0]), 3) == 0 &&
         RES(S_ENTRY_COUNT, U(&count), d) == 0 && count == 0);
    CALL(S_CLOSE_DIRECTORY, d);
    STEP(RES(S_CLEAN_RECURSIVE, U(p[6])) == FS_R_PATH_NOT_FOUND && RES(S_DELETE_DIRECTORY, U(p[0])) == 0 &&
         RES(S_ENTRY_TYPE, U(&type), U(p[0])) == FS_R_PATH_NOT_FOUND);
    int opened = 0;
    for (int k = 0; k < 4 * NDIRS; k++)
        if (!RES(S_OPEN_DIRECTORY, U(&d), U(p[9]), 3)) opened++, CALL(S_CLOSE_DIRECTORY, d);
    STEP(opened == 4 * NDIRS);
#undef STEP
    CHECK(ok, "folder and file calls on %s:", m);
    printf("storage %s: directories (count, modes, delete, rename, clean), whole-file reads and writes, open mode, "
           "QueryRange, exact reads, timestamps, space, IsMounted (%d steps): %s\n", m, step, ok ? "ok" : "FAIL");
}

static int quick_copy_byte(const char *dir, const char *name) {
    char *path = join(dir, name);
    PlatFile *f = plat_file_open(path);
    free(path);
    if (!f) return -1;
    int ok = independent_read(f, tx_buf, TX_SIZE, 0) == TX_SIZE;
    plat_file_close(f);
    return tx_byte(ok);
}

// Real copy_tree I/O in the probe's temporary profile, interrupted by the existing transaction crash hook.
static void probe_quicksave_copy(void) {
    char *dst = join(profile, "probe-quicksave"), *staging = slot_copy_path(dst, ".new");
    char *old = slot_copy_path(dst, ".old"), *partial = join(staging, "a.sav");
    CHECK(fs_save_recover_slot(dst) == 0 && !exists(dst), "quick save: no previous copy needs recovery");
    CHECK(RES(S_CREATE_DIRECTORY, U("save:/probe_quick")) == 0 &&
          tx_write("save:/probe_quick/a.sav", 81) && tx_write("save:/probe_quick/b.sav", 81) && tx_commit() == 0,
          "quick save: commit a synthetic two-file slot");
    CHECK(fs_save_copy_slot("probe_quick", dst) == 0 && quick_copy_byte(dst, "a.sav") == 81 &&
          quick_copy_byte(dst, "b.sav") == 81, "quick save: copy both files");
    CHECK(tx_write("save:/probe_quick/a.sav", 82) && tx_write("save:/probe_quick/b.sav", 82) && tx_commit() == 0,
          "quick save: commit a changed synthetic slot");
    tx_step = tx_dead = 0;
    tx_crash_at = 1;
    int copied = fs_save_copy_slot("probe_quick", dst), interrupted = tx_dead;
    tx_crash_at = tx_step = tx_dead = 0;
    CHECK(copied == -1 && interrupted, "quick save: actual copy fails after its first file");
    CHECK(quick_copy_byte(dst, "a.sav") == 81 && quick_copy_byte(dst, "b.sav") == 81,
          "quick save: interrupted copy preserves both previous files");
    CHECK(move_dir(dst, old, MOVE_TRIES) == 0 && plat_fs_mkdir(staging) == 0 &&
          plat_file_write(partial, "partial", 7), "quick save: interrupted publication with partial staging");
    CHECK(fs_save_recover_slot(dst) == 0 && quick_copy_byte(dst, "a.sav") == 81 &&
          quick_copy_byte(dst, "b.sav") == 81 && exists(staging) && !exists(old),
          "quick save: load recovery restores old and leaves staging cleanup to the worker");
    CHECK(fs_save_copy_slot("probe_quick", dst) == 0 && quick_copy_byte(dst, "a.sav") == 82 &&
          quick_copy_byte(dst, "b.sav") == 82 && !exists(staging) && !exists(old),
          "quick save: worker replaces both files and cleans transaction siblings");
    CHECK(remove_tree(dst) == 0, "quick save: delete the probe's private destination");
    free(partial);
    free(old);
    free(staging);
    free(dst);
}

// The selected save and the quicksave deliberately differ; a missing quicksave file must never mix them.
static void probe_quickload_reads(void) {
    char *snapshot = join(profile, "probe-quickload"), *a = join(snapshot, "a.sav"), *b = join(snapshot, "b.sav");
    CHECK(RES(S_CREATE_DIRECTORY, U("save:/slot_98")) == 0 &&
          RES(S_CREATE_DIRECTORY, U("save:/slot_98/nested")) == 0 &&
          RES(S_CREATE_DIRECTORY, U("save:/slot_word")) == 0 &&
          tx_write("save:/slot_98/a.sav", 91) && tx_write("save:/slot_98/b.sav", 91) &&
          tx_write("save:/slot_98/nested/a.sav", 92) && tx_write("save:/slot_word/a.sav", 93) &&
          tx_write("save:/quickload-outside.sav", 94), "quick load: synthetic selected save files");
    memset(tx_buf, 95, sizeof tx_buf);
    CHECK(plat_fs_mkdir(snapshot) == 0 && plat_file_write(a, tx_buf, sizeof tx_buf),
          "quick load: snapshot contains only its own a.sav");
    fs_save_read_from(snapshot);
    CHECK(tx_read("save:/slot_98/a.sav") == 95 && fs_save_read_from_hits() == 1,
          "quick load: a matching file reads the snapshot and counts a successful redirect");
    uint64_t h = 0;
    uint32_t r = RES(S_OPEN_FILE, U(&h), U("save:/slot_98/b.sav"), FS_OPEN_READ);
    CHECK(r == FS_R_PATH_NOT_FOUND && fs_save_read_from_hits() == 1,
          "quick load: missing snapshot file cannot fall back to the selected save");
    if (!r) CALL(S_CLOSE_FILE, h);
    CHECK(plat_fs_mkdir(b) == 0, "quick load: invalid snapshot file is a directory");
    r = RES(S_OPEN_FILE, U(&h), U("save:/slot_98/b.sav"), FS_OPEN_READ);
    CHECK(r == FS_R_PATH_NOT_FOUND && fs_save_read_from_hits() == 1,
          "quick load: invalid snapshot file cannot fall back to the selected save");
    if (!r) CALL(S_CLOSE_FILE, h);
    CHECK(tx_read("save:/quickload-outside.sav") == 94 && tx_read("save:/slot_98/nested/a.sav") == 92 &&
          tx_read("save:/slot_word/a.sav") == 93 && fs_save_read_from_hits() == 1,
          "quick load: outside-slot, nested and nonnumeric slot paths remain ordinary reads");
    r = RES(S_OPEN_FILE, U(&h), U("save:/slot_98/a.sav"), FS_OPEN_READ | FS_OPEN_WRITE);
    uint64_t got = 0;
    int original = !r && RES(S_READ_FILE, U(&got), h, 0, U(tx_buf), TX_SIZE) == 0 && got == TX_SIZE;
    if (!r) CALL(S_CLOSE_FILE, h);
    CHECK(original && tx_byte(original) == 91 && fs_save_read_from_hits() == 1,
          "quick load: writable opens still read the regular save");
    char long_path[PATH_CAP + 32];
    memset(long_path, 'x', sizeof long_path - 1);
    long_path[sizeof long_path - 1] = 0;
    fs_save_read_from(long_path);
    r = RES(S_OPEN_FILE, U(&h), U("save:/slot_98/a.sav"), FS_OPEN_READ);
    CHECK(r == FS_R_PATH_NOT_FOUND && fs_save_read_from_hits() == 0,
          "quick load: an oversized snapshot directory cannot fall back or count a hit");
    if (!r) CALL(S_CLOSE_FILE, h);
    long_path[PATH_CAP - 2] = 0;
    fs_save_read_from(long_path);
    r = RES(S_OPEN_FILE, U(&h), U("save:/slot_98/a.sav"), FS_OPEN_READ);
    CHECK(r == FS_R_PATH_NOT_FOUND && fs_save_read_from_hits() == 0,
          "quick load: an oversized combined file path cannot fall back or count a hit");
    if (!r) CALL(S_CLOSE_FILE, h);
    fs_save_read_from(NULL);
    CHECK(tx_read("save:/slot_98/a.sav") == 91 && tx_read("save:/slot_98/b.sav") == 91,
          "quick load: ending the redirect restores ordinary selected-save reads");
    CHECK(tx_commit() == 0 && !fs_save_busy(), "quick load: synthetic save writes leave no pending transaction");
    CHECK(remove_tree(snapshot) == 0, "quick load: delete the probe's private snapshot");
    free(b);
    free(a);
    free(snapshot);
}

static int probe_caption(const char *path, int automatic) {
    uint32_t field[] = {0x25f03caa, (uint32_t)automatic};
    uint64_t h = 0;
    int32_t flush = 0;
    if (!tx_write(path, 2) || RES(S_OPEN_FILE, U(&h), U(path), FS_OPEN_WRITE)) return 0;
    int ok = !RES(S_WRITE_FILE, h, 0x40, U(field), sizeof field, U(&flush));
    CALL(S_CLOSE_FILE, h);
    return ok;
}

static void probe_history(void) {
    const char *key = "TOTK_MANUAL_SAVE_HISTORY";
    if (cfg_from_env(key)) {
        printf("manual history: unset TOTK_MANUAL_SAVE_HISTORY for the toggle probe\n");
        return;
    }
    const char *prior = cfg_value(key);
    cfg_set(key, "1");
    const char *manual = "save:/slot_01/progress.sav", *autosave = "save:/slot_00/progress.sav";
    CHECK(!RES(S_CREATE_DIRECTORY, U("save:/slot_00")) && tx_write(autosave, 5) &&
          probe_caption("save:/slot_00/caption.sav", 1) && tx_write("save:/slot_00/footprint.sav", 3) &&
          tx_write("save:/slot_00/direct_file_save_related.sav", 4) && !tx_commit() && !history_count,
          "exclude a complete autosave in slot zero");
    CHECK(!RES(S_CREATE_DIRECTORY, U("save:/slot_01")) && tx_write(manual, 1) &&
          probe_caption("save:/slot_01/caption.sav", 0) && tx_write("save:/slot_01/footprint.sav", 3) &&
          tx_write("save:/slot_01/direct_file_save_related.sav", 4) && !tx_commit() && history_count == 1,
          "archive the first manual save");
    if (history_count != 1) { cfg_set(key, prior); return; }
    SavePoint first = history[0];
    CHECK(tx_write(manual, 6) && !tx_commit() && history_count == 2, "preserve the old manual save");
    history_init();
    CHECK(history_count == 2 && !fs_history_error(), "restart without duplicates");
    char path[PATH_CAP];
    cfg_set(key, "0");
    CHECK(tx_write(manual, 7) && !tx_commit() && history_count == 2, "disabled retention skips new saves");
    history_init();
    CHECK(history_count == 2, "disabled retention keeps history without importing the current slot");
    cfg_set(key, prior);
    CHECK(fs_history_path(first.name, path, sizeof path), "validate the earlier save");
    fs_save_read_from(path);
    CHECK(tx_read(autosave) == 1 && fs_save_read_from_hits() == 1, "load earlier progress through the redirect");
    fs_save_read_from(NULL);
    CHECK(tx_read(manual) == 7 && tx_read(autosave) == 5, "both live slots are unchanged");
    char *file = join(path, "caption.sav");
    CHECK(!remove_tree(file) && !fs_history_path(first.name, path, sizeof path), "reject incomplete history");
    free(file);
    printf("manual history: two saves, autosave exclusion, restart, redirected reads and damaged copy checked\n");
}

static void probe_storage(void) {
    char tmp[PLAT_PATH_MAX * 3], dir[PLAT_PATH_MAX * 3 + 64];
    need(plat_temp_dir(tmp, sizeof tmp), "temporary directory");
    snprintf(dir, sizeof dir, "%s/totk-probe-fs-%u", tmp, plat_process_id());
    remove_tree(dir);
    fs_host_set_profile(dir);
    uint64_t uid[2], other[2], h = 0, h2 = 0, d = 0, l = 0;
    account_uid(uid);
    other[0] = uid[0] ^ 1, other[1] = uid[1];
    static uint8_t data[65536], back[65536];
    for (unsigned i = 0; i < sizeof data; i++) data[i] = (uint8_t)(i * 7 + (i >> 8));
    int32_t no_flush = 0, flush = 1;
    int64_t size = -1, count = -1;
    uint64_t got = 0;
    int type = -1;

    CHECK(RES(S_MOUNT_SAVE, U("save"), U(other)) == FS_R_TARGET_NOT_FOUND, "MountSaveData for another user");
    CHECK(RES(S_MOUNT_SAVE, U("save"), U(uid)) == 0, "MountSaveData");
    CHECK(RES(S_MOUNT_SAVE, U("save"), U(uid)) == FS_R_ALREADY_EXISTS, "MountSaveData twice");
    CHECK((CALL(S_SAVE_EXISTS, TOTK_APPLICATION_ID, U(uid)) & 0xff) == 1 &&
          (CALL(S_SAVE_EXISTS, TOTK_APPLICATION_ID + 0x1000, U(uid)) & 0xff) == 0, "IsSaveDataExisting");
    CHECK(RES(S_MOUNT_SAVE_RO, U("other"), TOTK_APPLICATION_ID + 0x1000, U(uid)) == FS_R_TARGET_NOT_FOUND,
          "MountSaveDataReadOnly of another title");
    CHECK(!fs_save_busy(), "idle at start");

    // create, write, commit
    CHECK(RES(S_CREATE_FILE, U("save:/probe.sav"), 0) == 0 && fs_save_busy(), "CreateFile");
    CHECK(RES(S_CREATE_FILE, U("save:/probe.sav"), 0) == FS_R_ALREADY_EXISTS, "CreateFile twice");
    CHECK(RES(S_OPEN_FILE, U(&h), U("save:/probe.sav"), FS_OPEN_WRITE) == 0, "OpenFile for writing");
    CHECK(RES(S_WRITE_FILE, h, 0, U(data), 16, U(&no_flush)) == FS_R_APPEND_REQUIRED, "a growing write without append");
    CALL(S_CLOSE_FILE, h);
    CHECK(RES(S_OPEN_FILE, U(&h), U("save:/probe.sav"), FS_OPEN_WRITE | FS_OPEN_APPEND) == 0, "OpenFile for append");
    CHECK(RES(S_WRITE_FILE, h, 0, U(data), sizeof data / 2, U(&no_flush)) == 0 &&
          RES(S_WRITE_FILE, h, sizeof data / 2, U(data + sizeof data / 2), sizeof data / 2, U(&flush)) == 0,
          "WriteFile");
    CHECK(RES(S_FILE_SIZE, U(&size), h) == 0 && size == sizeof data, "GetFileSize after writing");
    CHECK(RES(S_READ_FILE, U(&got), h, 0, U(back), 16) == FS_R_OPEN_MODE, "ReadFile on a write-only handle");
    CHECK(RES(S_FLUSH_FILE, h) == 0, "FlushFile");
    CHECK(fs_save_busy(), "a save file open for writing does not count as a save in progress");
    CALL(S_CLOSE_FILE, h);
    CHECK(fs_save_busy(), "closed but uncommitted save data does not count as a save in progress");
    CHECK(tx_commit() == 0 && !fs_save_busy(), "Commit");
    CHECK(RES(S_COMMIT, U("nomount")) == FS_R_PATH_NOT_FOUND, "Commit of an unknown mount");

    // the slot a commit wrote, with a photo written in the same commit
    char slot[64];
    CHECK(RES(S_CREATE_DIRECTORY, U("save:/album")) == 0 && RES(S_CREATE_FILE, U("save:/album/000_Photo.jpg"), 4) == 0 &&
          RES(S_CREATE_DIRECTORY, U("save:/slot_03")) == 0 && RES(S_CREATE_FILE, U("save:/slot_03/a.sav"), 4) == 0 &&
          tx_commit() == 0 && fs_save_commits(slot, sizeof slot) && !strcmp(slot, "slot_03"), "the slot a commit wrote");
    CHECK(RES(S_DELETE_RECURSIVE, U("save:/album")) == 0 && RES(S_DELETE_RECURSIVE, U("save:/slot_03")) == 0 &&
          tx_commit() == 0, "the slot and the photo deleted");

    // paths
    CHECK(RES(S_CREATE_FILE, U("save:/../x"), 0) == FS_R_INVALID_PATH, "save:/../x");
    CHECK(RES(S_CREATE_FILE, U("save:/a\\b"), 0) == FS_R_INVALID_PATH, "save:/a\\b");
    CHECK(RES(S_CREATE_FILE, U("save:/a:b"), 0) == FS_R_INVALID_PATH, "save:/a:b");
    CHECK(RES(S_CREATE_FILE, U("save:/a."), 0) == FS_R_INVALID_PATH, "save:/a.");
    CHECK(RES(S_CREATE_FILE, U("nomount:/x"), 0) == FS_R_PATH_NOT_FOUND, "a path on no mount");

    // directories
    CHECK(RES(S_CREATE_DIRECTORY, U("save:/dir")) == 0 && RES(S_CREATE_FILE, U("save:/dir/inner.bin"), 8) == 0,
          "CreateDirectory");
    CHECK(RES(S_ENTRY_TYPE, U(&type), U("save:/dir")) == 0 && type == FS_ENTRY_DIRECTORY, "GetEntryType (directory)");
    static DirectoryEntry ents[8];
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U("save:/"), 3) == 0, "OpenDirectory");
    CHECK(RES(S_READ_DIRECTORY, U(&count), U(ents), d, 8) == 0 && count == 2, "ReadDirectory count %lld",
          (long long)count);
    int seen = 0;
    for (int i = 0; i < count && i < 8; i++) {
        if (!strcmp(ents[i].name, "dir") && ents[i].type == FS_ENTRY_DIRECTORY) seen |= 1;
        if (!strcmp(ents[i].name, "probe.sav") && ents[i].type == FS_ENTRY_FILE && ents[i].size == sizeof data)
            seen |= 2;
    }
    CHECK(seen == 3, "ReadDirectory entries");
    CHECK(RES(S_READ_DIRECTORY, U(&count), U(ents), d, 8) == 0 && count == 0, "ReadDirectory at the end");
    CALL(S_CLOSE_DIRECTORY, d);
    CHECK(RES(S_OPEN_DIRECTORY, U(&d), U("save:/"), 2) == 0 && RES(S_READ_DIRECTORY, U(&count), U(ents), d, 8) == 0 &&
          count == 1 && ents[0].type == FS_ENTRY_FILE, "ReadDirectory, files only");
    CALL(S_CLOSE_DIRECTORY, d);

    CHECK(tx_commit() == 0, "Commit of the directories");

    // reopen after unmount: the bytes come back through the overrides and are on disk
    CALL(S_UNMOUNT, U("save"));
    CHECK(RES(S_OPEN_FILE, U(&h), U("save:/probe.sav"), FS_OPEN_READ) == FS_R_PATH_NOT_FOUND, "open after Unmount");
    CHECK(RES(S_MOUNT_SAVE, U("save"), U(uid)) == 0, "MountSaveData again");
    CHECK(RES(S_OPEN_FILE, U(&h), U("save:/probe.sav"), FS_OPEN_READ) == 0, "reopen");
    memset(back, 0, sizeof back);
    CHECK(RES(S_FILE_SIZE, U(&size), h) == 0 && size == sizeof data &&
          RES(S_READ_EXACT, h, 0, U(back), sizeof back) == 0 && !memcmp(back, data, sizeof data), "reopened bytes");
    CHECK(RES(S_READ_FILE, U(&got), h, sizeof data - 10, U(back), 100) == 0 && got == 10, "short read at the end");
    CHECK(RES(S_WRITE_FILE, h, 0, U(data), 1, U(&no_flush)) == FS_R_OPEN_MODE, "WriteFile on a read-only handle");
    CALL(S_CLOSE_FILE, h);
    char host[1200];
    snprintf(host, sizeof host, "%s/save/%016llx%016llx/probe.sav", dir, (unsigned long long)uid[1],
             (unsigned long long)uid[0]);
    PlatFile *f = plat_file_open(host);
    memset(back, 0, sizeof back);
    CHECK(f && independent_read(f, back, sizeof back, 0) == sizeof back && !memcmp(back, data, sizeof data),
          "the save file on disk");
    if (f) plat_file_close(f);

    // resize, rename, delete
    CHECK(RES(S_OPEN_FILE, U(&h), U("save:/probe.sav"), FS_OPEN_READ | FS_OPEN_WRITE) == 0 &&
          RES(S_SET_FILE_SIZE, h, 100) == 0 && RES(S_FILE_SIZE, U(&size), h) == 0 && size == 100, "SetFileSize");
    CHECK(RES(S_OPEN_FILE, U(&h2), U("save:/probe.sav"), FS_OPEN_READ) == 0, "a second handle on one file");
    CALL(S_CLOSE_FILE, h2);
    CALL(S_CLOSE_FILE, h);
    CHECK(RES(S_RENAME_FILE, U("save:/probe.sav"), U("save:/dir/inner.bin")) == FS_R_ALREADY_EXISTS,
          "RenameFile over an existing file");
    CHECK(RES(S_RENAME_FILE, U("save:/probe.sav"), U("save:/renamed.sav")) == 0 &&
          RES(S_ENTRY_TYPE, U(&type), U("save:/renamed.sav")) == 0 && type == FS_ENTRY_FILE &&
          RES(S_ENTRY_TYPE, U(&type), U("save:/probe.sav")) == FS_R_PATH_NOT_FOUND, "RenameFile");
    CHECK(RES(S_DELETE_FILE, U("save:/renamed.sav")) == 0 &&
          RES(S_DELETE_FILE, U("save:/renamed.sav")) == FS_R_PATH_NOT_FOUND, "DeleteFile");
    CHECK(RES(S_DELETE_RECURSIVE, U("save:/dir")) == 0 &&
          RES(S_ENTRY_TYPE, U(&type), U("save:/dir")) == FS_R_PATH_NOT_FOUND, "DeleteDirectoryRecursively");
    CHECK(tx_commit() == 0 && !fs_save_busy(), "Commit after the changes");
    probe_mount_ops("save");
    uint8_t save_there = 0;
    CHECK((CALL(S_SAVE_EXISTS_UID, U(uid)) & 0xff) == 1 && (CALL(S_SAVE_EXISTS_UID, U(other)) & 0xff) == 0 &&
          RES(S_SAVE_EXISTS_OUT, U(&save_there), U(uid)) == 0 && save_there == 1 &&
          RES(S_SAVE_EXISTS_OUT, 0, U(uid)) == FS_R_NULLPTR, "IsSaveDataExisting(Uid), (bool*, Uid)");
    CHECK(RES(S_COMMIT_SAVE, U("save")) == 0 && (fs_save_flush(), !fs_save_busy()) &&
          RES(S_COMMIT_SAVE, U("nomount")) == FS_R_PATH_NOT_FOUND, "CommitSaveData");
    probe_save_tx(uid);
    probe_quicksave_copy();
    probe_quickload_reads();
    if (RT_V143) probe_history();

    // temporary and cache storage
    CHECK(RES(S_MOUNT_TEMP, U("temp")) == 0 && RES(S_CREATE_FILE, U("temp:/t.bin"), 4) == 0 && !fs_save_busy(),
          "temporary storage");
    CHECK(RES(S_CREATE_CACHE, 3, 1 << 20, 1 << 20) == 0 && RES(S_CREATE_CACHE, 3, 1 << 20, 1 << 20) ==
          FS_R_ALREADY_EXISTS, "CreateCacheStorage");
    CHECK(RES(S_MOUNT_CACHE, U("cache"), 3) == 0 && RES(S_MOUNT_CACHE, U("cache9"), 9) == FS_R_TARGET_NOT_FOUND,
          "MountCacheStorage");
    CacheStorageInfo infos[4];
    int ncache = -1;
    CHECK(RES(S_OPEN_CACHE_LIST, U(&l)) == 0 && RES(S_READ_CACHE_LIST, U(&ncache), U(infos), l, 4) == 0 &&
          ncache == 1 && infos[0].index == 3, "cache storage list");
    CALL(S_CLOSE_CACHE_LIST, l);
    CALL(S_SET_PRIORITY, 1);
    probe_mount_ops("temp");
    probe_mount_ops("cache");
    CALL(S_UNMOUNT, U("cache"));
    CALL(S_UNMOUNT, U("temp"));
    CHECK(RES(S_DELETE_CACHE, 3) == 0, "DeleteCacheStorage");
    // MountCacheStorage(name): index 0
    CHECK(RES(S_MOUNT_CACHE0, U("cache0")) == FS_R_TARGET_NOT_FOUND && RES(S_CREATE_CACHE, 0, 1 << 20, 1 << 20) == 0 &&
          RES(S_MOUNT_CACHE0, U("cache0")) == 0, "MountCacheStorage(name)");
    CALL(S_UNMOUNT, U("cache0"));
    CHECK(RES(S_DELETE_CACHE, 0) == 0, "DeleteCacheStorage(0)");
    CHECK(RES(S_MOUNT_SDCARD, U("sd")) == 0, "MountSdCard");
    probe_mount_ops("sd");
    CALL(S_UNMOUNT, U("sd"));
    CALL(S_UNMOUNT, U("save"));

    int removed = !remove_tree(dir) && !exists(dir);
    CHECK(removed, "the temporary profile was not deleted");
    printf("storage: save create/write/commit/reopen, directories, rename/delete, temporary and cache storage in a "
           "temporary profile: %s; profile deleted: %s\n", failures ? "see FAIL lines" : "ok", removed ? "yes" : "no");
}

int probe_fs(void) {
    fs_init();
    for (int i = 0; i < NPROBE; i++) {
        GuestFn fn = hostfn_override(probe_symbols[i]);
        if (!fn) rt_fatal("probe-fs: no HOST_OVERRIDE for %s", probe_symbols[i]);
        probe_addr[i] = hostfn_register(probe_symbols[i], fn);
    }
    printf("overrides: %d nn::fs overrides registered\n", NPROBE);
    pcpu = plat_aligned_alloc(sizeof(Cpu), 64);
    need(pcpu != NULL, "probe Cpu");
    memset(pcpu, 0, sizeof *pcpu);
    rt_fpcr_threshold(pcpu);
    uint8_t *stack = mem_kernel_alloc(0x10000, 16);
    pcpu->sp = (uint64_t)(uintptr_t)stack + 0x10000;
    pcpu->excl_addr = ~0ull;
    for (int r = 19; r < 30; r++) pcpu->x[r] = 0x1900 + r;
    CALL(S_INITIALIZE, 0);   // nn::fs::InitializeForApplication: fs_init again, idempotent
    uint64_t files = probe_romfs();
    probe_romfs_dirs();
    probe_storage();
    int open_files = 0, open_dirs = 0;
    for (int i = 0; i < NFILES; i++) open_files += files_open(i);
    for (int i = 0; i < NDIRS; i++) open_dirs += dirs[i].used;
    CHECK(!open_files && !open_dirs, "handles left open: %d files, %d directories", open_files, open_dirs);
    int kept = 1;
    for (int r = 19; r < 30; r++) kept &= pcpu->x[r] == 0x1900u + r;
    CHECK(kept && pcpu->sp == (uint64_t)(uintptr_t)stack + 0x10000, "an override lost a callee-saved register");
    mem_kernel_free(stack, 0x10000);
    plat_aligned_free(pcpu);
    if (failures) {
        printf("probe-fs: FAILED (%d of %d checks)\n", failures, checks);
        return 1;
    }
    printf("probe-fs: passed (%llu files, %d sampled)\n", (unsigned long long)files, SAMPLES);
    return 0;
}
