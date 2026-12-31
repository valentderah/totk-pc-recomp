// totk.exe entry: reserves the guest address space, parses the command line and runs one mode.
//
//   totk.exe [--exefs DIR] [--romfs DIR] [--profile DIR] <mode>
//     --selftest        layout, dispatch table and host-function registry; needs no game files
//     --probe-mods      the mods folder scan, order and switches (mods.c), the size table entries of the members of
//                       mods' packs (restbl_probe.c); needs no game files
//     --probe-loader    load and relocate the modules, check them against the measured 1.2.1 values
//     --probe-kernel, --probe-ipc, --probe-services, --probe-fs    host probes
//     --probe-discord  the Rich Presence IPC exchange; skips without a Discord client; no game files
//     --probe-control  the control socket (control.c) on 127.0.0.1: requests, errors, the HTTP guard; no game files
//     --probe-playtime  the play time file, its ticks and saves (playtime.c); needs no game files
//     --probe-stats     the Achievements tab's save readers, goals.ini and unlock rule (stats.c); no game files
//     --probe-dpi       the process DPI awareness (per-monitor v2) and the primary monitor's size; no game files
//     --probe-gfx-abi   NVN object layouts against nvn.h's reserved sizes; needs no game files
//     --probe-nvn, --probe-nvn-tex, --probe-window, --probe-shader, --probe-vkmem, --probe-vkexec    graphics probes
//     --probe-astc      the compute ASTC decoder against astc_decode_ldr; needs no game files
//     --probe-movie     host VP9 movie::Decoder on one RomFS movie; skips without game data
//     --boot            run the game to the first NVN call
//     --seconds S       run the game (implies --boot's start-up) until the world clock (game time since the loaded
//                       save's first frame) passed S seconds, then exit 0 at that present
//     --shot PNG        with --seconds: save that frame; env TOTK_GPU=null|vulkan selects the back end
//     (no mode)         run the game
//
// Also here: the runtime services the generated code calls besides rt_dispatch and rt_svc (rt_brk, rt_udf,
// rt_ticks, the function profiler hook), logging, SHA-256, and the crash reporter (a vectored exception handler that
// names the lifted function, the host and guest registers, the machine code around the fault, the guest frame-pointer
// chain and the memory the registers point at).
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "config_app.h"
#include "crash_explain.h"
#include "fs.h"
#include "host.h"
#include "layout.h"
#include "loadwin.h"
#include "mods.h"
#include "platform/platform.h"
#include "prompts_diamond.h"
#include "save_profiles.h"
#include "sha256.h"
#include "stats.h"

#define MAX_MODULES 16

// ---- logging, tracing, hashing
unsigned rt_trace;

// Log file. A game run whose stderr is not a file already (started from Explorer, a shortcut or a console) also
// writes its log to logs\totk.log next to totk.exe, so a player has one to attach to a report; run_game.py and
// `2> file` keep their own file. Each start moves the earlier logs to totk.1.log .. totk.4.log. A file stops at 64 MiB
// (TOTK_TRACE can write that much). Lines from before log_open wait in a static buffer: mem_init runs first so that
// nothing else lands in the guest address space, and an earlier open would put the CRT's heap there.
#define LOG_KEEP 5
#define LOG_CAP (64ull << 20)
enum { LOG_EARLY, LOG_FILE, LOG_OFF };
static int g_log_state;
static PlatAppend *g_log_file;
static char g_log_path[PLAT_PATH_MAX * 3];
static char g_log_early[32768];
static size_t g_log_early_n;
static uint64_t g_log_bytes;

void rt_log_raw(const char *p, size_t n) {
    fwrite(p, 1, n, stderr);
    if (lw_taking_log) lw_log(p, n);   // the loading window's Details view (loadwin.c)
    int state = __atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE);
    if (state == LOG_EARLY) {
        size_t at = __atomic_fetch_add(&g_log_early_n, n, __ATOMIC_RELAXED);
        if (at + n <= sizeof g_log_early) memcpy(g_log_early + at, p, n);
    } else if (state == LOG_FILE) {
        uint64_t at = __atomic_fetch_add(&g_log_bytes, n, __ATOMIC_RELAXED);
        if (at + n <= LOG_CAP) {
            plat_append_write(g_log_file, p, n);
        } else if (at <= LOG_CAP) {   // the first write past the cap says so, once
            static const char cut[] = "[host] log: the file reached 64 MiB, the rest of this run goes to stderr only\n";
            plat_append_write(g_log_file, cut, sizeof cut - 1);
        }
    }
}

void rt_vlogf(const char *fmt, va_list ap) {
    char buf[2048];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n > 0) rt_log_raw(buf, n < (int)sizeof buf ? (size_t)n : sizeof buf - 1);
}

void rt_logf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    rt_vlogf(fmt, ap);
    va_end(ap);
}

void rt_log(const char *fmt, ...) {
    char buf[2048];
    int n = snprintf(buf, sizeof buf, "[host] ");
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf + n, sizeof buf - n - 1, fmt, ap);
    va_end(ap);
    n = k < 0 ? n : n + k < (int)sizeof buf - 1 ? n + k : (int)sizeof buf - 2;
    buf[n++] = '\n';
    rt_log_raw(buf, n);
}

const char *rt_log_path(void) {
    return __atomic_load_n(&g_log_state, __ATOMIC_ACQUIRE) == LOG_FILE ? g_log_path : NULL;
}

// Opens the log file for a game run (game = 1) and writes the buffered lines to it; anything else drops them. Runs on
// the main thread before the boot starts other threads.
static void log_open(int game) {
    char dir[PLAT_PATH_MAX * 3], from[PLAT_PATH_MAX * 3 + 16], to[PLAT_PATH_MAX * 3 + 16];
    char *cut = NULL;
    if (game && !plat_stderr_path(dir, sizeof dir) && plat_exe_path(dir, sizeof dir)) {
        cut = plat_last_sep(dir);
        char *f = strrchr(dir, '/');
        if (f > cut) cut = f;
    }
    if (cut && (size_t)(cut - dir) + sizeof "/logs" <= sizeof dir) {
        strcpy(cut, "/logs");
        plat_file_mkdir_p(dir);
        for (int i = LOG_KEEP - 1; i > 0; i--) {   // totk.3.log -> totk.4.log, ..., totk.log -> totk.1.log
            if (i > 1) snprintf(from, sizeof from, "%s/totk.%d.log", dir, i - 1);
            else snprintf(from, sizeof from, "%s/totk.log", dir);
            snprintf(to, sizeof to, "%s/totk.%d.log", dir, i);
            if (plat_file_exists(from)) plat_file_replace(from, to);
        }
        snprintf(g_log_path, sizeof g_log_path, "%s/totk.log", dir);
        g_log_file = plat_append_open(g_log_path);
    }
    if (!g_log_file) {
        __atomic_store_n(&g_log_state, LOG_OFF, __ATOMIC_RELEASE);
        return;
    }
    size_t n = __atomic_load_n(&g_log_early_n, __ATOMIC_RELAXED);
    if (n > sizeof g_log_early) n = sizeof g_log_early;
    plat_append_write(g_log_file, g_log_early, n);
    g_log_bytes = n;
    __atomic_store_n(&g_log_state, LOG_FILE, __ATOMIC_RELEASE);
    rt_log("log: %s", g_log_path);
}

