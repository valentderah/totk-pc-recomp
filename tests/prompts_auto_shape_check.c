// prompts = auto on a display of another shape, through the production cfg.c (shape_keeps_prompts) with a fake 3440x1440
// display and no shaped prompts folder: output_res keeps the display's shape for auto and for the prompts that need
// no folder, and gives it up for a style whose folder is missing. Needs no game files.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cfg.h"
#include "input_map.h"
#include "platform/platform.h"

static int checks;
#define CHECK(cond) do { checks++; if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); return 1; } } while (0)

// Adapters cfg.c needs; the display is 3440x1440 and no shaped prompts folder exists.
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint8_t *plat_file_read(const char *path, uint64_t *size) { (void)path; (void)size; return NULL; }
int plat_file_exists(const char *path) { (void)path; return 0; }
int64_t plat_file_size(const char *path) { (void)path; return -1; }
int plat_file_write_atomic(const char *path, const void *data, size_t n) { (void)path; (void)data; (void)n; return 0; }
int plat_exe_path(char *out, size_t cap) { return snprintf(out, cap, "./prompts-auto-shape.exe") < (int)cap; }
int plat_setenv(const char *name, const char *value) {
#ifdef _WIN32
    return _putenv_s(name, value ? value : "") == 0;   // an empty value removes the variable
#else
    return (value ? setenv(name, value, 1) : unsetenv(name)) == 0;
#endif
}
int plat_screen_size(int *w, int *h) { *w = 3440; *h = 1440; return 1; }
int romfs_shaped_prompts_ready(const char *folder, unsigned w, unsigned h) { (void)folder; (void)w; (void)h; return 0; }
void rt_log(const char *fmt, ...) { (void)fmt; }
__attribute__((noreturn)) void rt_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    exit(2);
}

static const char *output_res_with(const char *prompts) {
    if (prompts) plat_setenv("TOTK_PROMPTS", prompts);
    else plat_setenv("TOTK_PROMPTS", NULL);
    return cfg_get("TOTK_OUTPUT_RES");
}

int main(void) {
    plat_setenv("TOTK_DEVICE_PROFILE", "desktop");
    plat_setenv("TOTK_OUTPUT_RES", NULL);
    plat_setenv("TOTK_PAD_LAYOUT", NULL);
    cfg_init();
    const char *shape = output_res_with("auto");
    CHECK(shape && strlen(shape) > 0);   // the display's shape, though no prompts folder is there for any style
    char kept[32];
    snprintf(kept, sizeof kept, "%s", shape);
    CHECK(!strcmp(kept, "2560x1080") || !strcmp(kept, "3440x1440"));
    // the same display, the other prompts values
    CHECK(output_res_with("AUTO") && !strcmp(output_res_with("AUTO"), kept));
    CHECK(output_res_with("nintendo") && !strcmp(output_res_with("nintendo"), kept));   // the game's own prompts need none
    CHECK(output_res_with(NULL) && !strcmp(output_res_with(NULL), kept));
    CHECK(!output_res_with("xbox"));          // an explicit style whose folder is missing at that shape gives it up
    CHECK(!output_res_with("playstation"));
    CHECK(!output_res_with("pc"));
    // an output_res of the player's own is never replaced
    plat_setenv("TOTK_OUTPUT_RES", "2560x1440");
    CHECK(!strcmp(output_res_with("auto"), "2560x1440") && !strcmp(output_res_with("xbox"), "2560x1440"));
    printf("PASS prompts = auto at another shape: %d checks\n", checks);
    return 0;
}
