// SPDX-License-Identifier: MIT OR Apache-2.0
// Win32 primitives of the RenHDrum bridge, on pthreads and dlfcn (Linux).
#ifndef RENHDRUM_POSIX_H
#define RENHDRUM_POSIX_H

#ifndef _GNU_SOURCE
#error "renhdrum_posix.h: define _GNU_SOURCE before the first #include"
#endif
#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

typedef int32_t LONG;
typedef int64_t LONG64;
typedef uint32_t DWORD;
typedef uint32_t ULONG;
typedef int BOOL;
typedef void *HMODULE;
typedef void *FARPROC;
typedef uint64_t ULONGLONG;
typedef union { int64_t QuadPart; } LARGE_INTEGER;

#define WINAPI
#define MAX_PATH PATH_MAX
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2u
#define TIMER_ALL_ACCESS 0x1F0003u

// Slim reader/writer lock.
typedef pthread_rwlock_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_RWLOCK_INITIALIZER
static inline void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_wrlock(l); }
static inline void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_rwlock_unlock(l); }
static inline void AcquireSRWLockShared(SRWLOCK *l) { pthread_rwlock_rdlock(l); }
static inline void ReleaseSRWLockShared(SRWLOCK *l) { pthread_rwlock_unlock(l); }

// Interlocked operations: full barriers, Win32 return values.
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG xchg, LONG cmp) {
    __atomic_compare_exchange_n(p, &cmp, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}
static inline LONG64 InterlockedCompareExchange64(volatile LONG64 *p, LONG64 xchg, LONG64 cmp) {
    __atomic_compare_exchange_n(p, &cmp, xchg, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}
static inline LONG InterlockedExchange(volatile LONG *p, LONG v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline LONG64 InterlockedExchange64(volatile LONG64 *p, LONG64 v) {
    return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedIncrement(volatile LONG *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }

static inline void Sleep(DWORD ms) {
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
}
static inline BOOL SwitchToThread(void) { return sched_yield() == 0; }

static inline FARPROC GetProcAddress(HMODULE m, const char *name) { return dlsym(m, name); }
static inline BOOL FreeLibrary(HMODULE m) { return dlclose(m) == 0; }

// Handle: a thread or a waitable timer.
typedef struct rh_posix_handle {
    int is_timer;
    int joined;
    pthread_t thread;
    struct timespec due;   // CLOCK_MONOTONIC
} *HANDLE;

typedef struct { DWORD (*fn)(void *); void *arg; } rh_posix_start;

static inline void *rh_posix_trampoline(void *p) {
    rh_posix_start s = *(rh_posix_start *)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}

static inline HANDLE CreateThread(void *attr, size_t stack, DWORD (*fn)(void *), void *arg, DWORD flags, DWORD *id) {
    (void)attr; (void)stack; (void)flags; (void)id;
    HANDLE h = calloc(1, sizeof *h);
    rh_posix_start *s = malloc(sizeof *s);
    if (!h || !s) { free(h); free(s); return NULL; }
    s->fn = fn;
    s->arg = arg;
    if (pthread_create(&h->thread, NULL, rh_posix_trampoline, s)) { free(h); free(s); return NULL; }
    return h;
}

static inline HANDLE CreateWaitableTimerExW(void *attr, const void *name, DWORD flags, DWORD access) {
    (void)attr; (void)name; (void)flags; (void)access;
    HANDLE h = calloc(1, sizeof *h);
    if (h) h->is_timer = 1;
    return h;
}

// Relative due times only (negative, 100 ns units).
static inline BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER *due, LONG period, void *fn, void *arg,
                                      void *wake, ULONG delay) {
    (void)period; (void)fn; (void)arg; (void)wake; (void)delay;
    if (!h || !h->is_timer || due->QuadPart > 0) return 0;
    int64_t ns = -due->QuadPart * 100;
    clock_gettime(CLOCK_MONOTONIC, &h->due);
    ns += h->due.tv_nsec;
    h->due.tv_sec += (time_t)(ns / 1000000000LL);
    h->due.tv_nsec = (long)(ns % 1000000000LL);
    return 1;
}

static inline DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (!h) return WAIT_FAILED;
    if (h->is_timer) {
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &h->due, NULL) == EINTR) {}
        return WAIT_OBJECT_0;
    }
    if (h->joined) return WAIT_OBJECT_0;
    int r;
    if (ms == INFINITE) {
        r = pthread_join(h->thread, NULL);
    } else {
        struct timespec at;
        clock_gettime(CLOCK_REALTIME, &at);
        int64_t ns = at.tv_nsec + (int64_t)ms * 1000000LL;
        at.tv_sec += (time_t)(ns / 1000000000LL);
        at.tv_nsec = (long)(ns % 1000000000LL);
        r = pthread_timedjoin_np(h->thread, NULL, &at);
    }
    if (r == ETIMEDOUT) return WAIT_TIMEOUT;
    if (r) return WAIT_FAILED;
    h->joined = 1;
    return WAIT_OBJECT_0;
}

// Detaches a thread not yet joined.
static inline BOOL CloseHandle(HANDLE h) {
    if (!h) return 0;
    if (!h->is_timer && !h->joined) pthread_detach(h->thread);
    free(h);
    return 1;
}

static inline DWORD GetCurrentThreadId(void) { return (DWORD)syscall(SYS_gettid); }
static inline ULONGLONG GetTickCount64(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (ULONGLONG)t.tv_sec * 1000u + (ULONGLONG)t.tv_nsec / 1000000u;
}
#define _stricmp strcasecmp

// A pthread condition cannot wait on a rwlock, so this one polls: callers re-check their state in a loop.
typedef int CONDITION_VARIABLE;
#define CONDITION_VARIABLE_INIT 0
static inline BOOL SleepConditionVariableSRW(CONDITION_VARIABLE *cv, SRWLOCK *l, DWORD ms, ULONG flags) {
    (void)cv; (void)ms; (void)flags;
    struct timespec ts = {0, 200000L};
    ReleaseSRWLockExclusive(l);
    nanosleep(&ts, NULL);
    AcquireSRWLockExclusive(l);
    return 1;
}
static inline void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; }

#endif