static void parse_trace(void) {
    const char *e = cfg_get("TOTK_TRACE");   // no default: nothing is traced when unset
    if (!e) return;
    static const struct { const char *name; unsigned bit; } names[] = {
        {"svc", RT_TRACE_SVC}, {"host", RT_TRACE_HOSTCALL}, {"ipc", RT_TRACE_IPC}, {"fs", RT_TRACE_FS},
        {"gfx", RT_TRACE_GFX}, {"perf", RT_TRACE_PERF}, {"sched", RT_TRACE_SCHED}, {"audio", RT_TRACE_AUDIO},
        {"present", RT_TRACE_PRESENT}, {"all", ~0u}};
    for (const char *p = e; *p;) {
        size_t n = strcspn(p, ",");
        int known = 0;
        for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
            if (strlen(names[i].name) == n && !strncmp(p, names[i].name, n)) rt_trace |= names[i].bit, known = 1;
        if (!known && n) rt_log("TOTK_TRACE: unknown item '%.*s' (svc, host, ipc, fs, gfx, perf, sched, audio, present, all)", (int)n, p);
        p += n + (p[n] == ',');
    }
}

void rt_sha256(const void *p, size_t n, uint8_t out[32]) { sha256(p, n, out); }

// ---- configuration
static RtConfig cfg;
const RtConfig *rt_config(void) { return &cfg; }

// ---- runtime services the generated code calls (cpu.h)
volatile int g_fnprof = 0;   // bitmask: FNPROF_RES (resolution.c), FNPROF_DIAMOND (prompts_diamond.c)
void fnprof_hit(uint64_t addr, uint64_t lr, uint64_t x0) {
    (void)lr;
    if (g_fnprof & FNPROF_RES) res_fn_hit(addr, x0);
    if (g_fnprof & FNPROF_DIAMOND) prompts_diamond_fn_hit(addr, x0);
}

// cpu.h RT_FPCR_NOTE: diagnostic only, the write itself takes effect as before (runtime/simd.h slow paths).
void rt_fpcr_rmode(uint64_t fpcr, uint64_t lr) {
    static int seen;
    if (__atomic_exchange_n(&seen, 1, __ATOMIC_RELAXED)) return;
    static const char *const mode[] = {"nearest", "+inf", "-inf", "zero"};
    char at[128];
    rt_log("fpcr: guest code set rounding mode %s (FPCR %#llx), in a function called from %s", mode[(fpcr >> 22) & 3],
           (unsigned long long)fpcr, ldr_describe(lr, at, sizeof at));
}

void rt_brk(Cpu *c, uint32_t imm, uint64_t pc) {
    char at[128], lr[128];
    rt_fatal("brk #%#x at %s (lr %s)", imm, ldr_describe(pc, at, sizeof at), ldr_describe(c->x[30], lr, sizeof lr));
}

void rt_udf(Cpu *c, uint64_t pc) {
    char at[128], lr[128];
    rt_fatal("undefined instruction at %s (lr %s)", ldr_describe(pc, at, sizeof at),
             ldr_describe(c->x[30], lr, sizeof lr));
}

// CNTPCT_EL0: the Switch counter runs at 19.2 MHz. The scale is set before main, so no thread reads it half written.
static PlatScale tick_scale;

__attribute__((constructor)) static void tick_scale_init(void) { tick_scale = plat_scale(19200000u, plat_counter_hz()); }

uint64_t rt_ticks(void) { return plat_scaled(tick_scale, plat_counter()); }

// ---- crash reporter
// The lifted function that contains a host code address, by the nearest function start below it; 0 outside the lifted
// code. *host, when given, gets the function's host start. Runs only in the crash handler: one pass over the linked
// modules' function tables per address (under a millisecond for 1.4.3's 283k functions) and no allocation, so a fault
// inside the heap or with the heap lock held still gets its report.
static uint64_t lifted_function_at(uintptr_t rip, uintptr_t *host) {
    static RtModule mods[MAX_MODULES];
    static int n = -1;
    if (n < 0) n = rt_linked_modules(mods, MAX_MODULES);
    uintptr_t best = 0, last = 0;
    uint64_t guest = 0;
    for (int i = 0; i < n; i++)
        for (uint64_t k = 0; k < mods[i].count; k++) {
            uintptr_t f = (uintptr_t)mods[i].fns[k];
            if (f > last) last = f;
            if (f <= rip && f > best) best = f, guest = mods[i].addrs[k];
        }
    // The lifted code is one range with the host code outside it (kernel.c ap_init checks that); an address above the
    // last function start is taken for host code, which costs only the last function's body.
    if (!best || rip > last) return 0;
    if (host) *host = best;
    return guest;
}

static uint64_t lifted_function(uintptr_t rip) { return lifted_function_at(rip, NULL); }

static int readable(uint64_t a, uint64_t n) { return plat_mem_readable(a, n); }

// The machine code around the faulting instruction: 32 bytes before rip, then 32 from rip. The user's totk.exe is built
// on their machine, so its offsets need not match ours; these bytes and the offset into the lifted function find the
// same instruction in a local build of that version, and with it the guest instruction and the operands' registers.
static void crash_code_bytes(uintptr_t rip) {
    uint8_t b[64];
    int before = 32;
    if (!plat_mem_read(rip - 32, b, sizeof b)) {
        before = 0;   // rip near the start of a mapping: the bytes from rip only
        if (!plat_mem_read(rip, b + 32, 32)) return;
    }
    rt_logf("  host code at rip-%d:", before);
    for (int i = 32 - before; i < 64; i++) rt_logf("%s%02x", i == 32 ? " | " : " ", b[i]);
    rt_log_raw("\n", 1);
}

// 64 bytes around each register value that points at readable memory, as 8-byte words from 16 bytes below the value,
// the word holding the value marked with *. Host and guest registers that land on the same window share a line. A
// guest pointer is a host address here (the guest address space is mapped one to one), so both kinds are read alike.
// The guest registers come from the Cpu, which the lifted code writes back only at calls and returns, so the host
// registers carry the faulting function's live values.
typedef struct { uint64_t start; char names[56]; uint64_t w[8]; } CrashWin;

