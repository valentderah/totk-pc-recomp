// Drives the production hooks of runtime/native_save_history.c, and the save storage they read, on synthetic saves.
// A small stand-in for the game holds the caption records, the list and the confirmation screen; no guest code runs.
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "platform/win32.c"
#else
#include "platform/linux.c"
#endif
#include "save_startup.c"   // runtime/fs_host.c up to its mounts
#define FIXTURE_ROWS
#include "fixture.h"        // the saves the Python script wrote; layout.h and patches.h of the hooks include it too
#include "input.h"
#include "ui_text.h"

#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "FAIL line %d: ", __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); exit(1); } } while (0)

uint8_t fake_main[FAKE_MAIN_SIZE];
const int rt_game_version = 143;

// ---- the runtime around the hooks
static int native_on = 1, retention_on, quick_busy;
static uint64_t now_ms = 1000000;
static const char *fade, *focused, *hud;
static int redirected, hits, toasts;
static char redirect[PATH_CAP];
static struct { uint64_t addr; GuestFn fn; } hooks[16];
static int hook_count, uploads, last_luma;

void rt_log(const char *fmt, ...) { (void)fmt; }
void rt_fatal(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); exit(76);
}
static RtConfig config;
const RtConfig *rt_config(void) { return &config; }
int cfg_bool(const char *name) {
    if (!strcmp(name, "TOTK_NATIVE_SAVE_HISTORY")) return native_on;
    if (!strcmp(name, "TOTK_MANUAL_SAVE_HISTORY")) return retention_on;
    CHECK(0, "unexpected setting %s", name);
}
void account_uid(uint64_t uid[2]) { uid[0] = 1; uid[1] = 2; }
uint64_t fake_now_ns(void) { return now_ms * 1000000; }
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a; (void)n; return 1; }
void *mem_kernel_alloc(uint64_t size, uint64_t align) { (void)align; return calloc(1, size); }
int quicksave_busy(void) { return quick_busy; }
int rt_patch_set(const char *name) { (void)name; return -1; }
void rt_patch_switch(int set, int on) { (void)set; (void)on; }
void menu_toast(int text, int ms) { (void)ms; CHECK(text == UI_HISTORY_ERROR, "wrong message"); toasts++; }
const char *ui_text(UiTextId id) { CHECK(id == UI_MENU_PLAY_TIME_HM, "wrong text"); return "%llu \xd1\x87 %02u min"; }
int menu_ui_open(const char *l) { return (fade && !strcmp(l, fade)) || (hud && !strcmp(l, hud)); }
int menu_ui_focus(char *screen, size_t n, uint64_t *node) {
    *node = 0;
    snprintf(screen, n, "%s", focused ? focused : "");
    return focused != NULL;
}
void fs_save_read_from(const char *dir) {
    redirected = dir != NULL, hits = dir ? 0 : hits;
    snprintf(redirect, sizeof redirect, "%s", dir ? dir : "");
}
int fs_save_read_from_hits(void) { return hits; }
uint32_t nvn_save_preview_upload(unsigned slot, const void *rgba) {
    uploads++, last_luma = *(const uint8_t *)rgba;
    return 5000 + slot;
}
void rt_register_host(uint64_t addr, GuestFn fn) {
    CHECK(hook_count < 16, "too many hooks");
    hooks[hook_count].addr = addr, hooks[hook_count++].fn = fn;
}
static void hook(unsigned at, Cpu *c) {
    for (int i = 0; i < hook_count; i++)
        if (hooks[i].addr == RT_PATCH_PAGE + at) { hooks[i].fn(c); return; }
    CHECK(0, "no hook at page+%#x", at);
}

// ---- the game
static uint8_t records[6][0x250], manager[0x60], screen[0x300], slidelist[0x90], row_slot[0x40], bar[8];
static uint64_t record_ptrs[6], row_slots[1];
static int bar_bound, getter_calls;
static uint16_t shown[512];
#define ADDR(p) ((uint64_t)(uintptr_t)(p))

