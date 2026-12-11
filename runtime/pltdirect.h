// PLT stubs bound at lift time (recomp/gen.py --plt-direct): the jump of a lifted PLT stub (adrp x16; ldr x17,
// [x16, #slot]; add x16, x16, #slot; br x17) without rt_dispatch.
//
// The generator resolves the stub's JUMP_SLOT symbol the way runtime/loader.c resolve does when no host function
// claims the name (the module's own definition, else the first module in load order), and emits
// RT_PLT_DIRECT(c, f_<target>, <target>) for the jump. c->pc holds the GOT word the stub loaded, so the guard is the
// loaded value itself: when it is the bound address the stub tail-calls that function directly; when it lies in the
// host-function window (a host override or observer the loader bound, runtime/host.h RT_HOSTFN_BASE) it enters
// hostfn_entry, which dispatch_slow would reach for it; anything else (a GOT word written after the load by a plugin
// init or a cheat, a symbol the generator resolved differently) goes through rt_plt_miss, which logs it and takes
// rt_dispatch. Every value the GOT can hold thus reaches the function rt_dispatch would run.
//
// What the stub no longer does is rt_dispatch's preempt check: a pending request is honoured at the next SVC, host-call
// return, indirect call through rt_dispatch, or by the asynchronous preemption of runtime/kernel.c.
#pragma once
#include "cpu.h"

void rt_hostfn_entry(Cpu *c);   // hostfn.c: the entry of every host-function window slot
void rt_plt_miss(Cpu *c);       // dispatch.c: a bound stub whose GOT word is another address

// runtime/host.h RT_HOSTFN_BASE and RT_RET_HOST: the slots of the host-function window (hostfn.c checks they agree)
#define RT_PLT_HOSTFN_BASE 0x7020000000ull
#define RT_PLT_HOSTFN_SLOTS 0xff000ull

#define RT_PLT_DIRECT(c, f, t)                                                                                   \
    do {                                                                                                         \
        uint64_t pt_ = (c)->pc;                                                                                  \
        if (__builtin_expect(pt_ == (t), 1)) __attribute__((musttail)) return f(c);                             \
        if (pt_ - RT_PLT_HOSTFN_BASE < RT_PLT_HOSTFN_SLOTS) __attribute__((musttail)) return rt_hostfn_entry(c); \
        __attribute__((musttail)) return rt_plt_miss(c);                                                         \
    } while (0)