static void crash_win_add(CrashWin *wins, int *n, int cap, const char *name, uint64_t v) {
    if (v < 0x10000 || v > 0x00007fffffffffffull) return;   // small integers and non-canonical values
    uint64_t start = (v & ~7ull) - 16;
    for (int i = 0; i < *n; i++)
        if (wins[i].start == start) {
            size_t len = strlen(wins[i].names);
            if (len + strlen(name) + 2 < sizeof wins[i].names)
                snprintf(wins[i].names + len, sizeof wins[i].names - len, " %s", name);
            return;
        }
    if (*n == cap || !plat_mem_read(start, wins[*n].w, sizeof wins[*n].w)) return;
    wins[*n].start = start;
    snprintf(wins[*n].names, sizeof wins[*n].names, "%s", name);
    (*n)++;
}

static void crash_memory(const PlatCrash *x, const Cpu *c) {
    static CrashWin wins[64];   // the crash handler runs once (busy flag), so static storage needs no allocation
    static const char *const gpr_names[16] = PLAT_GPR_NAMES;
    int n = 0;
    char name[8];
    if (x->has_regs)
        for (int i = 0; i < 16; i++) crash_win_add(wins, &n, 64, gpr_names[i], x->gpr[i]);
    if (c) {
        for (int i = 0; i < 31; i++) snprintf(name, sizeof name, "x%d", i), crash_win_add(wins, &n, 64, name, c->x[i]);
        crash_win_add(wins, &n, 64, "sp", c->sp);
    }
    if (!n) return;
    rt_logf("  memory at the register values (8-byte words from value-16, * the value's word):\n");
    for (int i = 0; i < n; i++) {
        rt_logf("  %016llx %-12s", (unsigned long long)wins[i].start, wins[i].names);
        for (int k = 0; k < 8; k++) rt_logf(" %s%016llx", k == 2 ? "*" : "", (unsigned long long)wins[i].w[k]);
        rt_log_raw("\n", 1);
    }
    // The guest stack above sp: the crashing function's spills and locals, and the callers' saved registers
    uint64_t s[16];
    if (c && plat_mem_read(c->sp, s, sizeof s))
        for (int i = 0; i < 16; i += 4)
            rt_logf("  guest stack sp+0x%02x: %016llx %016llx %016llx %016llx\n", i * 8, (unsigned long long)s[i],
                    (unsigned long long)s[i + 1], (unsigned long long)s[i + 2], (unsigned long long)s[i + 3]);
}

// 1.2.1: a fault right after a compound physics shape was asked for its first child's material (the call returning to
// main+0xe056d4 reads the result without a check). The shape (vtable main+0x45e1218, built by main+0x7359fc) is in x20
// there. It returns null when no child slot is both live (bitmap at +0x88) and filled (shape pointer at +0 of the
// 0x78-byte records at +0x80). Every child is filled when the shape is built, so the list tells children removed later
// (null shape) from children switched off (clear bit), and the names name the object. Runs only in the crash handler.
static void crash_compound_shape(const Cpu *c) {
    if (!c || rt_game_version != 121 || c->x[30] != MOD_MAIN_BASE + 0xe056d4) return;
    uint64_t shape = c->x[20];
    if (!readable(shape, 0x1a0) || LD64(shape) != MOD_MAIN_BASE + 0x45e1218) {
        rt_logf("  compound shape: x20 %#llx is not one\n", (unsigned long long)shape);
        return;
    }
    uint32_t children = LD32(shape + 0x190), records = LD32(shape + 0x78);
    uint64_t rec = LD64(shape + 0x80);
    rt_logf("  compound shape %#llx (holder %#llx): %u children, %u records at %#llx, live bits:",
            (unsigned long long)shape, (unsigned long long)(c->x[21] - 0x38), children, records,
            (unsigned long long)rec);
    uint32_t n = children > 0x400 ? 0x400 : children;   // the bitmap holds 0x400 bits
    for (uint32_t w = 0; w < (n + 31) / 32; w++) rt_logf(" %08x", LD32(shape + 0x88 + 4 * w));
    rt_log_raw("\n", 1);
    if (records > 0x400 || !readable(rec, (uint64_t)records * 0x78)) return;
    for (uint32_t i = 0; i < records; i++) {
        uint64_t r = rec + (uint64_t)i * 0x78, child = LD64(r), s = LD64(r + 8);
        char name[33];
        size_t k = 0;
        for (; k < 32 && readable(s + k, 1); k++) {
            name[k] = *(const char *)(uintptr_t)(s + k);
            if (!name[k]) break;
        }
        name[k] = 0;
        int live = LD32(shape + 0x88 + 4 * (i >> 5)) >> (i & 31) & 1;
        rt_logf("    child %3u: shape %#llx%s \"%s\"\n", i, (unsigned long long)child, live ? "" : " (off)", name);
    }
}

// The first fault of another thread while a report is being written: crash_handler adds it at the report's end.
static struct { const char *what, *module; uintptr_t offset; int access; uint64_t addr; uint32_t tid; } crash_other;
static volatile int32_t crash_other_taken, crash_other_ready, crash_others;

// A host function the guest calls (hostfn.c) whose code holds pc, for the host frames: " = host <name>", or nothing.
static void crash_host_name(uintptr_t pc) {
    const char *h = hostfn_name_of_code(plat_code_start(pc));
    if (h) rt_logf(" = host %s", h);
}

// The report's closing line, which names the fault again. Players paste the end of a log into issues, and the end of a
// report is memory rows, file lists and stack words. crash_handler fills the line as the values become known and logs
// it wherever the report ends, also where a report stops half way, so logging it reads this buffer only. It starts with
// "crash:", so a report still has one "FATAL:" line, the one tools/exefs_plugins.py looks for.
static char crash_line[1024];

__attribute__((format(printf, 1, 2))) static void crash_line_add(const char *fmt, ...) {
    size_t n = strlen(crash_line);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(crash_line + n, sizeof crash_line - n, fmt, ap);
    va_end(ap);
}

static void crash_line_log(void) {
    if (crash_line[0]) rt_logf("%s\n", crash_line);
}