static int getter(uint64_t mgr, uint64_t out, int idx) {   // CaptionMgr::getRecord
    getter_calls++;
    if (idx < 0 || idx >= (int)LD32(mgr + 8)) return 0;
    ST64(out, LD64(LD64(mgr + 0x10) + 8ull * (unsigned)idx));
    return 1;
}
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    uint64_t a[8] = {0};
    va_list ap; va_start(ap, n);
    for (int i = 0; i < n; i++) a[i] = va_arg(ap, uint64_t);
    va_end(ap);
    // As the real one: the arguments land in the guest's registers, and guest code may change every register that a
    // call does not keep (x0-x18, v0-v7, v16-v31).
    memcpy(c->x, a, (size_t)n * sizeof *a);
    for (int i = n; i < 19; i++) c->x[i] = 0xbad0000 + (uint64_t)i;
    for (int i = 0; i < 32; i++) if (i < 8 || i > 15) memset(&c->v[i], 0xba, sizeof c->v[i]);
    if (fn == ADDR(fake_main) + 0xb49240) return (uint64_t)getter(a[0], a[1], (int)a[2]);
    if (fn == ADDR(fake_main) + 0xaa828c) {
        CHECK(a[0] == ADDR(bar) && a[1] == ADDR(slidelist), "scroll bar arguments");
        bar_bound++;
        return 0;
    }
    if (fn == ADDR(fake_main) + 0xba1730) {
        uint32_t len = LD32(a[2] + 8);
        CHECK(len && len < 512, "text length %u", len);
        memcpy(shown, (void *)(uintptr_t)LD64(a[2]), len * 2);
        CHECK(shown[len - 1] == 0 && LD64(a[2] + 16) == 77, "text end or id");
        return 0;
    }
    CHECK(0, "unexpected guest call %#llx", (unsigned long long)fn);
}
static void live_record(int i, int slot) {   // what the game keeps of a slot's caption.sav
    char path[PATH_CAP];
    SaveCaption cap;
    snprintf(path, sizeof path, "%s/slot_%02d/caption.sav", newest_save(), slot);
    CHECK(parse_caption_file(path, &cap, NULL, NULL), "live caption %d", slot);
    uint64_t r = ADDR(records[i]);
    int32_t date[] = {cap.year, cap.month, cap.day, cap.hour, cap.minute, cap.second};
    memset(records[i], 0, sizeof records[i]);
    ST8(r, 5), ST32(r + 4, slot), ST64(r + 0xf0, 0x1234), ST64(r + 0xf8, 100 + slot), ST32(r + 0x100, 0x55);
    memcpy(records[i] + 0x1d0, date, sizeof date);
    ST8(r + 0x1e8, cap.is_auto_save), ST8(r + 0x240, 3);
    record_ptrs[i] = r;
}
static void game_start(void) {
    uint64_t m = ADDR(manager), s = ADDR(screen), l = ADDR(slidelist);
    for (int i = 0; i < LIVE_COUNT; i++) live_record(i, live_slots[i]);
    ST32(m + 8, LIVE_COUNT), ST32(m + 12, 6), ST64(m + 0x10, ADDR(record_ptrs)), ST8(m + 0x4c, 4);
    ST64(ADDR(fake_main) + 0x3a816d8, m);
    row_slots[0] = ADDR(row_slot);
    ST64(s + 0x1a0, l), ST64(s + 0x1a8, ADDR(bar));
    ST32(l + 0x58, 1), ST64(l + 0x60, ADDR(row_slots));
}
static Cpu cpu;
static int list_setup(void) {   // the capacity the list is built with
    memset(&cpu, 0, sizeof cpu);
    cpu.x[8] = ADDR(manager);
    hook(0xe60, &cpu);
    return (int)cpu.x[8];
}
static void list_open(void) {
    memset(&cpu, 0, sizeof cpu);
    for (int i = 0; i < 31; i++) cpu.x[i] = 0x1000 + (uint64_t)i;
    memset(cpu.v, 0x5a, sizeof cpu.v);
    cpu.x[0] = ADDR(screen);
    Cpu before = cpu;
    hook(0xe70, &cpu);
    CHECK(cpu.x[21] == ADDR(slidelist), "onOpen lost the instruction it replaces");
    // The hook stands in for one load inside the function, whose next instruction takes the screen from x0.
    CHECK(cpu.x[0] == ADDR(screen), "onOpen lost the screen in x0");
    before.x[21] = cpu.x[21];
    CHECK(!memcmp(cpu.x, before.x, sizeof cpu.x) && !memcmp(cpu.v, before.v, sizeof cpu.v), "onOpen changed a register");
}
static uint64_t row_hook(unsigned at, int row) {   // the record manager the row is filled from
    static uint64_t singleton;
    singleton = ADDR(manager);
    memset(&cpu, 0, sizeof cpu);
    cpu.x[1] = (uint64_t)row, cpu.x[8] = ADDR(&singleton);
    hook(at, &cpu);
    return cpu.x[9];
}
static uint64_t row_record(int row) {
    uint64_t mgr = row_hook(0xe80, row);
    CHECK(row >= 0 && row < (int)LD32(mgr + 8), "row %d of %u", row, LD32(mgr + 8));
    return LD64(LD64(mgr + 0x10) + 8ull * (unsigned)row);
}
static void day_text(unsigned at, const char *want) {   // the hook on the date, after populate or the confirmation
    static uint16_t date[] = {'D', 'A', 'Y', 0};
    struct { uint64_t p; uint32_t n, pad; uint64_t id; } msg = {ADDR(date), 4, 0, 77};
    memset(&cpu, 0, sizeof cpu);
    cpu.x[2] = ADDR(&msg);
    hook(at, &cpu);
    char got[128];
    int n = 0;
    for (int i = 0; shown[i]; i++) {   // the texts here need one or two UTF-8 bytes per unit
        if (shown[i] >= 0x80) got[n++] = (char)(0xc0 | shown[i] >> 6), got[n++] = (char)(0x80 | (shown[i] & 0x3f));
        else got[n++] = (char)shown[i];
    }
    got[n] = 0;
    CHECK(!strcmp(got, want), "date text \"%s\", expected \"%s\"", got, want);
}
static int record_call(unsigned at, int row, uint64_t *rec) {
    memset(&cpu, 0, sizeof cpu);
    *rec = ~0ull;
    cpu.x[0] = ADDR(manager), cpu.x[1] = ADDR(rec), cpu.x[2] = (uint64_t)row;
    hook(at, &cpu);
    return (int)cpu.x[0];
}
static int choose(int row) { uint64_t rec; return record_call(0xeb0, row, &rec); }
static void confirm(int load, int mode) {
    memset(&cpu, 0, sizeof cpu);
    ST32(ADDR(screen) + 0x19c, mode), ST8(ADDR(screen) + 0x2f0, 9);
    ST64(ADDR(screen) + 0x1a8, ADDR(bar));   // on this screen, the button that loads
    cpu.x[0] = ADDR(screen), cpu.x[1] = load ? ADDR(bar) : ADDR(bar) + 8;
    hook(0xec0, &cpu);
    CHECK(LD8(ADDR(screen) + 0x2f0) == 0, "onDecide lost the instruction it replaces");
}
static void poll_after(uint64_t ms) { now_ms += ms; native_history_poll(); }

