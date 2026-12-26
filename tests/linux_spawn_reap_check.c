// Real short-lived generator children exercise production Linux detached spawning without game files.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <link.h>
#include <pthread.h>
static int fail_reaper_thread;
static int fixture_pthread_create(pthread_t *thread, const pthread_attr_t *attributes,
                                  void *(*fn)(void *), void *arg) {
    if (fail_reaper_thread) return EAGAIN;
    return pthread_create(thread, attributes, fn, arg);
}
// Observe the handle's lifetime without relying on a particular malloc implementation.
static void *watched;
static void fixture_free(void *p) {
    if (p && p == __atomic_load_n(&watched, __ATOMIC_ACQUIRE))
        __atomic_store_n(&watched, NULL, __ATOMIC_RELEASE);
    free(p);
}
#define free fixture_free
#define pthread_create fixture_pthread_create
#include "platform/linux.c"
#undef pthread_create
#undef free

static int checks, failures;

// The game's static TLS is over 64 KiB (71.7 KiB in a 1.4.3 build). The harness carries more than that, so a thread
// stack sized without the TLS fails here as it does in the game: pthread_create returns EINVAL (issue #1668).
static _Thread_local volatile char big_tls[96 << 10];

static int harness_tls(struct dl_phdr_info *info, size_t size, void *arg) {
    (void)size;
    for (int i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_TLS) *(size_t *)arg += info->dlpi_phdr[i].p_memsz;
    return 0;
}

static void *small_thread_ran;
static void small_thread(void *arg) { __atomic_store_n(&small_thread_ran, arg, __ATOMIC_RELEASE); }
#define CHECK(condition, name) do { \
    checks++; \
    if (!(condition)) { failures++; printf("FAIL Linux generator reaping: %s\n", name); } \
} while (0)

static void record_stack(void *arg) {
    stack_t *ss = arg;
    if (sigaltstack(NULL, ss) || (ss->ss_flags & SS_DISABLE)) ss->ss_sp = NULL;
}

static int proceed, exited;
static pthread_key_t exit_key;
static void mark_exit(void *arg) { __atomic_store_n(&exited, 1, __ATOMIC_RELEASE); }

static void gated_worker(void *arg) {
    pthread_setspecific(exit_key, arg);
    while (!__atomic_load_n(&proceed, __ATOMIC_ACQUIRE)) plat_sleep_ms(1);
    pthread_exit(NULL);
}

static int wait_for_exit(void) {
    uint64_t end = plat_now_ms() + 1000;
    while (!__atomic_load_n(&exited, __ATOMIC_ACQUIRE) && plat_now_ms() < end) plat_sleep_ms(1);
    return __atomic_load_n(&exited, __ATOMIC_ACQUIRE);
}

static void worker_lifetime(void) {
    size_t retained = 0;
    for (int i = 0; i < 128; i++) {
        stack_t ss = {0};
        PlatThread *t = plat_thread_new(record_stack, &ss, "stack test");
        CHECK(t, "start short-lived worker");
        if (!t) return;
        if (i & 1) plat_thread_join(t);
        else if (!plat_thread_join_ns(t, 1000000000)) {
            CHECK(0, "timed join");
            plat_thread_join(t);
        }
        CHECK(ss.ss_sp, "worker has an alternate signal stack");
        unsigned char page;
        if (ss.ss_sp && mincore(ss.ss_sp, 1, &page) == 0) retained += ss.ss_size;
    }
    printf("worker stack mappings retained after 128 joins: %zu bytes\n", retained);
    CHECK(!retained, "joined workers release their signal stacks");

    // pthread key destructors run after the worker's cleanup handlers. Exercise both orders.
    if (pthread_key_create(&exit_key, mark_exit)) {
        CHECK(0, "create exit marker");
        return;
    }
    for (int detach_first = 0; detach_first <= 1; detach_first++) {
        __atomic_store_n(&exited, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&proceed, !detach_first, __ATOMIC_RELEASE);
        PlatThread *t = plat_thread_new(gated_worker, (void *)1, "detach test");
        CHECK(t, "start detached worker");
        if (!t) return;
        __atomic_store_n(&watched, t, __ATOMIC_RELEASE);
        if (detach_first) {
            CHECK(!plat_thread_join_ns(t, 1000000), "timeout leaves handle valid");
            plat_thread_detach(t);
            __atomic_store_n(&proceed, 1, __ATOMIC_RELEASE);
            CHECK(wait_for_exit(), "callback finishes after detach");
        } else {
            CHECK(wait_for_exit(), "worker cleanup before detach");
            plat_thread_detach(t);
        }
        CHECK(!__atomic_load_n(&watched, __ATOMIC_ACQUIRE), "detached thread handle released");
    }
    pthread_key_delete(exit_key);
}

typedef struct { pid_t pid[256]; int count, zombies; } Children;

static Children children(void) {
    Children result = {0};
    DIR *tasks = opendir("/proc/self/task");
    if (!tasks) { fprintf(stderr, "cannot inspect /proc/self/task\n"); exit(2); }
    struct dirent *task;
    while ((task = readdir(tasks))) {
        if (task->d_name[0] < '0' || task->d_name[0] > '9') continue;
        char path[512];
        snprintf(path, sizeof path, "/proc/self/task/%s/children", task->d_name);
        FILE *list = fopen(path, "r");
        if (!list) continue;   // a reaper thread can finish while the task list is being inspected
        int value;
        while (fscanf(list, "%d", &value) == 1) {
            int duplicate = 0;
            for (int i = 0; i < result.count; i++) if (result.pid[i] == value) duplicate = 1;
            if (duplicate || result.count == 256) continue;
            char stat_path[64], stat[1024];
            snprintf(stat_path, sizeof stat_path, "/proc/%d/stat", value);
            FILE *file = fopen(stat_path, "r");
            if (!file) continue;
            size_t n = fread(stat, 1, sizeof stat - 1, file);
            fclose(file);
            stat[n] = 0;
            char *end = strrchr(stat, ')');
            if (!end || end[1] != ' ' || !end[2]) continue;
            result.pid[result.count++] = (pid_t)value;
            result.zombies += end[2] == 'Z';
        }
        fclose(list);
    }
    closedir(tasks);
    return result;
}