// One report per process, written by the first thread that faults. Another thread that faults meanwhile (the same bad
// object read by several threads, or a thread that ran on into state the first left half done) waits for that report,
// whose end ends the process; ending the process from here cut the first report off after its first lines. A fault
// inside the report, on the reporting thread, ends it with one line that says so.
static void crash_wait_or_exit(const PlatCrash *x, uint32_t owner, uint32_t self, volatile int32_t *done) {
    static volatile int32_t nested;
    if (owner == self) {
        if (!plat_xchg32(&nested, 1)) {
            rt_logf("  (the crash report faulted itself: %s at host %p; the report ends here)\n", x->what,
                    (void *)x->rip);
            crash_line_log();
        }
        plat_exit(71);
    }
    __atomic_fetch_add(&crash_others, 1, __ATOMIC_RELAXED);
    if (!plat_xchg32(&crash_other_taken, 1)) {
        crash_other.what = x->what, crash_other.module = x->module, crash_other.offset = x->offset;
        crash_other.access = x->access, crash_other.addr = x->addr, crash_other.tid = self;
        __atomic_store_n(&crash_other_ready, 1, __ATOMIC_RELEASE);
    }
    // Bounded: a report stuck on a lock that a stopped thread holds still ends the process with exit code 71
    for (int ms = 0; ms < 30000 && !__atomic_load_n(done, __ATOMIC_ACQUIRE); ms += 50) plat_sleep_ms(50);
    while (__atomic_load_n(done, __ATOMIC_ACQUIRE)) plat_sleep_ms(1000);   // the loading window may hold the end
    rt_logf("  (the crash report of thread %u did not finish in 30 s)\n", owner);
    crash_line_log();
    plat_exit(71);
}

static volatile uint32_t crash_owner;   // the thread writing the report

