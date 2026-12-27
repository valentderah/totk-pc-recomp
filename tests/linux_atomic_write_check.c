// Exercise the Linux atomic writer without a game or GPU. From the repo root with SDL3 headers installed:
// d=$(mktemp -d)
// clang -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections,--wrap=fsync,--wrap=linkat -Iruntime -Iruntime/platform tests/linux_atomic_write_check.c -ldl -lpthread -lm -o "$d/check"
// (cd "$d" && ./check)
#include "linux.c"
#include <assert.h>

static int interrupt_flush, fail_flush, fail_link;
int __real_fsync(int fd);
int __wrap_fsync(int fd) {
    if (interrupt_flush) _exit(73);
    if (fail_flush) { errno = EIO; return -1; }
    return __real_fsync(fd);
}
int __real_linkat(int, const char *, int, const char *, int);
int __wrap_linkat(int from, const char *a, int to, const char *b, int flags) {
    if (fail_link) { errno = EOPNOTSUPP; return -1; }
    return __real_linkat(from, a, to, b, flags);
}

static void expect(const char *name, const char *text) {
    char buf[16] = {0};
    int fd = open(name, O_RDONLY);
    assert(fd >= 0 && read(fd, buf, sizeof buf) == (ssize_t)strlen(text));
    assert(!strcmp(buf, text));
    close(fd);
}

int main(void) {
    char folder[] = "atomic-XXXXXX";
    assert(mkdtemp(folder) && !chdir(folder));
    const char *name = "pipeline-cache.bin";
    assert(plat_file_write_atomic(name, "old", 3));
    int fd = open(".", O_TMPFILE | O_WRONLY, 0644);
    if (fd < 0) { puts("SKIP: filesystem lacks unnamed temporary files"); return 77; }
    close(fd);
    for (int i = 0; i < 3; i++) {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            static const char cache[1024 * 1024];
            interrupt_flush = 1;
            plat_file_write_atomic(name, cache, sizeof cache);
            _exit(1);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 73);
        expect(name, "old");
    }
    DIR *dir = opendir(".");
    assert(dir);
    int stale = 0;
    for (struct dirent *e; (e = readdir(dir));)
        if (strstr(e->d_name, ".tmp")) stale++;
    closedir(dir);
    fprintf(stderr, "temporary files after 3 interrupted writes: %d\n", stale);
    assert(!stale);
    char prior[128];
    snprintf(prior, sizeof prior, "%s.%u.%u.tmp", name, plat_process_id(), plat_thread_id());
    assert(plat_file_write(prior, "prior", 5));
    fail_flush = 1;
    assert(!plat_file_write_atomic(name, "bad", 3));
    expect(name, "old");
    fail_flush = 0;
    fail_link = 1;
    assert(plat_file_write_atomic(name, "fallback", 8));
    expect(name, "fallback");
    fail_link = 0;
    assert(plat_file_write_atomic(name, "new", 3));
    expect(name, "new");
    expect(prior, "prior");
    assert(!mkdir("sub", 0700));
    assert(plat_file_write_atomic("sub/cache", "nested", 6));
    expect("sub/cache", "nested");
    assert(!mkdir("blocked", 0700));
    assert(!plat_file_write_atomic("blocked", "data", 4));
    dir = opendir(".");
    assert(dir);
    for (struct dirent *e; (e = readdir(dir));)
        assert(!strstr(e->d_name, ".tmp") || !strcmp(e->d_name, prior));
    closedir(dir);
    puts("flush failure, link fallback, replacement, nested paths and rename failure passed");
}
