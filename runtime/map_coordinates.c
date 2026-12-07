// The full map reads MapData.CoordForMessage (Link) and refreshes T_Height_00
// only after its X/Y/Z dirty checks. The stick and mouse instead update two
// planar floats on AppMap. Its constructor writes world X and minus world Z
// there (1.4.3 main+0x96cd50/6c); mc_CursorMove compares this same pair at
// main+0x2156348. The interpolated pan centre at +0x2d8 is a different pair.
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "platform/platform.h"
#include <math.h>
#include <stdio.h>
#if __has_include("patches.h")
#include "patches.h"
#endif

#ifdef RT_PATCH_PAGE
#define MAIN_V143 UINT64_C(0x7000000000)
enum { MAP_ZOOM = 0x2bc, MAP_LAYER = 0x2c0, WORLD_EAST = 0x2c8, WORLD_NORTH = 0x2cc, LAYOUT = 0x28, SCREEN_STATE = 0x16e };
typedef struct { uint64_t text; int32_t units; uint32_t padding; uint64_t attributes; } MapMessage;
typedef struct { MapMessage message; uint64_t archive, entry; } MapScratch;

// main+96cd38..96cda4 initializes the cursor from Link's marker and classifies his
// layer before any pan. The display's Z uses the game's own altitude datum and formatter.
static _Thread_local struct {
    uint64_t screen;
    float x, north;
    unsigned layer;
} marker;
static _Thread_local uint64_t tick_screen;
static _Thread_local struct {
    uint64_t screen, layout, sampled, presented;
    int custom, eligible, east, north;
} last;

static uint64_t read64(uint64_t a) {
    uint64_t result; memcpy(&result, (const void *)(uintptr_t)a, sizeof result); return result;
}
static float read_float(uint64_t a) {
    float result; memcpy(&result, (const void *)(uintptr_t)a, sizeof result); return result;
}

static int show_coordinates(Cpu *c, uint64_t layout, int use_cursor, int east, int north) {
    uint64_t scratch = (c->sp - sizeof(MapScratch)) & ~UINT64_C(15);
    if (!mem_guest_readable(scratch, sizeof(MapScratch))) return 0;
    MapScratch *s = (MapScratch *)(uintptr_t)scratch;
    Cpu saved = *c;
    c->sp = scratch;
    *s = (MapScratch){.message.attributes = UINT64_MAX, .archive = MAIN_V143 + 0x2cbad9d,
                      .entry = MAIN_V143 + 0x2caae27};
    // Original localized LayoutMsg/AppMap_00:0000 with its message attributes.
    int ok = (int)rt_call(c, MAIN_V143 + 0xba42c0, 4, scratch, scratch + offsetof(MapScratch, archive),
                          scratch + offsetof(MapScratch, entry), UINT64_C(1));
    if (ok & 1) {
        if (use_cursor) {
            char ascii[32];
            int len = snprintf(ascii, sizeof ascii, "%s%04d, %s%04d, ----",
                               east < 0 ? "-" : "", east < 0 ? -east : east,
                               north < 0 ? "-" : "", north < 0 ? -north : north);
            // Reserve 64 bytes on this build's patch page for the UTF-16 literal.
            // Unlike guest stack scratch, the text survives a deferred layout draw.
            uint8_t *page = rt_patch_page();
            if (!page) { *c = saved; return 0; }
            uint16_t *text = (uint16_t *)(page + 0x880);
            for (int i = 0; i <= len; ++i) text[i] = (uint8_t)ascii[i];
            s->message.text = (uintptr_t)text;
            s->message.units = len;
        }
        // The same layout path and TextBox setter as main+0x918898.
        ok = (int)rt_call(c, MAIN_V143 + 0xba1730, 5, layout, MAIN_V143 + 0x2c2f106,
                          scratch, UINT64_C(1), UINT64_C(0));
    }
    *c = saved;
    return ok & 1;
}

void f_7003adfcb0(Cpu *c) {
    uint64_t screen = c->x[19];
    marker.screen = 0;
    if (!screen || !mem_guest_readable(screen, WORLD_NORTH + sizeof(float))) return;
    marker.x = read_float(screen + WORLD_EAST);
    marker.north = read_float(screen + WORLD_NORTH);
    marker.layer = (unsigned)c->x[0];
    if (marker.layer <= 2 && isfinite(marker.x) && isfinite(marker.north)) marker.screen = screen;
}

static int over_player(uint64_t screen, float x, float north) {
    unsigned layer;
    memcpy(&layer, (void *)(uintptr_t)(screen + MAP_LAYER), sizeof layer);
    if (screen != marker.screen || layer != marker.layer) return 0;
    float zoom = read_float(screen + MAP_ZOOM);
    if (!(zoom > 0) || !isfinite(zoom)) return 0;
    // The map canvas scales three layout units per world metre by the current
    // zoom (main+2159640). B_Bounding_00 on PaMapIconPlayer_00 is 14 by 14.
    float unit = 3.0f * zoom;
    return fabsf(x - marker.x) * unit <= 7.0f && fabsf(north - marker.north) * unit <= 7.0f;
}

// AppMap's own update thread, before x0 is repurposed. The common epilogue may
// hold a pane-field address in x19, so remember the actual screen at entry.
void f_7003adfc90(Cpu *c) { tick_screen = c->x[0]; }

void f_7003adfca0(Cpu *c) {
    uint64_t screen = tick_screen;
    tick_screen = 0;
    if (!screen || !mem_guest_readable(screen, WORLD_NORTH + sizeof(float))) return;
    int enabled = cfg_bool("TOTK_MAP_CURSOR_COORDINATES");
    if (!enabled && !last.custom) return;
    uint64_t layout = read64(screen + LAYOUT), now = plat_now_ms();
    if (last.screen != screen || last.layout != layout) {
        memset(&last, 0, sizeof last);
        last.screen = screen; last.layout = layout;
    }
    if (!layout || *(uint8_t *)(uintptr_t)(screen + SCREEN_STATE) != 2) {
        // Some map instances keep their panes between opens. Keep a pending
        // restoration if the setting changes while that pane is hidden.
        last.eligible = 0; last.sampled = 0; return;
    }
    if (!last.sampled || now - last.sampled >= 80) {
        last.sampled = now;
        last.eligible = menu_ui_open("AppMenuBG_00") && menu_ui_open("AppMenuOverlay_00") &&
                        menu_ui_world_map_layout(layout);
    }
    float x = read_float(screen + WORLD_EAST), y = read_float(screen + WORLD_NORTH);
    if (!enabled || !last.eligible || !isfinite(x) || !isfinite(y) || fabsf(x) > 5000.1f || fabsf(y) > 4000.1f ||
        over_player(screen, x, y)) {
        if (last.custom && show_coordinates(c, layout, 0, 0, 0)) last.custom = 0;
        return;
    }
    int east = (int)x, north = (int)y;
    // The game can redraw the pane on a layer switch while parked on one point.
    if (!last.custom || last.east != east || last.north != north || now - last.presented >= 500) {
        if (show_coordinates(c, layout, 1, east, north)) {
            last.east = east; last.north = north; last.custom = 1; last.presented = now;
        }
    }
}

__attribute__((constructor)) static void register_map_coordinates(void) {
    if (rt_game_version != 143) return;
    rt_register_host(RT_PATCH_PAGE + 0xcb0, f_7003adfcb0);
    rt_register_host(RT_PATCH_PAGE + 0xc90, f_7003adfc90);
    rt_register_host(RT_PATCH_PAGE + 0xca0, f_7003adfca0);
}
#endif
