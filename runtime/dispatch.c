// Indirect-branch dispatch: guest address -> lifted function, O(1).
//
// Layout of the table: one uint32_t slot per 4-byte guest instruction over [lo, hi), where lo is the lowest function
// start of any module and hi is past the highest. A slot is 0 when no function starts there, else the host function's
// address minus `anchor` (an address just below the lowest host function), so 4 bytes are enough as long as all lifted
// code lies within 4 GiB, which a single PE image guarantees. Memory: 4 bytes per 4 guest bytes, i.e. the size of the
// guest range covered. The gaps between code ranges (rodata, data, bss, alignment) are reserved but never written, so
// the OS never backs them with RAM; resident memory is about the total .text size of the modules.
//
// The table is filled once by rt_dispatch_init and then made read-only, so any number of threads read it without
// locks or per-thread caches. Host (HLE) functions at addresses outside the modules live in a small hash table that
// is also fixed at init; they are looked up only after the flat table misses.
#include "crash_explain.h"
#include "dispatch.h"
#include "host.h"
#include "loadwin.h"
#include "mods.h"
#include "platform/platform.h"
#include "pltdirect.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#define TABLE_SPAN_LIMIT (1ull << 30)   // guest bytes covered by the table, and its size in bytes
#define HOST_CAP 8192                   // host function registry, power of two
#define MAX_MODULES 16

// Hot data read by every rt_dispatch: one cache line.
static struct __attribute__((aligned(64))) {
    const uint32_t *slot;
    uintptr_t anchor;
    uint64_t lo;
    uint64_t slots;
} D;

static const RtModule *g_mods[MAX_MODULES];   // sorted by base
static int g_nmods;
static bool g_ready;
static uint64_t g_table_bytes, g_functions;

static struct { uint64_t addr; GuestFn fn; } g_host[HOST_CAP];
static uint64_t g_nhost;

// TOTK_KWORK (rt_kwork): the host-function window (hostfn.c hostfn_register: RT_HOSTFN_BASE + 16 * i for slots
// 0..n-1, every one registered to hostfn_entry) is found by a range check instead of host_lookup's hash. Guest calls to
// the window take dispatch_slow about 0.6 million times a second in 1.4.3 play. bytes: the length of the run of
// registered addresses from RT_HOSTFN_BASE that share one function, 0 with the switch off.
static struct __attribute__((aligned(64))) {
    uint64_t bytes;
    GuestFn fn;
    int mode;
} W;

void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char why[512];   // the message for the loading window (loadwin.h lw_fatal)
    va_list aq;
    va_copy(aq, ap);
    vsnprintf(why, sizeof why, fmt, aq);
    va_end(aq);
    rt_log_raw("FATAL: ", 7);
    rt_vlogf(fmt, ap);
    rt_log_raw("\n", 1);
    va_end(ap);
    // A failed allocation (malloc, realloc, VirtualAlloc) means the commit limit was reached: this line tells a leak of
    // ours (process private bytes near the limit) from a machine short of page file.
    double proc, used, limit;
    plat_commit_info(&proc, &used, &limit);
    rt_log("fatal: memory commit: this process %.0f MB, the system %.0f of %.0f MB", proc, used, limit);
    kern_free_cores_note();
    int emods = 0;
    for (int i = 0; i < mods_count(); i++) {
        const ModInfo *m = mods_at(i);
        if (m && m->enabled) emods++;
    }
    CrashInfo ci = {
        .fatal_msg = why,
        .commit_used_mb = used,
        .commit_limit_mb = limit,
        .enabled_mods = emods,
    };
    char head[192], advice[640];
    crash_explain_text(&ci, head, sizeof head, advice, sizeof advice);
    rt_log("[crash] %s", head);
    fflush(stdout);
    fflush(stderr);
    lw_fatal_explained(head, advice, why);
    _Exit(70);
}

static const RtModule *module_at(uint64_t pc) {
    for (int i = 0; i < g_nmods; i++)
        if (pc - g_mods[i]->base < g_mods[i]->size) return g_mods[i];
    return NULL;
}

const char *rt_guest_name(uint64_t pc, char *buf, int size) {
    const RtModule *m = module_at(pc);
    if (m) snprintf(buf, size, "%#llx (%s+%#llx)", (unsigned long long)pc, m->name, (unsigned long long)(pc - m->base));
    else snprintf(buf, size, "%#llx", (unsigned long long)pc);
    return buf;
}

static uint64_t host_hash(uint64_t addr) { return (addr >> 2) * 0x9E3779B97F4A7C15ull >> 51; }   // 13 bits