// ---- cases
static int row_of(const char *name) {
    for (int i = 0; i < ROW_COUNT; i++) if (!strcmp(rows[i].name, name)) return i;
    CHECK(0, "no row %s", name);
}
static void is_reading(const char *name) {
    char want[PATH_CAP];
    snprintf(want, sizeof want, "%s/%s", history_root, name);
    CHECK(native_history_reading() && redirected && !strcmp(redirect, want), "reads go to \"%s\"", redirect);
}
static void is_idle(const char *when) {
    CHECK(!native_history_reading() && !redirected, "reads still redirected %s", when);
}
static void start_load(const char *name) {
    fade = hud = NULL, focused = "SystemSaveLoad_00";
    CHECK(choose(row_of(name)) == 1, "%s refused", name);
    confirm(1, 1);
    is_reading(name);
}
static void check_list(void) {
    CHECK(list_setup() == ROW_COUNT, "capacity %d, expected %d", (int)cpu.x[8], ROW_COUNT);
    for (int i = 0; i < ROW_COUNT; i++) {
        uint64_t r = row_record(i);
        CHECK((int)LD32(r + 4) == rows[i].slot, "row %d: slot %d, expected %d", i, LD32(r + 4), rows[i].slot);
        int32_t date[6];
        memcpy(date, (void *)(uintptr_t)(r + 0x1d0), sizeof date);
        CHECK(!memcmp(date, rows[i].date, sizeof date), "row %d (%s): wrong date, year %d day %d", i, rows[i].name,
              date[0], date[2]);
        if (!*rows[i].name) {
            CHECK(r >= ADDR(records) && r < ADDR(records) + sizeof records, "row %d is not the game's record", i);
        } else {
            CHECK(LD8(r) == 5 && LD8(r + 0x1e8) == 0 && LD64(r + 0xf0) == 0x1234 && LD32(r + 0x100) == 0x55,
                  "row %d: record fields", i);
            CHECK(!strcmp((char *)(uintptr_t)LD64(r + 0x1f0), rows[i].place), "row %d: place", i);
        }
        row_hook(0xe90, i);
        day_text(0xed0, rows[i].text);
    }
    // The game's own manager must keep its six slots: other code walks it into fixed arrays.
    CHECK(LD32(ADDR(manager) + 8) == LIVE_COUNT && LD64(ADDR(manager) + 0x10) == ADDR(record_ptrs), "manager changed");
}
static void check_previews(void) {
    int archived[ROW_COUNT], n = 0;
    for (int i = 0; i < ROW_COUNT; i++) if (*rows[i].name) archived[n++] = i;
    CHECK(n > 17, "too few rows to fill the preview cache");
    for (int i = 0; i < n; i++) {
        uint64_t r = row_record(archived[i]);
        CHECK(LD64(r + 0xf8) >= 5000 && LD64(r + 0xf8) < 5016 && LD8(r + 0x240) == 3, "row %d: preview", archived[i]);
    }
    int before = uploads;
    row_record(archived[n - 1]);
    CHECK(uploads == before, "a cached preview was uploaded again");
    uint64_t mgr = row_hook(0xe80, archived[n - 1]), first = LD64(LD64(mgr + 0x10) + 8ull * (unsigned)archived[0]);
    CHECK(LD64(first + 0xf8) == ~0ull, "an evicted row still points at another save's preview");
    row_record(archived[0]);
    CHECK(uploads == before + 1 && abs(last_luma - rows[archived[0]].luma) <= 1, "wrong preview: luma %d, expected %d",
          last_luma, rows[archived[0]].luma);
}
static void check_choice(void) {
    uint64_t rec, want = row_record(row_of(NEW_SAVE));
    CHECK(record_call(0xeb0, row_of(NEW_SAVE), &rec) == 1 && rec == want, "chosen record");
    CHECK(record_call(0xea0, row_of(NEW_SAVE), &rec) == 1 && rec == want, "confirmed record");
    day_text(0xee0, rows[row_of(NEW_SAVE)].text);
    CHECK(record_call(0xeb0, ROW_COUNT, &rec) == 0 && rec == 0, "a row past the end was accepted");
    CHECK(record_call(0xeb0, -1, &rec) == 0 && rec == 0, "row -1 was accepted");
    CHECK(record_call(0xeb0, row_of(DAMAGED_SAVE), &rec) == 0 && rec == 0 && toasts == 1, "damaged save accepted");
    confirm(1, 1);
    is_idle("after a damaged save");
}
static void check_load(void) {
    start_load(NEW_SAVE);
    poll_after(5000);
    is_reading(NEW_SAVE);          // the confirmation keeps the focus while it closes
    fade = "LoadingFade_00", focused = NULL;
    poll_after(16);
    hits = 4;
    poll_after(16);
    fade = NULL, hud = "PlayerStatus_00";
    poll_after(16);
    poll_after(499);
    is_reading(NEW_SAVE);
    fade = "LoadingFade_00";       // a second fade restarts the wait
    poll_after(1);
    fade = NULL;
    poll_after(1);
    poll_after(499);
    is_reading(NEW_SAVE);
    poll_after(1);
    is_idle("after the load");
}
static void check_abandoned(void) {
    CHECK(choose(row_of(NEW_SAVE)) == 1, "choose");
    confirm(0, 1);
    is_idle("after Cancel");
    confirm(1, 1);
    is_idle("after Cancel dropped the choice");

    start_load(NEW_SAVE);
    confirm(0, 1);
    is_idle("after cancelling an armed load");

    start_load(NEW_SAVE);
    focused = "SystemLoadList_00";
    poll_after(1500);
    is_reading(NEW_SAVE);
    poll_after(1);
    is_idle("after the confirmation closed");

    start_load(NEW_SAVE);
    poll_after(15000);
    is_reading(NEW_SAVE);
    poll_after(1);
    is_idle("though the load never started");

    start_load(NEW_SAVE);
    hits = 1, focused = NULL;
    poll_after(1);                 // a file read counts as the start of the load, without a fade
    focused = "Title_00";
    poll_after(1);
    is_idle("after a menu opened");

    start_load(NEW_SAVE);
    fade = "LoadingFade_00", focused = NULL;
    poll_after(120000);
    is_reading(NEW_SAVE);
    poll_after(1);
    is_idle("though the load never finished");
    fade = NULL;
}
static void check_other_rows(void) {
    CHECK(choose(0) == 1 && !*rows[0].name, "live row");
    confirm(1, 1);
    is_idle("for a live save");

    CHECK(choose(row_of(NEW_SAVE)) == 1, "choose");
    redirected = 1;                // someone else's redirect: saving must leave it alone
    confirm(1, 0);
    CHECK(redirected && !native_history_reading(), "the Save screen changed the redirect");
    redirected = 0;

    // Damaged between the choice and the confirmation: the live slot behind the row must not load instead.
    char path[PATH_CAP];
    int before = toasts;
    CHECK(choose(row_of(OLD_SAVE)) == 1, "choose");
    snprintf(path, sizeof path, "%s/%s/footprint.sav", history_root, OLD_SAVE);
    CHECK(plat_file_write(path, "changed", 7), "damage a save");
    confirm(1, 1);
    CHECK(redirected && native_history_reading() && !exists(redirect) && toasts == before + 1,
          "a save damaged after the choice was not refused");
    focused = "Title_00";
    poll_after(1501);
    is_idle("after the refused load");
}
static void check_fallbacks(void) {   // the game's own list, untouched
    uint64_t rec;
    for (int i = 0; i < 4; i++) {
        native_on = i != 0, quick_busy = i == 1;
        ST8(ADDR(manager) + 0x4c, i == 2 ? 3 : 4);       // not ready
        ST32(ADDR(manager) + 8, i == 3 ? 7 : LIVE_COUNT);   // more slots than the game has
        getter_calls = 0;
        CHECK(list_setup() == 6, "fallback %d: capacity", i);
        CHECK(row_hook(0xe80, 0) == ADDR(manager) && row_hook(0xe90, 0) == ADDR(manager), "fallback %d: rows", i);
        CHECK(record_call(0xeb0, 1, &rec) == 1 && rec == record_ptrs[1] && record_call(0xea0, 1, &rec) == 1 &&
              rec == record_ptrs[1] && getter_calls == 2, "fallback %d: record", i);
        confirm(1, 1);
        is_idle("in a fallback");
        if (i < 2) day_text(0xed0, "DAY");
    }
    native_on = 1, quick_busy = 0;
    ST8(ADDR(manager) + 0x4c, 4), ST32(ADDR(manager) + 8, LIVE_COUNT);
}
static void check_new_save(void) {   // the player saves over the manual slot, then opens the list again
    CHECK(list_setup() == ROW_COUNT, "capacity");
    ST32(ADDR(slidelist) + 0x88, ROW_COUNT);
    ST64(ADDR(screen) + 0x1a8, ADDR(bar));
    list_open();
    CHECK(bar_bound == 0, "an unchanged list was rebuilt");
    char path[PATH_CAP];
    snprintf(path, sizeof path, "%s/slot_%02d/footprint.sav", newest_save(), MANUAL_SLOT);
    CHECK(plat_file_write(path, "a newer manual save", 19), "write a save");
    retention_on = 1;
    int count = history_count;
    history_update(newest_save(), NULL);
    CHECK(history_count == count + 1 && !fs_history_error(), "the new manual save was not archived");
    // Its own copy stays hidden behind the live slot; the save it replaced now has a row.
    list_open();
    CHECK(bar_bound == 1 && LD32(ADDR(slidelist) + 0x88) == ROW_COUNT + 1 && LD32(ADDR(slidelist) + 0x40) == ROW_COUNT &&
          LD32(ADDR(row_slot) + 0x38) == 0x7fffffff, "the open list did not take the new row");
    history_update(newest_save(), NULL);
    CHECK(history_count == count + 1, "an unchanged save was archived twice");
}
int main(int argc, char **argv) {
    CHECK(argc == 3, "usage: <profile> full|empty");
    config.profile = argv[1];
    fs_host_set_profile(argv[1]);
    storage_init(NULL);
    game_start();
    CHECK(hook_count == 9, "%d hooks registered", hook_count);
    if (!strcmp(argv[2], "empty")) {
        CHECK(list_setup() == 6 && row_hook(0xe80, 0) == ADDR(manager), "the game's list changed without history");
        puts("PASS no archived saves leaves the game's list alone");
        return 0;
    }
#define RUN(f, what) f(); puts("PASS " what)
    RUN(check_list, "order, duplicates, unusable folders, dates, places and play time");
    RUN(check_previews, "previews: right picture, cache reuse and eviction");
    RUN(check_choice, "choice and confirmation, damaged saves refused");
    RUN(check_load, "an archived load redirects reads until the world is back");
    RUN(check_abandoned, "cancelled, closed, late and endless loads end the redirect");
    RUN(check_other_rows, "live rows, the Save screen and damage after the choice");
    RUN(check_fallbacks, "setting off, quick save busy and unknown records use the game's list");
    RUN(check_new_save, "a new manual save updates the list");
    return 0;
}