static void crash_handler(const PlatCrash *x) {
    static volatile int32_t done;
    uint32_t self = plat_thread_id(), prev = 0;
    if (!__atomic_compare_exchange_n(&crash_owner, &prev, self, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        crash_wait_or_exit(x, prev, self, &done);
    char d[160];
    uintptr_t rip = x->rip;
    // What x holds goes into the closing line before anything is read that could fault
    crash_line_add("crash: %s at ", x->what);
    if (x->module && !*x->module) crash_line_add("host %p (outside every module)", (void *)rip);
    else crash_line_add("%s+%#llx", x->module ? x->module : "totk", (unsigned long long)x->offset);
    if (x->access >= 0)
        crash_line_add(", %s address %#llx", x->access == 1 ? "writing" : x->access == 8 ? "executing" : "reading",
                       (unsigned long long)x->addr);
    if (x->cxx_type) crash_line_add(", C++ type %s", x->cxx_type);
    rt_logf("FATAL: %s (%#x) at host %p (", x->what, x->code, (void *)rip);
    if (x->module && !*x->module) rt_logf("outside every module)");
    else rt_logf("%s+%#llx)", x->module ? x->module : "totk", (unsigned long long)x->offset);
    if (x->access >= 0)
        rt_logf(", %s address %#llx", x->access == 1 ? "writing" : x->access == 8 ? "executing" : "reading",
                (unsigned long long)x->addr);
    rt_log_raw("\n", 1);
    if (x->cxx_type)
        rt_logf("  C++ type %s%s%s\n", x->cxx_type, x->cxx_what ? ", what(): " : "", x->cxx_what ? x->cxx_what : "");
    // A driver that runs out of memory faults or throws (std::bad_alloc) instead of returning an error: the commit
    // tells that apart from a driver bug, as rt_fatal's line does for our own failed allocations.
    double proc, used, limit;
    plat_commit_info(&proc, &used, &limit);
    rt_logf("  memory commit: this process %.0f MB, the system %.0f of %.0f MB\n", proc, used, limit);
    uintptr_t fstart = 0;
    uint64_t f = x->module ? 0 : lifted_function_at(rip, &fstart);
    if (f) {
        rt_logf("  in lifted function f_%llx = %s, host +%#llx into it\n", (unsigned long long)f,
                ldr_describe(f, d, sizeof d), (unsigned long long)(rip - fstart));
        crash_line_add(", in %s", d);
    } else if (!x->module && plat_code_start(rip)) {
        // host code: the offset differs per build, so the function start and the host function it is, when it is one
        rt_logf("  in host code, function at totk+%#llx", (unsigned long long)(plat_code_start(rip) - plat_exe_base()));
        crash_host_name(rip);
        rt_log_raw("\n", 1);
    }
    if (x->has_regs) {
        static const char *const gpr_names[16] = PLAT_GPR_NAMES;
        for (int i = 0; i < 16; i++)
            rt_logf("  %-3s %016llx%s", gpr_names[i], (unsigned long long)x->gpr[i], i % 4 == 3 ? "\n" : "");
        crash_code_bytes(rip);
    }
    // abort and invalid parameter: where the host code called it; a fault in this executable: the host calls that led
    // there; a fault in another module: the driver code and the host calls that led into it
    uintptr_t exe = plat_exe_base();
    for (int i = 0; i < x->nframes; i++) {
        const char *m = x->frame_module[i];
        if (m) {
            rt_logf("  host frame %2d: %s+%#llx\n", i, *m ? m : "outside every module",
                    (unsigned long long)x->frame_offset[i]);
            continue;
        }
        uint64_t g = lifted_function(x->frames[i]);
        rt_logf("  host frame %2d: totk+%#llx", i, (unsigned long long)(x->frames[i] - exe));
        if (g) rt_logf(" in lifted function f_%llx", (unsigned long long)g);
        else crash_host_name(x->frames[i]);
        rt_log_raw("\n", 1);
    }
    if (x->frames_left_out) rt_logf("  (%d frames in other modules left out)\n", x->frames_left_out);
    Cpu *c = kern_cpu();
    if (c) {
        for (int i = 0; i < 31; i++)
            rt_logf("  x%-2d %016llx%s", i, (unsigned long long)c->x[i], i % 4 == 3 ? "\n" : "");
        // pc: the guest code running, or the host function a guest call entered (its name tells the host call apart)
        rt_logf("  sp  %016llx\n  pc  %016llx", (unsigned long long)c->sp, (unsigned long long)c->pc);
        if (hostfn_name(c->pc)) rt_logf(" (%s)", ldr_describe(c->pc, d, sizeof d));
        rt_logf("  lr %s\n", ldr_describe(c->x[30], d, sizeof d));
        crash_line_add(", lr %s", d);
        uint64_t fp = c->x[29];
        for (int n = 0; n < 32 && fp && !(fp & 7) && readable(fp, 16); n++) {
            uint64_t next = LD64(fp), lr = LD64(fp + 8);
            rt_logf("  guest frame %2d: %s\n", n, ldr_describe(lr, d, sizeof d));
            if (next <= fp || next - fp > (64u << 20)) break;
            fp = next;
        }
    } else {
        rt_logf("  not on a guest thread\n");
    }
    crash_memory(x, c);
    crash_compound_shape(c);
    fs_crash_report();   // a mod's file that did not open or load often comes before the crash it causes
    kern_free_cores_note();
    int others = __atomic_load_n(&crash_others, __ATOMIC_RELAXED);
    if (__atomic_load_n(&crash_other_ready, __ATOMIC_ACQUIRE)) {
        rt_logf("  meanwhile %d other thread%s faulted, the first: thread %u, %s at %s+%#llx", others,
                others == 1 ? "" : "s", crash_other.tid, crash_other.what,
                !crash_other.module ? "totk" : *crash_other.module ? crash_other.module : "outside every module",
                (unsigned long long)crash_other.offset);
        if (crash_other.access >= 0)
            rt_logf(", %s address %#llx", crash_other.access == 1 ? "writing" : crash_other.access == 8 ? "executing"
                                                                                                         : "reading",
                    (unsigned long long)crash_other.addr);
        rt_log_raw("\n", 1);
    }
    int emods = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (m && m->enabled) emods++;
    }
    CrashInfo ci = {
        .fatal_msg = crash_line,
        .fault_what = x->what,
        .fault_module = x->module,
        .cxx_type = x->cxx_type,
        .commit_used_mb = used,
        .commit_limit_mb = limit,
        .enabled_mods = emods,
    };
    char head[192], advice[640];
    crash_explain_text(&ci, head, sizeof head, advice, sizeof advice);
    rt_log("[crash] %s", head);
    crash_line_log();
    fflush(stderr);
    __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
    lw_fatal_explained(head, advice, crash_line);
    plat_exit(71);
}

// ---- self-test: layout, dispatch table, host-function registry, without game files
static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FAIL: " __VA_ARGS__); putchar('\n'); } } while (0)

static double now_s(void) { return (double)plat_now_ns() / 1e9; }

static volatile int host_probe_hits;
static void host_probe(Cpu *c) { host_probe_hits++; c->x[0] = 42; }

// The instruction set build_game.py --cpu compiled for: v3 (AVX2/FMA/BMI2, the default) or v2 (SSE4.2/POPCNT).
#ifndef RT_CPU_LEVEL
#define RT_CPU_LEVEL 3
#endif

static void check_cpu(void) {
    __builtin_cpu_init();
#if RT_CPU_LEVEL >= 3
    int ok = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2");
    printf("cpu: x86-64-v3 (AVX2, FMA, BMI2) %s\n", ok ? "present" : "MISSING");
    CHECK(ok, "the lifted code is built for x86-64-v3");
#else
    int ok = __builtin_cpu_supports("sse4.2") && __builtin_cpu_supports("popcnt");
    printf("cpu: x86-64-v2 (SSE4.2, POPCNT) %s\n", ok ? "present" : "MISSING");
    CHECK(ok, "the lifted code is built for x86-64-v2");
#endif
}

// Layout: ascending, no overlap, below 2^39, and inside the window mem_init reserved.
static void check_layout(void) {
    const RtLayoutEntry *lay = rt_layout;
    int n = rt_layout_count;
    printf("layout: %d modules\n", n);
    for (int i = 0; i < n; i++) {
        printf("  %-8s base %#llx  size %#10llx  end %#llx\n", lay[i].name, (unsigned long long)lay[i].base,
               (unsigned long long)lay[i].size, (unsigned long long)(lay[i].base + lay[i].size));
        CHECK(lay[i].size > 0, "%s has size 0", lay[i].name);
        CHECK(lay[i].base % 0x10000 == 0, "%s base is not 64 KiB aligned", lay[i].name);
        CHECK(lay[i].base + lay[i].size <= RT_KERNEL_BASE, "%s reaches into the kernel region", lay[i].name);
        if (i) {
            CHECK(lay[i].base > lay[i - 1].base, "%s base is not above %s", lay[i].name, lay[i - 1].name);
            CHECK(lay[i - 1].base + lay[i - 1].size <= lay[i].base, "%s overlaps %s", lay[i - 1].name, lay[i].name);
        }
        uint64_t end;
        int ours = plat_mem_state(lay[i].base, lay[i].base + 1, &end) == PLAT_MEM_RESERVED;
        CHECK(ours, "%s is not inside the reserved module window", lay[i].name);
    }
    const RtGuestLayout *g = mem_layout();
    printf("guest memory: aslr %#llx+%#llx stack %#llx heap %#llx alias %#llx+%#llx kernel %#llx host functions %#llx\n",
           (unsigned long long)g->aslr.base, (unsigned long long)g->aslr.size, (unsigned long long)g->stack.base,
           (unsigned long long)g->heap.base, (unsigned long long)g->alias.base, (unsigned long long)g->alias.size,
           (unsigned long long)g->kernel.base, (unsigned long long)g->hostfn.base);
    CHECK(g->alias.base + g->alias.size <= lay[0].base && g->heap.base + g->heap.size <= g->alias.base,
          "guest regions overlap");
}

// Every function start dispatches to its own function. The word after a start (unless that is a start too), a
// misaligned address and the word below the module dispatch to nothing.
static void check_modules(const RtModule *mods, int n) {
    uint64_t total = 0;
    for (int i = 0; i < n; i++) {
        const RtModule *m = &mods[i];
        const RtLayoutEntry *l = NULL;
        for (int k = 0; k < rt_layout_count; k++)
            if (!strcmp(rt_layout[k].name, m->name)) l = &rt_layout[k];
        CHECK(l && l->base == m->base && l->size == m->size, "%s: linked base/size differ from the layout", m->name);

        uint64_t bad = 0, bad_neg = 0;
        for (uint64_t k = 0; k < m->count; k++) {
            uint64_t a = m->addrs[k];
            if (rt_dispatch_lookup(a) != m->fns[k] && bad++ < 5)
                printf("  FAIL: %s_fn_addrs[%llu] %#llx does not dispatch to its function\n", m->name,
                       (unsigned long long)k, (unsigned long long)a);
            int next_is_start = k + 1 < m->count && m->addrs[k + 1] == a + 4;
            if ((!next_is_start && rt_dispatch_lookup(a + 4)) || rt_dispatch_lookup(a + 2)) bad_neg++;
        }
        if (rt_dispatch_lookup(m->base - 4)) bad_neg++;
        failures += bad > 0;
        CHECK(!bad_neg, "%s: %llu addresses that are not function starts dispatch to a function", m->name,
              (unsigned long long)bad_neg);
        uint64_t lo = m->count ? m->addrs[0] : 0, hi = m->count ? m->addrs[m->count - 1] : 0;
        printf("  %-8s %8llu functions, first %#llx, last %#llx: %s\n", m->name, (unsigned long long)m->count,
               (unsigned long long)lo, (unsigned long long)hi, bad || bad_neg ? "FAIL" : "ok");
        total += m->count;
    }
    printf("  total    %8llu functions\n", (unsigned long long)total);
}

static void bench(const RtModule *mods, int n) {
    uint64_t total = 0, sink = 0;
    double t0 = now_s();
    for (int i = 0; i < n; i++) {
        for (uint64_t k = 0; k < mods[i].count; k++) sink += (uintptr_t)rt_dispatch_lookup(mods[i].addrs[k]);
        total += mods[i].count;
    }
    double dt = now_s() - t0;
    __asm__ volatile("" ::"r"(sink));
    if (total) printf("lookup: %.1f ns per function start (address order)\n", dt * 1e9 / (double)total);
}

// Memory SVCs without modules: heap, physical memory in the alias region, a stack move, QueryMemory, GetInfo.
static void check_memory(void) {
    const RtGuestLayout *g = mem_layout();
    RtMemoryInfo q;
    uint64_t heap = 0, v = 0;
    int before = failures;
    CHECK(mem_set_heap_size(0x400000, &heap) == 0 && heap == g->heap.base, "SetHeapSize 4 MiB");
    memset((void *)(uintptr_t)heap, 0xAB, 0x400000);
    mem_query(heap + 0x1000, &q);
    CHECK(q.base == heap && q.size == 0x400000 && q.state == 5 && q.perm == 3, "QueryMemory on the heap");
    CHECK(mem_set_heap_size(0x300000, &heap) != 0, "SetHeapSize accepts a size that is not a 2 MiB multiple");

    uint64_t a = g->alias.base + 0x100000;
    CHECK(mem_map_physical(a, 0x10000) == 0, "MapPhysicalMemory");
    ST64(a + 0x8000, 0x1234);
    CHECK(mem_map_physical(a - 0x4000, 0x20000) == 0 && LD64(a + 0x8000) == 0x1234,
          "MapPhysicalMemory over a mapped range lost its contents");
    mem_query(a, &q);
    CHECK(q.base == a - 0x4000 && q.size == 0x20000 && q.state == 5, "QueryMemory on mapped alias pages");
    mem_info(7, &v);
    CHECK(v == 0x400000 + 0x20000, "GetInfo 7 (used memory) %#llx", (unsigned long long)v);

    uint64_t stack = g->stack.base + 0x100000;
    ST64(a + 8, 0x99);
    CHECK(mem_map(stack, a, 0x4000) == 0 && LD64(stack + 8) == 0x99, "MapMemory alias -> stack did not copy");
    ST64(stack + 0x10, 0x5678);
    mem_query(stack, &q);
    CHECK(q.base == stack && q.size == 0x4000 && q.state == 0xB, "QueryMemory on a moved stack");
    mem_query(a, &q);
    CHECK(q.base == a && q.state == 5 && q.perm == 0, "QueryMemory on a moved stack's source");
    CHECK(mem_unmap_physical(a, 0x4000) != 0, "UnmapPhysicalMemory under a moved stack");
    CHECK(mem_unmap(stack, a, 0x4000) == 0 && LD64(a + 0x10) == 0x5678, "UnmapMemory did not copy the stack back");

    CHECK(mem_unmap_physical(a - 0x4000, 0x20000) == 0, "UnmapPhysicalMemory");
    mem_query(a, &q);
    CHECK(q.state == 0 && q.base == g->alias.base && q.size == g->alias.size, "QueryMemory on the free alias region");
    CHECK(mem_map_physical(a, 0x1000) == 0 && LD64(a + 0x10) == 0 && mem_unmap_physical(a, 0x1000) == 0,
          "remapped physical memory is not zeroed");
    // past the pool whatever its size (TOTK_APP_POOL, TOTK_TEX_HEAP_EXTRA_MB): 4 GiB fits a grown one
    CHECK(mem_map_physical(a, (g->pool + 0x100000) & ~0xfffffull) == 0x10801,
          "MapPhysicalMemory beyond the pool is not LimitReached");
    mem_query(RT_HOSTFN_BASE + 0x40, &q);
    CHECK(q.state == 0x10 && q.base == RT_HOSTFN_BASE, "QueryMemory on the host-function window");
    mem_query(g->alias.base + g->alias.size + 0x1000, &q);
    CHECK(q.state == 3 && q.base == g->alias.base + g->alias.size, "QueryMemory on host memory");
    CHECK(mem_set_heap_size(0, &heap) == 0, "SetHeapSize 0");
    printf("memory: heap, physical memory, stack move, QueryMemory, GetInfo: %s\n", failures > before ? "FAIL" : "ok");
}

static int selftest(void) {
    static RtModule mods[MAX_MODULES];
    int n = rt_linked_modules(mods, MAX_MODULES);

    check_cpu();
    check_layout();
    uint64_t probe = hostfn_register("<selftest probe>", host_probe);

    double t0 = now_s();
    hostfn_seal();
    double dt = now_s() - t0;
    RtDispatchStats s = rt_dispatch_stats();
    printf("dispatch: %d modules linked, table covers %#llx-%#llx: %llu slots, %.1f MiB reserved, built in %.0f ms\n",
           n, (unsigned long long)s.lo, (unsigned long long)s.hi, (unsigned long long)s.slots,
           (double)s.table_bytes / (1 << 20), dt * 1e3);
    check_modules(mods, n);
    CHECK(s.functions > 0, "no functions linked");
    Cpu *c = plat_aligned_alloc(sizeof(Cpu), 64);
    memset(c, 0, sizeof *c);
    rt_fpcr_threshold(c);
    uint64_t r = rt_call(c, probe, 1, (uint64_t)7);
    CHECK(rt_dispatch_lookup(probe) && r == 42 && host_probe_hits == 1 && c->x[30] == 0,
          "a registered host function does not dispatch through rt_call");
    CHECK(!rt_dispatch_lookup(probe + 16), "an unregistered host-function address dispatches");
    CHECK(rt_dispatch_lookup(RT_RET_HOST), "the rt_call return sentinel is not registered");
    plat_aligned_free(c);
    bench(mods, n);

    void *k1 = mem_kernel_alloc(0x200, 16), *k2 = mem_kernel_alloc(0x2000, 0x1000);
    CHECK((uintptr_t)k1 - RT_KERNEL_BASE < RT_KERNEL_SIZE && !((uintptr_t)k2 & 0xFFF) && k1 != k2,
          "kernel-region allocation");
    mem_kernel_free(k1, 0x200);
    CHECK(mem_kernel_alloc(0x200, 16) == k1, "a freed kernel-region block is not reused");
    check_memory();

    float used, total, proc;
    plat_mem_info(&used, &total, &proc);
    if (proc >= 0) printf("process: working set %.0f MiB\n", proc);
    printf("selftest: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}

// --probe-crash-call and --probe-crash-null crash on purpose, to check the report of a fault outside this executable.
// call: strlen in the C runtime library (ucrtbase.dll, libc.so.6) reads address 8, the way a driver faults inside a
// call the host made; the report names the library and the host frames that called it. null: a call through a null
// function pointer, which leaves rip at 0, outside every module. Both end with exit code 71 and a FATAL line in the
// log.
static size_t (*volatile probe_strlen)(const char *) = strlen;
static void (*volatile probe_null)(void);

// --probe-crash-host: host code in this executable writes address 0 on the main thread. --probe-crash-race: a host
// thread does, and a second host thread as soon as the first one's report has begun; the log holds the first report
// whole, with a line naming the second fault, because crash_handler makes the second thread wait.
static int *volatile probe_zero;

static void probe_host_write(void *later) {
    while (later && !__atomic_load_n(&crash_owner, __ATOMIC_ACQUIRE)) plat_sleep_ms(0);
    *probe_zero = 1;
}

static int probe_crash(int kind) {
    if (kind == 1) probe_null();
    else if (kind == 2) probe_host_write(NULL);
    else if (kind == 3) {
        PlatThread *t = plat_thread_new(probe_host_write, NULL, "probe-crash first");
        plat_thread_new(probe_host_write, (void *)1, "probe-crash second");
        plat_thread_join(t);
    } else printf("%zu\n", probe_strlen((const char *)(uintptr_t)8));
    printf("probe-crash: still running, the crash did not happen\n");
    return 1;
}

static int usage(const char *argv0) {
    fprintf(stderr, "usage: %s [--exefs DIR] [--romfs DIR] [--profile DIR] [--selftest | --probe-loader | "
                    "--probe-cfg | --probe-dpi | --probe-mods | --probe-playtime | --probe-stats | --probe-kernel | --probe-ipc | --probe-services | --probe-fs | --probe-gfx-abi | "
                    "--probe-nvn | --probe-nvn-tex | --probe-window | --probe-shader | --probe-vkmem | "
                    "--probe-vkexec | --probe-astc | --probe-movie | --probe-crash-call | --probe-crash-null | "
                    "--probe-crash-host | --probe-crash-race | --probe-discord | --probe-control | "
                    "--prepare-shaders | --warm-shaders | --boot | --plugin-init DIR | --seconds S [--shot PNG]]\n", argv0);
    return 2;
}

// Paths for a copied folder (tools/package_build.py). Per path: TOTK_EXEFS, TOTK_ROMFS, TOTK_PROFILE_DIR, else the
// folder next to totk.exe (exefs with main.npdm, romfs with romfs.bin, any profile folder) if it is there, else the
// path baked in at build time. A relative value is relative to totk.exe's folder.
static char pp_exefs[PLAT_PATH_MAX * 2], pp_romfs[PLAT_PATH_MAX * 2], pp_profile[PLAT_PATH_MAX * 2];

static const char *portable_path(const char *dir, const char *var, const char *sub, const char *must, char *out, size_t cap,
                                 const char *fallback) {
    const char *e = cfg_get(var);
    if (e && *e) {
        int abs_path = e[0] == '\\' || e[0] == '/' || e[1] == ':';
        if (abs_path) snprintf(out, cap, "%s", e);
        else snprintf(out, cap, "%s/%s", dir, e);
        return out;
    }
    char probe[PLAT_PATH_MAX * 3];
    snprintf(out, cap, "%s/%s", dir, sub);
    if (!must) return plat_dir_exists(out) ? out : fallback;   // the folder itself is the sign
    snprintf(probe, sizeof probe, "%s/%s", out, must);
    return plat_file_exists(probe) ? out : fallback;
}

static void portable_paths(RtConfig *c, char *exe, size_t cap) {
    int n = plat_exe_path(exe, cap);
    char *cut = n && n < cap ? plat_last_sep(exe) : NULL;
    if (!cut) return;
    *cut = 0;
    c->exefs = portable_path(exe, "TOTK_EXEFS", "exefs", "main.npdm", pp_exefs, sizeof pp_exefs, c->exefs);
    c->romfs = portable_path(exe, "TOTK_ROMFS", "romfs", "romfs.bin", pp_romfs, sizeof pp_romfs, c->romfs);
    c->profile = portable_path(exe, "TOTK_PROFILE_DIR", "profile", NULL, pp_profile, sizeof pp_profile, c->profile);
}

int config_prepare_paths(int argc, char **argv) {
    cfg = (RtConfig){.exefs = rt_default_exefs, .romfs = rt_default_romfs, .profile = rt_default_profile,
                     .gpu = cfg_get("TOTK_GPU")};
    char exe[PLAT_PATH_MAX * 2];
    portable_paths(&cfg, exe, sizeof exe);
    int profile_arg = 0;
    for (int i = 1; i < argc; i++) {
        const char **path = !strcmp(argv[i], "--exefs") ? &cfg.exefs : !strcmp(argv[i], "--romfs") ? &cfg.romfs
                          : !strcmp(argv[i], "--profile") ? &cfg.profile : NULL;
        if (!path) continue;
        if (++i == argc) {
            fprintf(stderr, "usage: %s --config [--tab NAME] [--exefs DIR] [--romfs DIR] [--profile DIR]\n",
                    argc ? argv[0] : "totk");
            return 2;
        }
        if (path == &cfg.profile) profile_arg = 1;
        *path = argv[i];
    }
    if (!profile_arg && cfg.profile == pp_profile) save_profiles_init(exe);
    return 0;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--config")) return config_main(argc, argv);   // no guest memory: the settings window
    mem_init();   // first: claim the guest address space before anything else can land there; reads totk.ini
    // The build that wrote the log, at its top: an attached log from another install or version shows at a glance.
    rt_log("version: TotK Recomp %s, game %d.%d.%d", rt_port_version, rt_game_version / 100, rt_game_version / 10 % 10,
           rt_game_version % 10);
    // A restart from the settings menu (gfx_present.c gfx_window_closed) starts this process while the one it replaces
    // is still exiting: its log, RomFS and saves are free once it is gone.
    if (plat_restart_wait(30000) < 0) rt_log("restart: the previous process still runs after 30 s; starting anyway");
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    plat_crash_hook(crash_handler);
    parse_trace();
    prof_start();
    // Timed guest waits (kernel.c block_inner) sleep in whole milliseconds; at the default 15.6 ms tick a 1 ms wait
    // costs a full tick. TOTK_TIMER_1MS=0 keeps the default for comparison.
    if (cfg_bool("TOTK_TIMER_1MS")) plat_timer_1ms();
    int power = plat_power_full();
    if (power >= 0)
        rt_log("power: %s", power ? "OS power throttling off (EcoQoS, timer resolution in the background)"
                                  : "OS power throttling: the opt-out was refused");
    if (rt_knob("PROC_TUNE", "1")) {
        char why[160];
        int pt = plat_process_tune(why, sizeof why);
        if (pt >= 0) rt_log("power: %s (TOTK_PROC_TUNE=0 turns it off)", why);
    } else {
        rt_log("power: TOTK_PROC_TUNE=0: process tuning off");
    }
    // Hybrid CPUs: the threads every frame goes through prefer the P-cores (perf_core_thread). TOTK_PCORE=0: off.
    if (rt_knob("PCORE", "1")) {
        char why[160];
        int n = plat_perf_core_setup(why, sizeof why);
        if (n) rt_log("power: %s; the game's main and render threads and the vk replay, recorder and present threads "
                      "prefer the %d P-core ones (TOTK_PCORE=0 turns it off)", why, n);
        else rt_log("power: %s: no P-core preference", why);
    } else {
        rt_log("power: TOTK_PCORE=0: no P-core preference");
    }
    cfg = (RtConfig){.exefs = rt_default_exefs, .romfs = rt_default_romfs, .profile = rt_default_profile,
                     .gpu = cfg_get("TOTK_GPU")};
    char exe[PLAT_PATH_MAX * 2];
    portable_paths(&cfg, exe, sizeof exe);   // command-line paths below still win
    if (cfg.gpu && strcmp(cfg.gpu, "null") && strcmp(cfg.gpu, "vulkan")) {
        rt_logf("TOTK_GPU must be null or vulkan, not '%s'\n", cfg.gpu);
        return 2;
    }
    const char *mode = NULL;
    for (int i = 1; i < argc; i++) {
        const char **path = !strcmp(argv[i], "--exefs") ? &cfg.exefs : !strcmp(argv[i], "--romfs") ? &cfg.romfs
                          : !strcmp(argv[i], "--profile") ? &cfg.profile : NULL;
        if (path) {
            if (++i == argc) return usage(argv[0]);
            *path = argv[i];
        } else if (!strcmp(argv[i], "--seconds")) {
            char *end;
            if (++i == argc) return usage(argv[0]);
            double s = strtod(argv[i], &end);
            if (*end || !(s > 0) || s > 1e6) return usage(argv[0]);
            cfg.seconds = s;
        } else if (!strcmp(argv[i], "--shot")) {
            if (++i == argc) return usage(argv[0]);
            cfg.shot = argv[i];
        } else if (!mode && !strcmp(argv[i], "--plugin-init")) {   // the plugin service run (plugin_init.c)
            if (++i == argc) return usage(argv[0]);
            mode = argv[i - 1];
            cfg.plugin_init = argv[i];
        } else if (!mode && !strncmp(argv[i], "--", 2)) {
            mode = argv[i];
        } else {
            return usage(argv[0]);
        }
    }
    if (cfg.shot && !cfg.seconds) return usage(argv[0]);
    if (cfg.seconds && mode) return usage(argv[0]);
#ifdef _WIN32
    // Only now do we know which ExeFS to use. A collision can still restart us before the loading window,
    // log rotation, play time and shader prewarm start. Probes must not need the game's rtld.
    if (!mode || cfg.plugin_init || !strcmp(mode, "--boot")) plugins_reserve_rtld();
#endif
    if (!mode) {   // the loading window (loadwin.c), with the lines logged so far
        size_t early_n = g_log_early_n < sizeof g_log_early ? g_log_early_n : sizeof g_log_early;
        lw_start(g_log_early, early_n);
    }
    int profile_unlocked = 0;
    if (!mode || !strcmp(mode, "--boot") || !strcmp(mode, "--plugin-init")) {
        // Before playtime, account.uid or save recovery can write the profile. A second startup must not treat a
        // running game's working copy as an interrupted save. Restart already waited for its previous process above.
        int busy;
        if (!plat_profile_lock(cfg.profile, &busy)) {
            if (busy) rt_fatal("profile is already in use by another TotK process: %s", cfg.profile);
            profile_unlocked = 1;
        }
    }
    log_open(!mode);
    if (profile_unlocked)
        rt_log("warning: cannot lock profile %s; continuing without concurrent startup protection", cfg.profile);
    if (!mode) {
        cfg.boot = cfg.seconds > 0;   // --seconds starts the game like --boot, with its checkpoints
        discord_init();   // the Rich Presence thread (discord_rpc.c); it reads totk.ini itself and idles while off
        // A command-line path or the build-time fallback stays outside the portable profile picker.
        if (cfg.profile == pp_profile && !cfg.seconds) save_profiles_init(exe);
        control_init();   // the control socket (control.c): nothing listens unless TOTK_CONTROL is set
        playtime_init();  // the play time thread (playtime.c): the Game tab's play time across runs
        stats_init();     // the Achievements tab's statistics (stats.c); nothing while TOTK_ACHIEVEMENTS is off
        rt_boot();
        return 0;
    }
    if (!strcmp(mode, "--selftest")) return selftest();
    if (!strcmp(mode, "--probe-loader")) return probe_loader();
    if (!strcmp(mode, "--probe-crash-call")) return probe_crash(0);
    if (!strcmp(mode, "--probe-crash-null")) return probe_crash(1);
    if (!strcmp(mode, "--probe-crash-host")) return probe_crash(2);
    if (!strcmp(mode, "--probe-crash-race")) return probe_crash(3);
    if (!strcmp(mode, "--probe-cfg")) return probe_cfg();
#ifdef _WIN32
    if (!strcmp(mode, "--probe-dpi")) return probe_dpi();   // the Win32 DPI awareness of totk.manifest
#endif
    if (!strcmp(mode, "--probe-mods")) return probe_mods();
    if (!strcmp(mode, "--probe-discord")) return probe_discord();
    if (!strcmp(mode, "--probe-control")) return probe_control();
    if (!strcmp(mode, "--probe-playtime")) return probe_playtime();
    if (!strcmp(mode, "--probe-stats")) return probe_stats();
    if (!strcmp(mode, "--probe-kernel")) return probe_kernel();
    if (!strcmp(mode, "--probe-ipc")) return probe_ipc();
    if (!strcmp(mode, "--probe-services")) return probe_services();
    if (!strcmp(mode, "--probe-fs")) return probe_fs();
    if (!strcmp(mode, "--probe-draw-distance")) return probe_draw_distance();
    if (!strcmp(mode, "--probe-gfx-abi")) return probe_gfx_abi();
    if (!strcmp(mode, "--probe-nvn")) return probe_nvn();
    if (!strcmp(mode, "--probe-nvn-tex")) return probe_nvn_tex();
    if (!strcmp(mode, "--probe-window")) return probe_window();
    if (!strcmp(mode, "--probe-shader")) return probe_shader();
    if (!strcmp(mode, "--probe-vkmem")) return probe_vkmem();
    if (!strcmp(mode, "--probe-vkexec")) return probe_vkexec();
    if (!strcmp(mode, "--probe-astc")) return probe_astc();
    if (!strcmp(mode, "--probe-vkdevice")) return probe_vkdevice();
    if (!strcmp(mode, "--probe-movie")) return probe_movie();
    if (!strcmp(mode, "--prepare-shaders")) return vk_pipeline_prepare_shaders();
    if (!strcmp(mode, "--warm-shaders")) return vk_pipeline_warm_shaders();
    if (!strcmp(mode, "--boot")) { cfg.boot = 1; rt_boot(); return 0; }
    if (!strcmp(mode, "--plugin-init")) { rt_boot_plugin_init(); return 0; }
    return usage(argv[0]);
}