static GuestFn host_lookup(uint64_t addr) {
    for (uint64_t h = host_hash(addr), n = 0; n < HOST_CAP; h = (h + 1) & (HOST_CAP - 1), n++) {
        if (g_host[h].addr == addr) return g_host[h].fn;
        if (!g_host[h].addr) return NULL;
    }
    return NULL;
}

void rt_register_host(uint64_t addr, GuestFn fn) {
    if (g_ready) rt_fatal("rt_register_host(%#llx) after rt_dispatch_init", (unsigned long long)addr);
    if (!addr || (addr & 3) || !fn) rt_fatal("rt_register_host: bad entry %#llx", (unsigned long long)addr);
    if (g_nhost >= HOST_CAP / 2) rt_fatal("rt_register_host: more than %d host functions", HOST_CAP / 2);
    uint64_t h = host_hash(addr);
    while (g_host[h].addr && g_host[h].addr != addr) h = (h + 1) & (HOST_CAP - 1);
    if (g_host[h].addr) rt_fatal("rt_register_host: %#llx registered twice", (unsigned long long)addr);
    g_host[h].addr = addr;
    g_host[h].fn = fn;
    g_nhost++;
}

static void *table_alloc(uint64_t bytes) {
    return plat_mem_alloc(bytes);   // zero pages, backed on first write
}

static void table_seal(void *p, uint64_t bytes) {
    if (!plat_mem_protect((uint64_t)(uintptr_t)p, bytes, PLAT_PROT_READ)) rt_fatal("dispatch: sealing the table failed");
}

void rt_dispatch_init(const RtModule *mods, int count) {
    if (g_ready) rt_fatal("rt_dispatch_init called twice");
    if (count <= 0 || count > MAX_MODULES) rt_fatal("rt_dispatch_init: %d modules", count);

    // Modules by base, checked for overlap.
    for (int i = 0; i < count; i++) {
        int j = g_nmods++;
        while (j > 0 && g_mods[j - 1]->base > mods[i].base) { g_mods[j] = g_mods[j - 1]; j--; }
        g_mods[j] = &mods[i];
    }
    for (int i = 1; i < g_nmods; i++)
        if (g_mods[i - 1]->base + g_mods[i - 1]->size > g_mods[i]->base)
            rt_fatal("dispatch: modules %s and %s overlap", g_mods[i - 1]->name, g_mods[i]->name);

    // Function tables: sorted, aligned, inside their module. Range of guest starts and of host functions.
    uint64_t lo = UINT64_MAX, hi = 0;
    uintptr_t host_lo = UINTPTR_MAX, host_hi = 0;
    for (int i = 0; i < g_nmods; i++) {
        const RtModule *m = g_mods[i];
        for (uint64_t k = 0; k < m->count; k++) {
            uint64_t a = m->addrs[k];
            uintptr_t f = (uintptr_t)m->fns[k];
            if ((a & 3) || a - m->base >= m->size)
                rt_fatal("dispatch: %s_fn_addrs[%llu] = %#llx is misaligned or outside the module", m->name,
                         (unsigned long long)k, (unsigned long long)a);
            if (k && a <= m->addrs[k - 1])
                rt_fatal("dispatch: %s_fn_addrs is not strictly ascending at [%llu] = %#llx", m->name,
                         (unsigned long long)k, (unsigned long long)a);
            if (!f) rt_fatal("dispatch: %s_fn_ptrs[%llu] is NULL", m->name, (unsigned long long)k);
            if (f < host_lo) host_lo = f;
            if (f > host_hi) host_hi = f;
        }
        if (m->count) {
            if (m->addrs[0] < lo) lo = m->addrs[0];
            if (m->addrs[m->count - 1] + 4 > hi) hi = m->addrs[m->count - 1] + 4;
        }
    }
    if (hi <= lo) rt_fatal("dispatch: no functions in any module");
    if (hi - lo > TABLE_SPAN_LIMIT)
        rt_fatal("dispatch: modules span %#llx guest bytes, over the %#llx the flat table allows",
                 (unsigned long long)(hi - lo), TABLE_SPAN_LIMIT);
    uintptr_t anchor = (host_lo & ~(uintptr_t)15) - 16;
    if (host_hi - anchor > UINT32_MAX)
        rt_fatal("dispatch: lifted code spans %#llx host bytes; slots hold 32-bit offsets (4 GiB)",
                 (unsigned long long)(host_hi - anchor));

    for (uint64_t h = 0; h < HOST_CAP; h++)
        if (g_host[h].addr && module_at(g_host[h].addr))
            rt_fatal("dispatch: host function at %#llx lies inside module %s", (unsigned long long)g_host[h].addr,
                     module_at(g_host[h].addr)->name);

    uint64_t slots = (hi - lo) >> 2, bytes = (slots * 4 + 0xFFFF) & ~0xFFFFull;
    uint32_t *slot = table_alloc(bytes);
    if (!slot) rt_fatal("dispatch: cannot allocate a %llu-byte table", (unsigned long long)bytes);
    for (int i = 0; i < g_nmods; i++) {
        const RtModule *m = g_mods[i];
        for (uint64_t k = 0; k < m->count; k++)
            slot[(m->addrs[k] - lo) >> 2] = (uint32_t)((uintptr_t)m->fns[k] - anchor);
        g_functions += m->count;
    }
    table_seal(slot, bytes);

    g_table_bytes = bytes;
    D.slot = slot;
    D.anchor = anchor;
    D.lo = lo;
    D.slots = slots;
    W.mode = rt_kwork();
    GuestFn wf = W.mode ? host_lookup(RT_HOSTFN_BASE) : NULL;
    uint64_t wn = 0;
    if (wf)
        while (wn < RT_HOSTFN_SIZE / 16 && host_lookup(RT_HOSTFN_BASE + 16 * wn) == wf) wn++;
    W.fn = wf;
    W.bytes = 16 * wn;
    __atomic_store_n(&g_ready, true, __ATOMIC_RELEASE);
}