static int file_exists_in(const char *dir, const char *name) {
    char path[2048];
    if (snprintf(path, sizeof path, "%s/%s", dir, name) >= (int)sizeof path) return 0;
    return access(path, F_OK) == 0;
}

static void cleanup_observed_zombies(Children observed) {
    // Observation must happen first: waiting here earlier would hide the production resource leak.
    for (int i = 0; i < observed.count; i++) {
        int status;
        pid_t waited;
        do waited = waitpid(observed.pid[i], &status, WNOHANG);
        while (waited < 0 && errno == EINTR);
    }
}

static Children wait_until_reaped(void) {
    uint64_t end = plat_now_ms() + 500;
    Children last;
    do {
        last = children();
        if (!last.count) break;
        plat_sleep_ms(5);
    } while (plat_now_ms() < end);
    return last;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK(!children().count, "fixture starts without children");
    worker_lifetime();
    big_tls[0] = 1;
    size_t tls = 0;
    dl_iterate_phdr(harness_tls, &tls);
    printf("harness TLS: %zu bytes\n", tls);
    CHECK(big_tls[0] == 1 && tls > (64u << 10), "the harness's TLS is larger than 64 KiB, like the game's");
    // plat_open_folder's reaper: a thread asking for 64 KiB of room starts
    CHECK(plat_thread_spawn(small_thread, (void *)1, "reap", 64 << 10), "a thread with 64 KiB of room starts");
    uint64_t ran_by = plat_now_ms() + 1000;
    while (!__atomic_load_n(&small_thread_ran, __ATOMIC_ACQUIRE) && plat_now_ms() < ran_by) plat_sleep_ms(1);
    CHECK(__atomic_load_n(&small_thread_ran, __ATOMIC_ACQUIRE), "the 64 KiB thread runs");
    int launched = 0;
    for (int i = 0; i < 12; i++) {
        char script[128];
        snprintf(script, sizeof script, "printf marker > marker-%02d", i);
        const char *command[] = {"/bin/sh", "-c", script, NULL};
        launched += plat_spawn(command, argv[1]) != 0;
    }
    CHECK(launched == 12, "all twelve synthetic generator children start");
    uint64_t end = plat_now_ms() + 2000;
    int completed;
    do {
        completed = 0;
        for (int i = 0; i < 12; i++) {
            char name[32]; snprintf(name, sizeof name, "marker-%02d", i);
            completed += file_exists_in(argv[1], name);
        }
        if (completed == 12) break;
        plat_sleep_ms(5);
    } while (plat_now_ms() < end);
    CHECK(completed == 12, "all twelve generators write their completion markers");
    Children observed = wait_until_reaped();
    printf("short generator children remaining: %d, zombies: %d\n", observed.count, observed.zombies);
    CHECK(!observed.count && !observed.zombies, "completed generators leave no child process or zombie");
    cleanup_observed_zombies(observed);

    const char *missing[] = {"/definitely-missing-totk-generator", NULL};
    CHECK(!plat_spawn(missing, argv[1]), "a missing executable reports failure");
    const char *valid[] = {"/bin/sh", "-c", "exit 0", NULL};
    char bad_cwd[2048]; snprintf(bad_cwd, sizeof bad_cwd, "%s/missing-working-directory", argv[1]);
    CHECK(!plat_spawn(valid, bad_cwd), "a missing working directory reports failure");
    observed = wait_until_reaped();
    CHECK(!observed.count, "failed spawns leave no children");
    cleanup_observed_zombies(observed);

    const char *delayed[] = {"/bin/sh", "-c", "sleep 0.3; printf done > delayed-marker", NULL};
    uint64_t start = plat_now_ms();
    int ok = plat_spawn(delayed, argv[1]);
    uint64_t elapsed = plat_now_ms() - start;
    CHECK(ok && elapsed < 200 && !file_exists_in(argv[1], "delayed-marker"),
          "spawning a long generator stays asynchronous");
    end = plat_now_ms() + 2000;
    while (!file_exists_in(argv[1], "delayed-marker") && plat_now_ms() < end) plat_sleep_ms(5);
    CHECK(file_exists_in(argv[1], "delayed-marker"), "the long generator still completes normally");
    observed = wait_until_reaped();
    printf("delayed generator spawn time: %llu ms; remaining children: %d, zombies: %d\n",
           (unsigned long long)elapsed, observed.count, observed.zombies);
    CHECK(!observed.count && !observed.zombies, "the completed long generator is reaped");
    cleanup_observed_zombies(observed);
    fail_reaper_thread = 1;
    const char *unstarted[] = {"/bin/sh", "-c", "printf unexpected > thread-failure-marker", NULL};
    CHECK(!plat_spawn(unstarted, argv[1]), "reaper thread failure reports launch failure");
    fail_reaper_thread = 0;
    plat_sleep_ms(50);
    observed = children();
    CHECK(!observed.count && !file_exists_in(argv[1], "thread-failure-marker"),
          "reaper thread failure starts no child");
    cleanup_observed_zombies(observed);
    printf("Linux generator reaping: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
