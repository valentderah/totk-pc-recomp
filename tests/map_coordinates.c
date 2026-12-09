// Check the full-map UI contract without opening the game or touching a save.
#include <assert.h>
#include <stdarg.h>
#if !__has_include("patches.h")
#define RT_PATCH_PAGE UINT64_C(0x7003adf000)
#endif
#include "../runtime/map_coordinates.c"

const int rt_game_version = 143;
static _Alignas(16) unsigned char memory[4096], patch[4096];
static const uint16_t stock[] = {'L','i','n','k',0};
static int setting, world_map = 1, visible = 1, updates;
static uint64_t time_ns, receiver;
static char drawn[40];
static unsigned player_layer = 2;
static float player[3] = {NAN, 0, NAN};
static int hooks;
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
int rt_patch_set(const char *name) { assert(!strcmp(name,"maplegend")); return 3; }
void rt_patch_switch(int set, int on) { assert(set==3); hooks=on; }

int cfg_bool(const char *key) { assert(!strcmp(key, "TOTK_MAP_CURSOR_COORDINATES")); return setting; }
uint64_t plat_now_ns(void) { return time_ns; }
int menu_ui_open(const char *s) {
    assert(!strcmp(s, "AppMenuBG_00") || !strcmp(s, "AppMenuOverlay_00"));
    return visible;
}
int menu_ui_world_map_layout(uint64_t l) { assert(l == receiver); return world_map; }
void *rt_patch_page(void) { return patch; }
int mem_guest_readable(uint64_t a, uint64_t n) {
    uintptr_t begin = (uintptr_t)memory, end = begin + sizeof memory;
    return a >= begin && a <= end && n <= end - a;
}
void rt_register_host(uint64_t a, GuestFn f) {
    assert((a == RT_PATCH_PAGE + 0xc90 && f == f_7003adfc90) ||
           (a == RT_PATCH_PAGE + 0xca0 && f == f_7003adfca0));
}
uint64_t rt_call(Cpu *c, uint64_t fn, int n, ...) {
    va_list ap; va_start(ap, n);
    uint64_t a[5] = {0};
    for (int i = 0; i < n; ++i) a[i] = va_arg(ap, uint64_t);
    va_end(ap);
    if (fn == MAIN_V143 + 0x91a954) {
        assert(n == 1 && mem_guest_readable(a[0], sizeof player));
        memcpy((void *)(uintptr_t)a[0],player,sizeof player); return 0;
    }
    if (fn == MAIN_V143 + 0x401ad0) {
        assert(n == 2 && !a[1] && mem_guest_readable(a[0],sizeof player)); return player_layer;
    }
    assert(mem_guest_readable(c->sp, sizeof(MapScratch)));
    c->x[2] = 123456; c->nzcv = 0;
    if (fn == MAIN_V143 + 0xba42c0) {
        assert(n == 4 && a[0] == c->sp && *(uint64_t *)(uintptr_t)a[1] == MAIN_V143+0x2cbad9d &&
               *(uint64_t *)(uintptr_t)a[2] == MAIN_V143+0x2caae27 && a[3] == 1);
        MapMessage *m = (void *)(uintptr_t)a[0];
        *m = (MapMessage){.text=(uintptr_t)stock,.units=4,.attributes=42};
    } else {
        assert(fn == MAIN_V143 + 0xba1730 && n == 5 && a[0] == receiver &&
               a[1] == MAIN_V143+0x2c2f106 && a[2] == c->sp && a[3] == 1 && !a[4]);
        MapMessage *m = (void *)(uintptr_t)a[2];
        const uint16_t *p = (void *)(uintptr_t)m->text;
        assert(m->units >= 0 && (size_t)m->units < sizeof drawn && p[m->units] == 0);
        for (int i = 0; i <= m->units; ++i) drawn[i] = (char)p[i];
        ++updates;
    }
    return 1;
}
static void tick(float x, float north) {
    time_ns += 100000000;
    memcpy(memory+WORLD_EAST, &x, 4); memcpy(memory+WORLD_NORTH, &north, 4);
    Cpu c = {0}; c.x[0] = (uintptr_t)memory; c.sp = (uintptr_t)(memory+sizeof memory); c.nzcv = 0xa0000000;
    Cpu saved = c;
    f_7003adfc90(&c); c.x[0]=0; saved.x[0]=0; f_7003adfca0(&c);
    assert(!memcmp(&c, &saved, sizeof c));
}
int main(void) {
    memory[SCREEN_STATE]=2;
    receiver=(uintptr_t)(memory+1024); memcpy(memory+LAYOUT,&receiver,8);
    tick(0,0); assert(!updates);
    setting=1; tick(-123.9f,45.9f); assert(updates==1 && !strcmp(drawn,"-0123, 0045, ----"));
    tick(-123.1f,45.1f); assert(updates==1);
    tick(0,-4000); assert(updates==2 && !strcmp(drawn,"0000, -4000, ----"));
    world_map=0; tick(10,20); assert(updates==3 && !strcmp(drawn,"Link"));
    tick(10,20); assert(updates==3);
    world_map=1; tick(4999.4f,12); assert(!strcmp(drawn,"4999, 0012, ----"));
    tick(NAN,5); assert(!strcmp(drawn,"Link"));
    tick(6000,0); assert(!strcmp(drawn,"Link"));
    tick(-12,999); assert(!strcmp(drawn,"-0012, 0999, ----"));
    memory[SCREEN_STATE]=1; tick(3,4); setting=0; tick(3,4);
    memory[SCREEN_STATE]=2; tick(3,4); assert(!strcmp(drawn,"Link"));
    visible=0; setting=1; tick(100,300); assert(!strcmp(drawn,"Link"));
    visible=1; tick(100,300); assert(!strcmp(drawn,"0100, 0300, ----"));
    setting=0; tick(100,300); assert(!strcmp(drawn,"Link"));
    setting=1; float zoom=1; unsigned layer=2;
    memcpy(memory+MAP_ZOOM,&zoom,4); memcpy(memory+MAP_LAYER,&layer,4);
    tick(-110.5f,23.5f);
    player[0]=-110.5f; player[2]=-23.5f; map_coordinates_refresh(); assert(hooks);
    tick(-112.5f,24.5f); assert(!strcmp(drawn,"Link")); // native XYZ, including negative altitude
    tick(-113.f,24.5f); assert(!strcmp(drawn,"-0113, 0024, ----"));
    zoom=2; memcpy(memory+MAP_ZOOM,&zoom,4); tick(-112.f,23.5f); assert(!strcmp(drawn,"-0112, 0023, ----"));
    tick(-111.f,23.f); assert(!strcmp(drawn,"Link"));
    layer=1; memcpy(memory+MAP_LAYER,&layer,4); tick(-110.5f,23.5f); assert(!strcmp(drawn,"-0110, 0023, ----"));
    setting=0; tick(-110.5f,23.5f); assert(!strcmp(drawn,"Link"));
    assert(!hooks);
    puts("World cursor formatting, map layer, pane reuse, live disable, bounds and guest state OK.");
}