GuestFn rt_dispatch_lookup(uint64_t pc) {
    uint64_t i = __builtin_rotateright64(pc - D.lo, 2);   // a misaligned pc lands far above D.slots
    if (i < D.slots && D.slot[i]) return (GuestFn)(D.anchor + D.slot[i]);
    return g_ready ? host_lookup(pc) : NULL;
}

__attribute__((noinline, noreturn, cold)) static void dispatch_fail(Cpu *c) {
    char at[64], lr[64];
    uint64_t pc = c->pc;
    if (!g_ready) rt_fatal("rt_dispatch to %#llx before rt_dispatch_init", (unsigned long long)pc);
    const char *why = (pc & 3) ? "misaligned address"
                    : module_at(pc) ? "not a function start"
                    : "outside every module, no host function registered";
    rt_fatal("rt_dispatch: no function at guest pc %s: %s (lr %s)", rt_guest_name(pc, at, sizeof at), why,
             rt_guest_name(c->x[30], lr, sizeof lr));
}

// TOTK_KWORK=ab: the window in the B blocks, the hash in the A blocks. Out of line, so the rt_ab call gives
// dispatch_slow no stack frame.
__attribute__((noinline)) static void dispatch_window_ab(Cpu *c) {
    if (rt_ab()) __attribute__((musttail)) return W.fn(c);
    GuestFn f = host_lookup(c->pc);
    if (!f) dispatch_fail(c);
    __attribute__((musttail)) return f(c);
}

// Host functions, and the fatal error. A separate tail call keeps the fast path below free of a stack frame.
__attribute__((noinline)) static void dispatch_slow(Cpu *c) {
    uint64_t k = c->pc - RT_HOSTFN_BASE;   // W: what host_lookup returns for these addresses
    if (k < W.bytes && !(k & 15)) {
        if (W.mode == 2) __attribute__((musttail)) return dispatch_window_ab(c);
        __attribute__((musttail)) return W.fn(c);
    }
    GuestFn f = g_ready ? host_lookup(c->pc) : NULL;
    if (!f) dispatch_fail(c);
    __attribute__((musttail)) return f(c);
}

// A pending preempt request at an indirect call (a safe point: the guest state is all in Cpu). Out of line, so
// rt_dispatch keeps no stack frame.
static __attribute__((noinline)) void dispatch_preempt(Cpu *c) {
    kern_checkpoint();
    __attribute__((musttail)) return rt_dispatch(c);
}

// Jump to the guest address in c->pc. Always a tail call, so chains of indirect jumps keep the host stack flat. A
// pending preempt request costs two loads and a branch to check.
void rt_dispatch(Cpu *c) {
    if (__builtin_expect(c->thread && kern_preempt_pending(c->thread), 0))
        __attribute__((musttail)) return dispatch_preempt(c);
    uint64_t i = __builtin_rotateright64(c->pc - D.lo, 2);
    uint32_t off = i < D.slots ? D.slot[i] : 0;
    if (__builtin_expect(!off, 0)) __attribute__((musttail)) return dispatch_slow(c);
    GuestFn f = (GuestFn)(D.anchor + off);
    __attribute__((musttail)) return f(c);
}

