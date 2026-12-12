// The setup kit owns GitHub access and installation. Only the menu thread touches
// view. The worker publishes progress without doing file I/O on the present path.
#include "updates.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "platform/platform.h"
extern const char rt_port_version[];
}

namespace updates {
static State view, result;
static std::atomic<bool> done;
static std::atomic<int> progress;
static char dir[PLAT_PATH_MAX], program[PLAT_PATH_MAX + 64], preference[PLAT_PATH_MAX + 64];
static bool appimage;

static bool locate() {
    if (!plat_exe_path(dir, sizeof dir)) return false;
    char *end = plat_last_sep(dir);
    if (!end) return false;
    *end = 0;
    char path[PLAT_PATH_MAX + 64];
    snprintf(path, sizeof path, "%s/totk-install.json", dir);
    if (!plat_file_exists(path)) return false;
    snprintf(preference, sizeof preference, "%s/build-cache/update-channel", dir);
    snprintf(program, sizeof program, "%s/build-kit/python/pythonw.exe", dir);
    if (plat_file_exists(program)) return true;

    // Linux keeps its Python in the AppImage named by installer.steps.rebuild_command.
    snprintf(path, sizeof path, "%s/build-cache/rebuild.txt", dir);
    uint64_t size;
    char *lines = (char *)plat_file_read(path, &size);
    if (!lines) return false;
    char *next = strchr(lines, '\n');
    if (next && !strncmp(next + 1, "--rebuild\n", 10)) {
        *next = 0;
        appimage = plat_path_absolute(lines) && strlen(lines) < sizeof program && plat_file_exists(lines);
        if (appimage) strcpy(program, lines);
    }
    free(lines);
    return appimage;
}

static Phase run(State &s, bool initial) {
    if (initial) {
        if (!locate()) return Idle;
        s.preview = plat_file_exists(preference);
    } else if (s.phase == Checking) {
        if (s.preview) {
            if (!plat_file_write_atomic(preference, "preview", 7)) return Failed;
        } else {
            plat_file_delete(preference);
            if (plat_file_exists(preference)) return Failed;
        }
    }

    char pid[16], path[PLAT_PATH_MAX + 96];
    snprintf(pid, sizeof pid, "%u", plat_process_id());
    snprintf(path, sizeof path, "%s/build-cache/update-%s-%llu.txt", dir, pid, (unsigned long long)plat_now_ns());
    const bool check = s.phase == Checking;
    const char *args[12] = {program};
    int n = 1;
    if (appimage) args[n++] = "--port-updates";
    else {
        args[n++] = "-m";
        args[n++] = "installer.updates";
    }
    args[n++] = dir;
    args[n++] = rt_port_version;
    args[n++] = s.preview ? "preview" : "stable";
    args[n++] = pid;
    args[n++] = check ? "check" : s.version;
    args[n++] = path;
    if (!plat_spawn(args, dir)) return Failed;

    // installer.updates replaces the status file atomically. Bound the wait
    // even if the packaged interpreter cannot start.
    uint64_t until = plat_now_ms() + 30000;
    int last = -1;
    while (plat_now_ms() < until) {
        plat_wait_ns(250000000);
        uint64_t size;
        char *data = (char *)plat_file_read(path, &size);
        if (!data) continue;
        char *tag = strchr(data, '\n');
        if (tag) *tag++ = 0;
        char *percent = tag ? strchr(tag, '\n') : nullptr;
        if (percent) *percent++ = 0;
        char *notes = percent ? strchr(percent, '\n') : nullptr;
        Phase phase = Failed;
        if (!check && !strcmp(data, "downloading") && percent) {
            int value = atoi(percent);
            if (value != last) until = plat_now_ms() + 300000;
            progress = last = value;
            free(data);
            continue;
        }
        if (check && !strcmp(data, "current")) phase = Current;
        if (check && !strcmp(data, "available") && tag && *tag && strlen(tag) < sizeof s.version) {
            strcpy(s.version, tag);
            snprintf(s.notes, sizeof s.notes, "%s", notes ? notes + 1 : "");
            phase = Available;
        }
        if (!check && !strcmp(data, "ready")) phase = Ready;
        free(data);
        plat_file_delete(path);
        return phase;
    }
    plat_file_delete(path);
    return Failed;
}

static void worker(void *initial) {
    result.phase = run(result, initial != nullptr);
    done = true;
}

static bool busy() { return view.phase == Checking || view.phase == Downloading; }

static void start(bool initial) {
    result = view;
    progress = 0;
    done = false;
    if (!plat_thread_spawn(worker, initial ? &view : nullptr, "updates", 0))
        view.phase = initial ? Idle : Failed;
}

const State& poll() {
    static bool started;
    if (!started) {
        started = true;
        view.phase = Checking;
        start(true);
    }
    if (busy()) {
        if (done) view = result;
        else view.percent = progress;
    }
    return view;
}

void check(bool preview) {
    if (busy() || view.phase == Idle || view.phase == Ready) return;
    view = {};
    view.phase = Checking;
    view.preview = preview;
    start(false);
}

void install() {
    if (view.phase != Available) return;
    view.phase = Downloading;
    start(false);
}
}