// A PLT stub bound at lift time (pltdirect.h RT_PLT_DIRECT) loaded a GOT word that is neither its bound function nor
// a host-function window slot: a GOT slot a plugin init or a cheat rewrote, or a symbol the generator resolved
// otherwise than runtime/loader.c. Correct through rt_dispatch, only slower; the first few are logged with the GOT
// slot (x16 after the stub's add) and the word, so a resolution gap of recomp/gen.py plt_bindings shows in any log.
__attribute__((noinline, cold)) static void plt_miss_log(const Cpu *c) {
    char got[64], to[64];
    rt_log("plt-direct: a bound PLT stub loaded another address: GOT %s holds %s",
           rt_guest_name(c->x[16], got, sizeof got), rt_guest_name(c->pc, to, sizeof to));
}

void rt_plt_miss(Cpu *c) {
    static int logged;
    if (__atomic_load_n(&logged, __ATOMIC_RELAXED) < 16 && __atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 16)
        plt_miss_log(c);
    __attribute__((musttail)) return rt_dispatch(c);
}

// The module ldr_load loaded for m (same name and base), or NULL: a mod plugin the loader left out, or no load at all
// (a probe), so its GOT is not mapped.
static const RtLoaded *loaded_as(const RtModule *m) {
    for (int i = 0; i < ldr_count(); i++) {
        const RtLoaded *l = ldr_module(i);
        if (l->base == m->base && !strcmp(l->name, m->name)) return l;
    }
    return NULL;
}

void rt_plt_check(void) {
    for (int i = 0; i < g_nmods; i++) {
        const RtModule *m = g_mods[i];
        const RtLoaded *l = m->plt_bound_count ? loaded_as(m) : NULL;
        if (!l) continue;
        uint64_t bound = 0, host = 0, other = 0;
        for (uint64_t k = 0; k < m->plt_bound_count; k++) {
            uint64_t slot = m->plt_bound[2 * k], fn = m->plt_bound[2 * k + 1], off = slot - l->base;
            if ((slot & 7) || off >= l->size || l->size - off < 8) {
                other++;
                continue;
            }
            uint64_t v = LD64(slot);
            if (v == fn) bound++;
            else if (v - RT_PLT_HOSTFN_BASE < RT_PLT_HOSTFN_SLOTS) host++;
            else if (other++ < 4) {
                char a[64], b[64], c[64];
                rt_log("plt-direct: %s: GOT %s holds %s, the lift bound %s", m->name, rt_guest_name(slot, a, sizeof a),
                       rt_guest_name(v, b, sizeof b), rt_guest_name(fn, c, sizeof c));
            }
        }
        rt_log("plt-direct: %s: %llu stubs bound at lift time; GOT holds the bound function %llu, a host function %llu, "
               "another word %llu", m->name, (unsigned long long)m->plt_bound_count, (unsigned long long)bound,
               (unsigned long long)host, (unsigned long long)other);
    }
}

// The plugin trace (plugin_init.c, TOTK_PLUGIN_TRACE): the slot of the function start a runs fn from now on. Once per
// traced function, before the game's code runs; the hot path stays as it is. 0 when a is no function start of the
// table or fn lies out of the reach of a slot's 32-bit offset. A PLT stub bound at lift time (pltdirect.h) reaches its
// function without the slot, so its calls are not rerouted; the traced plugin seeds are reached through rt_dispatch.
int rt_dispatch_reroute(uint64_t a, GuestFn fn) {
    uint64_t i = (a - D.lo) >> 2;
    if (!g_ready || (a & 3) || a < D.lo || i >= D.slots || !D.slot[i]) return 0;
    uintptr_t f = (uintptr_t)fn;
    if (f <= D.anchor || f - D.anchor > UINT32_MAX) return 0;
    uint64_t page = (uint64_t)(uintptr_t)&D.slot[i] & ~0xFFFull;
    if (!plat_mem_protect(page, 0x1000, PLAT_PROT_RW)) return 0;
    ((uint32_t *)D.slot)[i] = (uint32_t)(f - D.anchor);   // the table is sealed read-only, unsealed above
    plat_mem_protect(page, 0x1000, PLAT_PROT_READ);
    return 1;
}

RtDispatchStats rt_dispatch_stats(void) {
    return (RtDispatchStats){D.lo, D.lo + D.slots * 4, D.slots, g_table_bytes, g_functions, g_nhost};
}
