// --probe-cfg: totk.ini parsing, the environment override and a missing file (cfg.c). Needs no game files.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "platform/platform.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { fails++; fprintf(stderr, "FAIL cfg: %s\n", what); } } while (0)
#define EQ(a, b) ((a) && !strcmp((a), (b)))

int probe_cfg(void) {
    char path[1024];
    if (!plat_exe_path(path, sizeof path)) return 1;
    char *cut = plat_last_sep(path);
    if (!cut) return 1;
    strcpy(cut + 1, "cfg-probe.ini");
    static const char ini[] =
        "\xEF\xBB\xBF# comment\r\n"
        "; another comment\r\n"
        "[frame rate]\r\n"
        "  fps60 = 0  \r\n"
        "Realtime=0\r\n"
        "[Display]\r\n"
        "GPU_name = \"My GPU 1\"\r\n"
        "TOTK_Locale = de-DE\r\n"
        "lang =\r\n"
        "trace = a\r\n"
        "trace = b\r\n"
        "no_such_setting = 1\r\n"
        "no equals sign\r\n"
        "last = no newline at the end";
    // Inherited overrides win over the fixture, even for keys it deliberately leaves unset.
    plat_setenv("TOTK_REALTIME", NULL);
    plat_setenv("TOTK_GPU_NAME", NULL);
    plat_setenv("TOTK_LANG", NULL);
    plat_setenv("TOTK_TRACE", NULL);
    plat_setenv("TOTK_CLOTH_REALTIME", NULL);
    plat_setenv("TOTK_comment", NULL);
    plat_setenv("TOTK_NO_SUCH_SETTING", NULL);
    plat_setenv("TOTK_LOCALE", NULL);
    plat_setenv("TOTK_FPS60", NULL);
    CHECK(plat_file_write(path, ini, sizeof ini - 1), "write the probe ini");
    CHECK(cfg_load(path) == 1, "load the probe ini");
    CHECK(EQ(cfg_get("TOTK_FPS60"), "0"), "value read, whitespace trimmed, lower-case key");
    CHECK(EQ(cfg_get("TOTK_REALTIME"), "0"), "key without spaces, mixed case");
    CHECK(EQ(cfg_get("TOTK_GPU_NAME"), "My GPU 1"), "quoted value, section ignored");
    CHECK(EQ(cfg_get("TOTK_LOCALE"), "de-DE"), "TOTK_ prefix accepted in the file");
    CHECK(cfg_get("TOTK_LANG") == NULL, "empty value is unset");
    CHECK(EQ(cfg_get("TOTK_TRACE"), "b"), "later line wins");
    CHECK(cfg_get("TOTK_CLOTH_REALTIME") == NULL, "absent key is NULL");
    CHECK(cfg_get("TOTK_comment") == NULL, "comment is not a key");
    CHECK(EQ(cfg_get("TOTK_NO_SUCH_SETTING"), "1"), "unknown key is still readable");
    plat_setenv("TOTK_FPS60", "1");
    CHECK(EQ(cfg_get("TOTK_FPS60"), "1"), "environment overrides the file");
    plat_setenv("TOTK_FPS60", NULL);
    CHECK(EQ(cfg_get("TOTK_FPS60"), "0"), "file value returns when the variable is removed");
    plat_file_delete(path);
    CHECK(cfg_load(path) == 0, "missing file is not an error");
    CHECK(cfg_get("TOTK_FPS60") == NULL, "missing file leaves no keys");

    // cfg_set / cfg_save: only changed lines move, comments stay, a missing key goes under its section
    static const char before[] =
        "\xEF\xBB\xBF# my settings\r\n"
        "[frame rate]\r\n"
        "  FPS60 = 1\r\n"
        "; keep this\r\n"
        "\r\n"
        "[input]\r\n"
        "# Gamepad motion controls (0 = off) and vibration (0 = off).\r\n"
        "# motion = 1\r\n"
        "# rumble = 1\r\n"
        "rumble_curve = 0.6\r\n"
        "\r\n"
        "[files]\r\n"
        "romfs_mods = C:\\mods";
    static const char after[] =
        "\xEF\xBB\xBF# my settings\r\n"
        "[frame rate]\r\n"
        "  FPS60 = 0\r\n"
        "; keep this\r\n"
        "\r\n"
        "[input]\r\n"
        "# Gamepad motion controls (0 = off) and vibration (0 = off).\r\n"
        "# motion = 1\r\n"
        "motion = 0\r\n"
        "# rumble = 1\r\n"
        "rumble_curve = 0.6\r\n"
        "rumble_strength = 80\r\n"
        "\r\n"
        "[files]\r\n"
        "romfs_mods = C:\\mods\r\n"
        "\r\n"
        "[audio]\r\n"
        "volume = 40\r\n";
    plat_setenv("TOTK_MOTION", NULL);
    plat_setenv("TOTK_VOLUME", NULL);
    plat_setenv("TOTK_RUMBLE_STRENGTH", NULL);
    plat_setenv("TOTK_ROMFS_MODS", NULL);
    CHECK(plat_file_write(path, before, sizeof before - 1), "write the save ini");
    CHECK(cfg_load(path) == 1, "load the save ini");
    unsigned v0 = cfg_version();
    cfg_set("TOTK_FPS60", "0");
    cfg_set("TOTK_MOTION", "0");
    cfg_set("TOTK_RUMBLE_STRENGTH", "80");
    cfg_set("TOTK_VOLUME", "40");
    CHECK(cfg_version() == v0 + 4, "cfg_set bumps the version");
    CHECK(EQ(cfg_get("TOTK_FPS60"), "0") && EQ(cfg_get("TOTK_VOLUME"), "40"), "cfg_set values are read back at once");
    CHECK(cfg_save_to(path) == 1, "cfg_save_to writes");
    uint64_t got_n = 0;
    uint8_t *got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof after - 1 && !memcmp(got, after, got_n),
          "saved file: changed line replaced, comments kept, missing keys under their sections");
    if (got && (got_n != sizeof after - 1 || memcmp(got, after, got_n))) fprintf(stderr, "---- saved:\n%s\n----\n", got);
    free(got);
    CHECK(cfg_save_to(path) == 1, "a save with nothing changed");
    got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof after - 1 && !memcmp(got, after, got_n), "a save with nothing changed keeps the file");
    free(got);
    CHECK(cfg_load(path) == 1 && EQ(cfg_get("TOTK_FPS60"), "0") && EQ(cfg_get("TOTK_MOTION"), "0") &&
          EQ(cfg_get("TOTK_RUMBLE_STRENGTH"), "80") && EQ(cfg_get("TOTK_VOLUME"), "40") &&
          EQ(cfg_get("TOTK_ROMFS_MODS"), "C:\\mods"), "the saved file reads back");
    const char *held = cfg_get("TOTK_VOLUME");
    plat_setenv("TOTK_VOLUME", "70");
    cfg_set("TOTK_VOLUME", "90");
    CHECK(cfg_from_env("TOTK_VOLUME") && EQ(cfg_get("TOTK_VOLUME"), "70"), "environment wins over cfg_set");
    CHECK(EQ(held, "40"), "a pointer cfg_get handed out stays valid after cfg_set");
    plat_setenv("TOTK_VOLUME", NULL);
    CHECK(!cfg_from_env("TOTK_VOLUME") && EQ(cfg_get("TOTK_VOLUME"), "90"), "cfg_set value returns without the variable");
    plat_file_delete(path);
    CHECK(cfg_save_to(path) == 1, "cfg_save_to creates a missing file");
    got = plat_file_read(path, &got_n);
    CHECK(got && !strcmp((const char *)got, "[audio]\nvolume = 90\n"), "new file: the section and the key");
    free(got);

    // Defaults table: the menu's "default" marks and Reset
    const CfgMeta *m = cfg_meta("FPS60");
    CHECK(m && EQ(m->def, "1") && m->live, "meta: fps60 defaults to 1 and is live");
    m = cfg_meta("ASYNC_PREEMPT");
    CHECK(m && EQ(m->values, "0|1|2") && !m->live, "meta: async_preempt takes 0|1|2 and needs a restart");
    m = cfg_meta("HUD_WIDTH");
    CHECK(m && EQ(m->def, "full") && EQ(m->values, "full|21:9|16:9") && !m->live,
          "meta: HUD width defaults to full and changes after restart");
    m = cfg_meta("totk_vk_present");
    CHECK(m && EQ(m->key, "VK_PRESENT") && EQ(m->values, "mailbox|fifo|immediate") && m->live,
          "meta: prefix and case are accepted");
    m = cfg_meta("RUMBLE_STRENGTH");
    CHECK(m && EQ(m->def, "130") && EQ(m->values, "0..300"), "meta: rumble strength 130 in 0..300");
    m = cfg_meta("PERF_OVERLAY");
    CHECK(m && EQ(m->def, "off") && EQ(m->values, "off|fps|full") && m->live, "meta: perf_overlay is live, off by default");
    m = cfg_meta("VERT_PLUS");
    CHECK(m && EQ(m->def, "0") && m->live, "meta: vert_plus is live, off by default");
    CHECK(cfg_meta("BIND_A") == NULL && cfg_meta("FPS_COUNTER") == NULL && cfg_meta("NO_SUCH") == NULL,
          "meta: keys the menu does not show are NULL");

    // cfg_reset: the key's active lines leave totk.ini, the commented example stays
    static const char rbase[] = "[audio]\n# volume = 100\n[input]\nmotion = 0\n";
    static const char *const vol[] = {"VOLUME"};
    plat_setenv("TOTK_VOLUME", NULL);
    // The setup also reads CR-only files. A change to the first key must not replace the whole file.
    static const char cr[] = "volume = 10\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\r";
    static const char cr_saved[] = "volume = 25\r# keep\r[input]\rmotion = 1\r# rumble_strength = 50\rrumble_strength = 60\r";
    CHECK(plat_file_write(path, cr, sizeof cr - 1) && cfg_load(path), "load CR-only settings");
    CHECK(EQ(cfg_get("TOTK_VOLUME"), "10") && EQ(cfg_get("TOTK_MOTION"), "1"), "CR separates keys");
    cfg_set("TOTK_VOLUME", "25");
    cfg_set("TOTK_RUMBLE_STRENGTH", "60");
    CHECK(cfg_save_to(path), "save CR-only settings");
    got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof cr_saved - 1 && !memcmp(got, cr_saved, got_n),
          "CR-only replacement and insertion preserve other lines");
    free(got);

    static const char mixed[] = "\xEF\xBB\xBFvolume = 10\r\n[input]\nmotion = 1\rvolume = 20\n# keep\r\ntrace = b";
    static const char reset[] = "\xEF\xBB\xBF[input]\nmotion = 0\r# keep\r\ntrace = b";
    CHECK(plat_file_write(path, mixed, sizeof mixed - 1) && cfg_load(path), "load mixed line endings");
    CHECK(EQ(cfg_get("TOTK_VOLUME"), "20"), "last duplicate after CR wins");
    CHECK(cfg_reset(vol, 1) == 1, "reset duplicate keys across mixed endings");
    cfg_set("TOTK_MOTION", "0");
    CHECK(cfg_save_to(path), "save mixed line endings");
    got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof reset - 1 && !memcmp(got, reset, got_n),
          "reset keeps BOM, each line ending and unterminated last line");
    free(got);
    CHECK(cfg_load(path) && !cfg_get("TOTK_VOLUME") && EQ(cfg_get("TOTK_MOTION"), "0") &&
          EQ(cfg_get("TOTK_TRACE"), "b"), "reload after a mixed-ending reset");

    CHECK(plat_file_write(path, rbase, sizeof rbase - 1), "write the reset ini");
    CHECK(cfg_load(path) == 1, "load the reset ini");
    cfg_set("TOTK_VOLUME", "40");
    CHECK(cfg_save_to(path) == 1 && cfg_last_save_ok(), "reset: volume saved");
    got = plat_file_read(path, &got_n);
    CHECK(got && strstr((const char *)got, "\nvolume = 40\n"), "reset: the active line is in the file");
    free(got);
    unsigned v1 = cfg_version();
    CHECK(cfg_reset(vol, 1) == 1, "reset: one key reset");
    CHECK(cfg_version() > v1 && cfg_get("TOTK_VOLUME") == NULL, "reset: the value is gone in memory, the version moved");
    CHECK(cfg_reset(vol, 1) == 0, "reset: a key already reset counts 0");
    CHECK(cfg_save_to(path) == 1, "reset: save");
    got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof rbase - 1 && !memcmp(got, rbase, got_n) && strstr((const char *)got, "# volume = 100"),
          "reset: no active volume line, the commented example and the other keys stay");
    if (got && (got_n != sizeof rbase - 1 || memcmp(got, rbase, got_n))) fprintf(stderr, "---- saved:\n%s\n----\n", got);
    free(got);
    cfg_set("TOTK_VOLUME", "55");
    CHECK(cfg_reset(vol, 1) == 1 && cfg_get("TOTK_VOLUME") == NULL, "reset: a value set after a save resets too");
    cfg_set("TOTK_VOLUME", "60");
    CHECK(cfg_save_to(path) == 1 && EQ(cfg_get("TOTK_VOLUME"), "60"), "reset then set before the save: the set wins");
    got = plat_file_read(path, &got_n);
    CHECK(got && strstr((const char *)got, "\nvolume = 60\n"), "reset then set: the new line is written");
    free(got);

    // an active line with an empty value has no entry in memory; Reset still removes it from the file
    static const char rempty[] = "[audio]\n# volume = 100\nvolume =\n[input]\nmotion = 0\n";
    CHECK(plat_file_write(path, rempty, sizeof rempty - 1) && cfg_load(path) == 1 && cfg_get("TOTK_VOLUME") == NULL,
          "reset: load an ini with an empty value");
    CHECK(cfg_reset(vol, 1) == 0 && cfg_save_to(path) == 1, "reset: an empty-valued key saves");
    got = plat_file_read(path, &got_n);
    CHECK(got && got_n == sizeof rbase - 1 && !memcmp(got, rbase, got_n), "reset: the empty-valued line is gone");
    free(got);
    cfg_set("TOTK_VOLUME", "60");
    CHECK(cfg_save_to(path) == 1, "reset: volume 60 again for the environment case");

    // a key the environment sets is skipped and keeps its file line
    CHECK(cfg_load(path) == 1 && EQ(cfg_get("TOTK_VOLUME"), "60"), "reset: reload");
    plat_setenv("TOTK_VOLUME", "70");
    CHECK(cfg_reset(vol, 1) == 0, "reset: an environment-set key is skipped");
    plat_setenv("TOTK_VOLUME", NULL);
    CHECK(EQ(cfg_get("TOTK_VOLUME"), "60"), "reset: the skipped key keeps its value");
    CHECK(cfg_save_to(path) == 1, "reset: save after a skip");
    got = plat_file_read(path, &got_n);
    CHECK(got && strstr((const char *)got, "\nvolume = 60\n"), "reset: the skipped key keeps its file line");
    free(got);

    // a failed save: the call fails, cfg_last_save_ok says so, the value stays set and a later save works
    CHECK(cfg_last_save_ok() == 1, "save status: ok after a good save");
    cfg_set("TOTK_VOLUME", "20");
    char bad[1100];
    snprintf(bad, sizeof bad, "%s", path);
    strcpy(plat_last_sep(bad) + 1, "no-such-dir/cfg-probe.ini");
    CHECK(cfg_save_to(bad) == 0 && cfg_last_save_ok() == 0 && EQ(cfg_get("TOTK_VOLUME"), "20"),
          "save status: an unwritable path fails, the value stays");
    cfg_set("TOTK_VOLUME", "21");
    CHECK(plat_file_write(path, rbase, sizeof rbase - 1), "write the read-only ini");
    CHECK(plat_file_set_readonly(path, 1), "set the file read-only");
    CHECK(cfg_save_to(path) == 0 && cfg_last_save_ok() == 0 && EQ(cfg_get("TOTK_VOLUME"), "21"),
          "save status: a read-only file fails, cfg_get returns the new value");
    plat_file_set_readonly(path, 0);
    CHECK(cfg_save_to(path) == 1 && cfg_last_save_ok() == 1, "save status: the retry after the failure works");
    got = plat_file_read(path, &got_n);
    CHECK(got && strstr((const char *)got, "\nvolume = 21\n"), "save status: the retried save wrote the value");
    free(got);
    plat_file_delete(path);
    cfg_load(path);
    CHECK(rumble_motor(0, 0.6f, 1.3f) == 0 && rumble_motor(0.5f, 0.6f, 0) == 0, "rumble: zero amplitude or strength is silent");
    CHECK(rumble_motor(1, 0.6f, 3) == 65535 && rumble_motor(5, 1, 1) == 65535, "rumble: saturates at 65535");
    CHECK(rumble_motor(0.25f, 1, 1) > 16000 && rumble_motor(0.25f, 1, 1) < 16800, "rumble: curve 1, strength 100% is linear");
    CHECK(rumble_motor(0.1f, 0.6f, 1.3f) > rumble_motor(0.1f, 1, 1.3f), "rumble: curve lifts weak values");
    CHECK(rumble_motor(0.3f, 0.6f, 1.3f) > rumble_motor(0.3f, 0.6f, 1), "rumble: strength scales");
    // Keyboard and mouse bindings (input_map.c)
    uint8_t dn[KEY_COUNT] = {0};
    int32_t st[2];
    CHECK(input_map_buttons(dn) == 0, "keys: nothing held, no buttons");
    dn[KEY_MOUSE_L] = 1;
    CHECK(input_map_buttons(dn) == 1ull << B_Y, "keys: left mouse button is Y");
    dn[KEY_MOUSE_R] = dn[KEY_Z] = 1;
    CHECK(input_map_buttons(dn) == (1ull << B_Y | 1ull << B_ZL), "keys: right mouse button and Z both press ZL");
    memset(dn, 0, sizeof dn);
    dn[KEY_T] = 1;
    CHECK(input_map_buttons(dn) == 1ull << B_Y, "keys: T is Y too (the left button is A in the menus)");
    plat_setenv("TOTK_BIND_X", "key:t");
    input_map_configure();
    CHECK(input_map_buttons(dn) == 1ull << B_X, "bind: bind_X = key:t takes T from Y's defaults");
    dn[KEY_T] = 0, dn[KEY_MOUSE_L] = 1;
    CHECK(input_map_buttons(dn) == 1ull << B_Y, "bind: Y keeps the left mouse button");
    plat_setenv("TOTK_BIND_X", NULL);
    input_map_reset();
    memset(dn, 0, sizeof dn);
    dn[KEY_X] = dn[KEY_TAB] = dn[KEY_M] = dn[KEY_LCTRL] = dn[KEY_3] = 1;
    CHECK(input_map_buttons(dn) == (1ull << B_ZR | 1ull << B_PLUS | 1ull << B_MINUS | 1ull << B_STICK_L | 1ull << B_RIGHT),
          "keys: X ZR, Tab Plus, M Minus, Left Ctrl stick click, 3 D-pad right");
    memset(dn, 0, sizeof dn);
    dn[KEY_G] = 1;
    CHECK(input_map_buttons(dn) == 0 && input_map_held(dn, B_SHAKE) && !input_map_held(dn, B_A),
          "keys: G shakes and presses no button");
    memset(dn, 0, sizeof dn);
    dn[KEY_W] = 1;
    input_map_stick(dn, 0, st);
    CHECK(st[0] == 0 && st[1] == 32767, "keys: W is left stick up");
    dn[KEY_A] = 1;
    input_map_stick(dn, 0, st);
    CHECK(st[0] == -23170 && st[1] == 23170, "keys: W A is a diagonal on the unit circle");
    dn[KEY_W] = dn[KEY_A] = dn[KEY_S] = 1;
    dn[KEY_D] = 1;
    input_map_stick(dn, 0, st);
    CHECK(st[0] == 0 && st[1] == 0, "keys: opposite keys cancel");
    memset(dn, 0, sizeof dn);
    dn[KEY_LEFT] = 1;
    input_map_stick(dn, 1, st);
    CHECK(st[0] == -32767 && st[1] == 0, "keys: left arrow is right stick left");
    input_map_stick(dn, 0, st);
    CHECK(st[0] == 0 && st[1] == 0, "keys: arrows leave the left stick alone");
    input_mouse_stick(30, 0, 1.0 / 60, 1, st);
    CHECK(st[0] == 32767 * 1800 / 3000 && st[1] == 0, "mouse: 30 counts in 1/60 s is 60% right");
    input_mouse_stick(0, -10, 1.0 / 60, 1, st);
    CHECK(st[0] == 0 && st[1] > 0, "mouse: moving up is stick up");
    input_mouse_stick(30, 0, 1.0 / 30, 1, st);
    CHECK(st[0] == 32767 * 900 / 3000, "mouse: the same counts over twice the time are half the deflection");
    input_mouse_stick(15, 0, 1.0 / 60, 2, st);
    CHECK(st[0] == 32767 * 1800 / 3000, "mouse: doubling sensitivity halves the counts needed (15 counts at 2 = 30 at 1)");
    input_mouse_stick(1000, 1000, 1.0 / 60, 1, st);
    CHECK((int64_t)st[0] * st[0] + (int64_t)st[1] * st[1] <= 32768ll * 32768, "mouse: clamped to the unit circle");
    input_mouse_stick(30, 0, 1.0 / 60, 0, st);
    CHECK(st[0] == 0 && st[1] == 0, "mouse: sensitivity 0 is off");
    input_pad_stick(3000, -2000, 0.15f, st);
    CHECK(st[0] == 0 && st[1] == 0, "pad stick: an 11% drift inside a 15% dead zone reads centred");
    input_pad_stick(4000, -3000, 0, st);
    CHECK(st[0] == 4000 && st[1] == -3000, "pad stick: dead zone 0 passes the stick unchanged");
    input_pad_stick(32767, 0, 0.15f, st);
    CHECK(st[0] == 32767 && st[1] == 0, "pad stick: full deflection still reaches full");
    input_pad_stick(-32768, -32768, 0.15f, st);
    CHECK(st[0] < 0 && st[1] < 0 && st[0] >= -32767 && (int64_t)st[0] * st[0] + (int64_t)st[1] * st[1] <= 32768ll * 32768,
          "pad stick: a square gate's corner stays on the unit circle");
    input_pad_stick(0, 32767 / 2 + 1, 0.2f, st);
    CHECK(abs(st[1] - 32767 * 3 / 8) <= 3, "pad stick: half deflection past a 20% zone is (0.5 - 0.2) / 0.8 of full");
    plat_setenv("TOTK_STICK_DEADZONE", "12");
    plat_setenv("TOTK_LSTICK_DEADZONE", NULL);
    plat_setenv("TOTK_RSTICK_DEADZONE", NULL);
    CHECK(fabsf(input_pad_deadzone(0) - 0.12f) < 1e-6f && fabsf(input_pad_deadzone(1) - 0.12f) < 1e-6f,
          "pad dead zone: both sticks follow stick_deadzone while lstick/rstick are unset");
    plat_setenv("TOTK_RSTICK_DEADZONE", "20");
    CHECK(fabsf(input_pad_deadzone(0) - 0.12f) < 1e-6f && fabsf(input_pad_deadzone(1) - 0.20f) < 1e-6f,
          "pad dead zone: rstick_deadzone sets the right stick alone");
    plat_setenv("TOTK_LSTICK_DEADZONE", "80");
    CHECK(fabsf(input_pad_deadzone(0) - 0.5f) < 1e-6f, "pad dead zone: clamped to 50%");
    plat_setenv("TOTK_STICK_DEADZONE", NULL);
    plat_setenv("TOTK_LSTICK_DEADZONE", NULL);
    plat_setenv("TOTK_RSTICK_DEADZONE", NULL);
    CHECK(input_stick_percent(32767, 0) > 99.99 && input_stick_percent(32767, 0) < 100.01 &&
              input_stick_percent(0, 0) == 0 && fabs(input_stick_percent(3000, -4000) - 5000 * 100.0 / 32767) < 1e-9,
          "stick percent: an axis's end is 100%, the centre 0%, round in between");
    // Gamepad layouts (input_map.c)
    CHECK(input_pad_layout_pick("auto", 1) == PAD_LAYOUT_NINTENDO && input_pad_layout_pick(NULL, 0) == PAD_LAYOUT_XBOX,
          "pad layout: automatic is Nintendo for an east button labelled A, Xbox otherwise");
    CHECK(input_pad_layout_pick("Xbox", 1) == PAD_LAYOUT_XBOX && input_pad_layout_pick("nintendo", 0) == PAD_LAYOUT_NINTENDO,
          "pad layout: a set layout wins over the labels");
    CHECK(input_pad_layout_pick("xbox_prompts", 0) == PAD_LAYOUT_NINTENDO &&
              input_pad_layout_pick("Xbox_Prompts", 1) == PAD_LAYOUT_NINTENDO,
          "pad layout: 0.1.9's xbox_prompts keeps the Nintendo positions (only the prompts change, romfs.c overlay_init)");
    // Gamepad events behind other windows (input_map.c, input.c start)
    CHECK(input_pad_background_pick("auto", 0) && !input_pad_background_pick("auto", 1) &&
              input_pad_background_pick(NULL, 0) && !input_pad_background_pick(NULL, 1),
          "pad background: automatic is on, off when Steam started the game (its overlay takes the gamepad, #1462)");
    CHECK(input_pad_background_pick("1", 1) && !input_pad_background_pick("0", 0),
          "pad background: 1 and 0 win over the Steam check");
    // The pause the gamepad thread does itself (input_map.c, input.c pad_main)
    uint8_t down[2] = {1, 0}, kept[2] = {0};
    input_pad_pause_gate(0, down, kept, 2);
    CHECK(down[0], "pad pause: a button counts while the game is in front");
    input_pad_pause_gate(1, down, kept, 2);
    CHECK(!down[0] && !down[1], "pad pause: nothing is pressed behind another program");
    down[0] = down[1] = 1;
    input_pad_pause_gate(0, down, kept, 2);
    CHECK(!down[0] && down[1], "pad pause: a button held through its end does nothing, a new press counts");
    down[0] = 0;
    input_pad_pause_gate(0, down, kept, 2);
    down[0] = 1;
    input_pad_pause_gate(0, down, kept, 2);
    CHECK(down[0], "pad pause: a held button counts again after it was released");
    // Button prompts (input_map.c)
    int def_prompts = input_prompts_live_ok() ? PROMPTS_LIVE : PROMPTS_NINTENDO;
    CHECK(input_prompts_pick(NULL, "auto") == def_prompts && input_prompts_pick("", "xbox") == def_prompts &&
              input_prompts_pick("Xbox", "nintendo") == PROMPTS_XBOX && input_prompts_pick("nintendo", "xbox") == PROMPTS_NINTENDO,
          "prompts: live by default on 1.2.1/1.4.3, nintendo on 1.1.0, or the chosen style");
    CHECK(input_prompts_pick("PC", "nintendo") == PROMPTS_PC && input_prompts_pick("pc", "xbox_prompts") == PROMPTS_PC &&
              EQ(input_prompts_folder(PROMPTS_PC, "nintendo"), "romfs-patches-pc") &&
              EQ(input_prompts_folder(PROMPTS_PC, "xbox"), "romfs-patches-pc") &&
              EQ(input_prompts_folder(PROMPTS_PC, NULL), "romfs-patches-pc"),
          "prompts: pc shows the keyboard and mouse whatever the pad layout");
    CHECK(input_prompts_pick(NULL, "xbox_prompts") == PROMPTS_XBOX && input_prompts_pick("nintendo", "xbox_prompts") == PROMPTS_NINTENDO,
          "prompts: 0.1.9's pad_layout = xbox_prompts means Xbox while prompts is unset");
    CHECK(!input_prompts_folder(PROMPTS_NINTENDO, "nintendo") && !input_prompts_folder(PROMPTS_NINTENDO, "xbox"),
          "prompts: the game's own need no folder");
    CHECK(EQ(input_prompts_folder(PROMPTS_XBOX, "nintendo"), "romfs-patches-xbox") &&
              EQ(input_prompts_folder(PROMPTS_XBOX, "xbox_prompts"), "romfs-patches-xbox") &&
              EQ(input_prompts_folder(PROMPTS_XBOX, "xbox"), "romfs-patches-xbox-label") &&
              EQ(input_prompts_folder(PROMPTS_XBOX, "auto"), "romfs-patches-xbox-label") &&
              EQ(input_prompts_folder(PROMPTS_XBOX, NULL), "romfs-patches-xbox-label"),
          "prompts: the face buttons by position for the Nintendo layout, by label for xbox and auto");
    CHECK(input_prompts_pick("PlayStation", "nintendo") == PROMPTS_PLAYSTATION &&
              input_prompts_pick("playstation", "xbox") == PROMPTS_PLAYSTATION &&
              input_prompts_pick("ps", "auto") == PROMPTS_PLAYSTATION,
          "prompts: PlayStation, any case");
    CHECK(EQ(input_prompts_folder(PROMPTS_PLAYSTATION, "nintendo"), "romfs-patches-playstation") &&
              EQ(input_prompts_folder(PROMPTS_PLAYSTATION, "xbox_prompts"), "romfs-patches-playstation") &&
              EQ(input_prompts_folder(PROMPTS_PLAYSTATION, "xbox"), "romfs-patches-playstation-xbox") &&
              EQ(input_prompts_folder(PROMPTS_PLAYSTATION, "auto"), "romfs-patches-playstation-xbox") &&
              EQ(input_prompts_folder(PROMPTS_PLAYSTATION, NULL), "romfs-patches-playstation-xbox"),
          "prompts: the PlayStation shapes by position for the Nintendo layout, by label for xbox and auto");
    // romfs-patches-xbox shows A as B (tests/romfs_prompts_test.py checks the folders' contents). It is right exactly
    // where the layout puts A on the east button, which an Xbox pad labels B. The PlayStation folder shows A as the
    // circle there, so its name follows the same split.
    input_map_reset();
    static const char *const layouts[] = {"nintendo", "xbox", "auto", "xbox_prompts"};
    for (int i = 0; i < 4; i++) {
        int a_east = input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_EAST] = 1}, input_pad_layout_pick(layouts[i], 0)) == 1ull << B_A;
        CHECK(a_east == EQ(input_prompts_folder(PROMPTS_XBOX, layouts[i]), "romfs-patches-xbox"),
              "prompts: the folder names A as B exactly when the layout puts A on the button labelled B");
        CHECK(a_east == EQ(input_prompts_folder(PROMPTS_PLAYSTATION, layouts[i]), "romfs-patches-playstation"),
              "prompts: the PlayStation folder puts A on the circle exactly when the layout puts A on the east button");
    }
    // One folder per screen shape (cfg.c cfg_shape_size, installer/screens.py shape_size): the closest aspect ratio of
    // SHAPED within 1%, the first of equal ones; an unlisted shape from 4:3 to 32:9 its own size; 16:9, portrait and
    // shapes narrower than 4:3 none.
    unsigned sz[2] = {0, 0};
    CHECK(cfg_shape_size(5120, 2160, sz) && sz[0] == 2560 && sz[1] == 1080, "shape: 5120x2160 takes 2560x1080's folder");
    CHECK(cfg_shape_size(3440, 1440, sz) && sz[0] == 3440 && sz[1] == 1440, "shape: 3440x1440 keeps its own (0.8% off 2560x1080)");
    CHECK(cfg_shape_size(1920, 800, sz) && sz[0] == 3840 && sz[1] == 1600, "shape: 1920x800 takes 3840x1600's folder");
    CHECK(cfg_shape_size(2560, 1600, sz) && sz[0] == 1280 && sz[1] == 800 && cfg_shape_size(3000, 2000, sz) &&
              sz[0] == 1920 && sz[1] == 1280 && cfg_shape_size(5120, 1440, sz) && sz[0] == 3840 && sz[1] == 1080 &&
              cfg_shape_size(7680, 2160, sz) && sz[0] == 3840 && sz[1] == 1080,
          "shape: 16:10, 3:2 and 32:9 take their first size");
    CHECK(cfg_shape_size(1024, 768, sz) && sz[0] == 1440 && sz[1] == 1080 && cfg_shape_size(2048, 1536, sz) &&
              sz[0] == 1440 && sz[1] == 1080 && cfg_shape_size(3120, 1440, sz) && sz[0] == 2340 && sz[1] == 1080,
          "shape: 4:3 and 19.5:9 take their first size");
    CHECK(cfg_shape_size(2560, 1200, sz) && sz[0] == 2560 && sz[1] == 1200 && cfg_shape_size(2000, 1080, sz) &&
              sz[0] == 2000 && sz[1] == 1080,
          "shape: an unlisted shape between 4:3 and 32:9 keeps its own size");
    CHECK(!cfg_shape_size(1920, 1080, sz) && !cfg_shape_size(2560, 1440, sz) && !cfg_shape_size(1280, 1024, sz) &&
              !cfg_shape_size(1080, 1920, sz) && !cfg_shape_size(7680, 1440, sz),
          "shape: none for 16:9, narrower than 4:3, portrait and wider than 32:9");
    // romfs.c shaped_name: the exact size's folder (an older setup wrote every size) wins, else the shape's
    {
        char dir[1100], f[1200];
        snprintf(dir, sizeof dir, "%.*scfg-probe-shapes", (int)(cut + 1 - path), path);
        static const char *const made[] = {"romfs-patches-2560x1080", "romfs-patches-xbox-5120x2160"};
        for (int i = 0; i < 2; i++) {
            snprintf(f, sizeof f, "%s/%s", dir, made[i]);
            plat_file_mkdir_p(f);
            snprintf(f, sizeof f, "%s/%s/manifest.tsv", dir, made[i]);
            plat_file_write(f, "#\n", 2);
        }
        snprintf(f, sizeof f, "%s/romfs-index.bin", dir);
        plat_setenv("TOTK_ROMFS_PATCHES", NULL);
        plat_setenv("TOTK_ROMFS_INDEX", f);
        plat_setenv("TOTK_HUD_WIDTH", NULL);
        static const char *const capped[] = {"romfs-patches-2560x1080-hud16x9",
                                             "romfs-patches-xbox-2560x1080-hud16x9",
                                             "romfs-patches-3840x1080-hud21x9"};
        for (size_t i = 0; i < sizeof capped / sizeof *capped; i++) {
            snprintf(f, sizeof f, "%s/%s/manifest.tsv", dir, capped[i]);
            plat_file_delete(f);
        }
        cfg_set("TOTK_HUD_WIDTH", "full");
        CHECK(romfs_shaped_ready(2560, 1080) && romfs_shaped_ready(5120, 2160) && !romfs_shaped_ready(3440, 1440),
              "shape: 5120x2160 finds 2560x1080's layout folder, 3440x1440 does not");
        CHECK(romfs_shaped_prompts_ready("romfs-patches-xbox", 5120, 2160) &&
                  !romfs_shaped_prompts_ready("romfs-patches-xbox", 2560, 1080) &&
                  !romfs_shaped_prompts_ready("romfs-patches-pc", 5120, 2160),
              "shape: an older install's exact-size prompts folder serves that size only");
        cfg_set("TOTK_HUD_WIDTH", "16:9");
        CHECK(romfs_shaped_ready(5120, 2160) && romfs_folders_missing(5120, 2160, NULL) == ROMFS_NEED_LAYOUT,
              "HUD: a full layout allows wide output but does not hide a missing selected cap");
        for (size_t i = 0; i < sizeof capped / sizeof *capped; i++) {
            snprintf(f, sizeof f, "%s/%s", dir, capped[i]);
            plat_file_mkdir_p(f);
            snprintf(f, sizeof f, "%s/%s/manifest.tsv", dir, capped[i]);
            plat_file_write(f, "#\n", 2);
        }
        CHECK(romfs_folders_missing(5120, 2160, "romfs-patches-xbox") == ROMFS_NEED_PROMPTS &&
                  romfs_folders_missing(5120, 2160, "romfs-patches-pc") ==
                      (ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS),
              "HUD: canonical capped layouts serve aliases, including Xbox; missing PC prompts still need preparation");
        cfg_set("TOTK_HUD_WIDTH", "21:9");
        CHECK(romfs_folders_missing(5120, 2160, NULL) && !romfs_folders_missing(5120, 1440, NULL),
              "HUD: a different cap needs a different folder; 5120x1440 uses the 3840x1080 shape");
        cfg_set("TOTK_HUD_WIDTH", "full");
        CHECK(!romfs_shaped_ready(5120, 1440), "HUD: switching to full does not reuse a capped-only layout");
        cfg_set("TOTK_HUD_WIDTH", "21:9");
        CHECK(!romfs_folders_missing(1920, 1080, NULL), "HUD: 16:9 output ignores a wider cap");
        // The 16:9 prompts' folder is needed at every shape (an older setup or a failed step left it out); at 16:9
        // nothing shaped is
        CHECK(romfs_folders_missing(1920, 1080, "romfs-patches-playstation") == ROMFS_NEED_PROMPTS &&
                  romfs_folders_missing(2560, 1440, "romfs-patches-playstation") == ROMFS_NEED_PROMPTS,
              "folders: missing 16:9 prompts are asked for at 16:9, without a shaped folder");
        snprintf(f, sizeof f, "%s/romfs-patches-playstation", dir);
        plat_file_mkdir_p(f);
        snprintf(f, sizeof f, "%s/romfs-patches-playstation/manifest.tsv", dir);
        plat_file_write(f, "#\n", 2);
        CHECK(!romfs_folders_missing(1920, 1080, "romfs-patches-playstation") &&
                  (romfs_folders_missing(5120, 2160, "romfs-patches-playstation") &
                   (ROMFS_NEED_PROMPTS | ROMFS_NEED_SHAPED_PROMPTS)) == ROMFS_NEED_SHAPED_PROMPTS,
              "folders: present 16:9 prompts leave only the shaped folder to make");
        plat_file_delete(f);
        plat_setenv("TOTK_ROMFS_PATCHES", "0");
        CHECK(!romfs_folders_missing(5120, 2160, NULL) && !romfs_folders_missing(1920, 1080, "romfs-patches-pc"),
              "HUD: explicit overlay overrides do not request generated layouts or prompts");
        plat_setenv("TOTK_ROMFS_PATCHES", NULL);
        // Without build-cache/rebuild.txt (a source build) nothing starts: the menu's notes keep "run the setup
        // again" and the start spawns nothing (romfs.c overlay_init)
        CHECK(!romfs_folders_can_prepare() && !romfs_folders_prepare(5120, 2160, "romfs-patches-pc"),
              "folders: no setup's tools, no generator");
        cfg_set("TOTK_HUD_WIDTH", "full");
        for (size_t i = 0; i < sizeof capped / sizeof *capped; i++) {
            snprintf(f, sizeof f, "%s/%s/manifest.tsv", dir, capped[i]);
            plat_file_delete(f);
        }
        plat_setenv("TOTK_ROMFS_INDEX", NULL);
    }
    uint8_t pd[PAD_COUNT] = {0};
    pd[PAD_SOUTH] = pd[PAD_NORTH] = 1;
    CHECK(input_map_pad_buttons(pd, PAD_LAYOUT_NINTENDO) == (1ull << B_B | 1ull << B_X) &&
          input_map_pad_buttons(pd, PAD_LAYOUT_XBOX) == (1ull << B_A | 1ull << B_Y),
          "pad layout: south and north are B and X by position, A and Y on Xbox");
    pd[PAD_SOUTH] = pd[PAD_NORTH] = 0;
    pd[PAD_START] = pd[PAD_ZR] = 1;
    CHECK(input_map_pad_buttons(pd, PAD_LAYOUT_XBOX) == (1ull << B_PLUS | 1ull << B_ZR), "pad layout: Xbox keeps the other buttons");
    CHECK(input_map_bind("A", "pad:west") && input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_WEST] = 1}, PAD_LAYOUT_XBOX) ==
                                                 (1ull << B_A | 1ull << B_X),
          "pad layout: a bind line adds its physical button in every layout");
    CHECK(input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_SOUTH] = 1}, PAD_LAYOUT_XBOX) == 0,
          "pad layout: a bind line replaces the layout's own button");
    input_map_reset();
    CHECK(input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_RPADDLE1] = 1}, PAD_LAYOUT_XBOX) == 0,
          "pad layout: a back paddle is unbound by default");
    CHECK(input_map_bind("ZL", "pad:default, pad:rpaddle1") &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_RPADDLE1] = 1}, PAD_LAYOUT_NINTENDO) == 1ull << B_ZL &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_ZL] = 1}, PAD_LAYOUT_NINTENDO) == 1ull << B_ZL,
          "bind: pad:rpaddle1 adds a back paddle, pad:default keeps the trigger");
    input_map_reset();
    CHECK(input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD] = 1}, PAD_LAYOUT_NINTENDO) == 0 &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD] = 1}, PAD_LAYOUT_XBOX) == 0,
          "pad layout: the touchpad click is unbound by default");
    CHECK(input_map_bind("MINUS", "pad:default, pad:touchpad") &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD] = 1}, PAD_LAYOUT_XBOX) == 1ull << B_MINUS &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_BACK] = 1}, PAD_LAYOUT_XBOX) == 1ull << B_MINUS,
          "bind: pad:touchpad adds the touchpad click, pad:default keeps the button");
    input_map_reset();
    CHECK(input_map_bind("MINUS", "pad:default, pad:touchpad_left") &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD_LEFT] = 1}, PAD_LAYOUT_XBOX) == 1ull << B_MINUS &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD_RIGHT] = 1}, PAD_LAYOUT_XBOX) == 0 &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_TOUCHPAD] = 1}, PAD_LAYOUT_XBOX) == 0,
          "bind: pad:touchpad_left binds the left half of the click only");
    input_map_reset();
    // Bind lines for stick directions and default parts; the remapping rows' edits (input_map.c)
    memset(dn, 0, sizeof dn);
    dn[KEY_I] = 1;
    CHECK(input_map_bind("LSTICK_UP", "key:i, pad:south") == 1, "bind: a stick direction takes keys, skips pad entries");
    input_map_stick(dn, 0, st);
    CHECK(st[1] == 32767, "bind: I moves forward after bind_LSTICK_UP = key:i");
    dn[KEY_I] = 0, dn[KEY_W] = 1;
    input_map_stick(dn, 0, st);
    CHECK(st[1] == 0, "bind: W no longer moves forward");
    CHECK(input_map_bind("A", "key:default, pad:north") == 1, "bind: key:default with a pad entry");
    memset(dn, 0, sizeof dn);
    dn[KEY_E] = 1;
    CHECK(input_map_buttons(dn) == 1ull << B_A &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_NORTH] = 1}, PAD_LAYOUT_XBOX) == (1ull << B_A | 1ull << B_Y),
          "bind: key:default keeps E, pad:north adds the top button in every layout");
    CHECK(input_map_bind("B", "key:j, pad:default") == 1 &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_EAST] = 1}, PAD_LAYOUT_XBOX) == 1ull << B_B &&
              input_map_pad_buttons((uint8_t[PAD_COUNT]){[PAD_SOUTH] = 1}, PAD_LAYOUT_NINTENDO) == 1ull << B_B,
          "bind: pad:default keeps each layout's own button");
    input_map_reset();
    InputMap mp = input_map;
    char line[256];
    input_map_line(&mp, B_ZR, line, sizeof line);
    CHECK(!line[0], "edit: an action at its defaults needs no line");
    CHECK(input_map_set_key(&mp, B_A, 0, KEY_F) == B_ZR, "edit: F taken from ZR");
    input_map_line(&mp, B_A, line, sizeof line);
    CHECK(!strcmp(line, "key:f, pad:default"), "edit: A's line is key:f, pad:default");
    input_map_line(&mp, B_ZR, line, sizeof line);
    CHECK(!strcmp(line, "key:x, pad:default"), "edit: ZR keeps X");
    CHECK(input_map_set_key(&mp, B_ZL, 1, KEY_NONE) == -1, "edit: clearing a key takes from no one");
    uint8_t ks[8];
    CHECK(input_map_keys_of(&mp, B_ZL, ks, 8) == 1 && ks[0] == KEY_MOUSE_R, "edit: ZL keeps its first key only");
    mp = input_map;
    CHECK(input_map_set_pad(&mp, B_X, PAD_LAYOUT_XBOX, PAD_SOUTH) == B_A, "edit: south swaps X with A (Xbox layout)");
    uint8_t ps[8];
    CHECK(input_map_pads_of(&mp, B_A, PAD_LAYOUT_XBOX, ps, 8) == 1 && ps[0] == PAD_WEST, "edit: A takes X's west button");
    CHECK(input_map_pads_of(&mp, B_A, PAD_LAYOUT_NINTENDO, ps, 8) == 1 && ps[0] == PAD_WEST &&
              input_map_pads_of(&mp, B_B, PAD_LAYOUT_NINTENDO, ps, 8) == 1 && ps[0] == PAD_EAST,
          "edit: the face buttons are pinned in every layout after a gamepad edit");
    input_map_line(&mp, B_X, line, sizeof line);
    CHECK(!strcmp(line, "key:default, pad:south"), "edit: X's line is key:default, pad:south");
    input_map_set_pad(&mp, B_X, PAD_LAYOUT_XBOX, PAD_WEST);   // and back
    input_map_line(&mp, B_A, line, sizeof line);
    CHECK(!line[0] && input_map_pads_of(&mp, B_A, PAD_LAYOUT_NINTENDO, ps, 8) == 1 && ps[0] == PAD_EAST,
          "edit: swapping back restores every layout's defaults");
    mp = input_map;
    input_map_set_key(&mp, B_SL_UP, 0, KEY_NONE);
    input_map_line(&mp, B_SL_UP, line, sizeof line);
    CHECK(!strcmp(line, "none"), "edit: a stick direction without keys is none");
    mp = input_map;
    CHECK(input_map_set_key(&mp, B_Y, 0, KEY_MOUSE_L) == -1 &&
              input_map_keys_of(&mp, B_Y, ks, 8) == 2 && ks[0] == KEY_MOUSE_L && ks[1] == KEY_T,
          "edit: choosing the current first key keeps its alternate");
    input_map_bind("A", "key:u, key:e, pad:default");
    input_map_bind("B", "key:u, key:lshift, pad:default");
    input_map_bind("X", "key:u, key:space, pad:default");
    mp = input_map;
    CHECK(input_map_set_key(&mp, B_Y, 0, KEY_U) == B_X, "edit: a shared key reports the last action that lost it");
    input_map = mp;
    memset(dn, 0, sizeof dn); dn[KEY_U] = 1;
    CHECK(input_map_buttons(dn) == 1ull << B_Y, "edit: moving a shared key takes it from every previous action");
    CHECK(input_map_keys_of(&mp, B_A, ks, 8) == 1 && ks[0] == KEY_E &&
              input_map_keys_of(&mp, B_B, ks, 8) == 1 && ks[0] == KEY_LSHIFT &&
              input_map_keys_of(&mp, B_X, ks, 8) == 1 && ks[0] == KEY_SPACE,
          "edit: previous actions keep their other keys");
    // Compact user lines must survive the menu's spaced formatting and an unrelated action edit.
    static const char crowded[] =
        "key:a,key:b,key:c,key:d,key:e,key:f,key:g,key:h,key:i,key:j,key:k,key:l,key:m,"
        "key:n,key:o,key:p,key:q,key:r,key:s,key:t,key:u,key:v,key:w,key:x,key:y,key:z,"
        "key:space,key:tab,key:lshift,key:lctrl,key:up,key:down,key:left,key:right,key:enter,pad:default";
    char full_line[INPUT_BINDING_TEXT_MAX];
    uint8_t before_keys[INPUT_BINDING_MAX], after_keys[INPUT_BINDING_MAX];
    uint8_t before_pads[PAD_LAYOUT_COUNT][INPUT_PAD_BINDING_MAX];
    int before_npads[PAD_LAYOUT_COUNT];
    input_map_reset();
    CHECK(strlen(crowded) == 251 && input_map_bind("A", crowded), "edit: compact 251-byte line is valid");
    mp = input_map;
    CHECK(input_map_keys_of(&mp, B_A, before_keys, INPUT_BINDING_MAX) == 35, "edit: compact line keeps 35 keys");
    for (int l = 0; l < PAD_LAYOUT_COUNT; l++)
        before_npads[l] = input_map_pads_of(&mp, B_A, l, before_pads[l], INPUT_PAD_BINDING_MAX);
    input_map_set_key(&mp, B_B, 0, KEY_F2);
    input_map_line(&mp, B_A, full_line, sizeof full_line);
    CHECK(strlen(full_line) == 286 && strstr(full_line, "key:right, key:enter, pad:default"),
          "edit: unrelated edit formats the complete 286-byte line");
    input_map_reset();
    CHECK(input_map_bind("A", full_line), "edit: full formatted line reparses");
    int after_nkeys = input_map_keys_of(&input_map, B_A, after_keys, INPUT_BINDING_MAX);
    CHECK(after_nkeys == 35 && !memcmp(before_keys, after_keys, 35), "edit: roundtrip preserves every key");
    for (int l = 0; l < PAD_LAYOUT_COUNT; l++) {
        uint8_t after_pads[INPUT_PAD_BINDING_MAX];
        int after_npads = input_map_pads_of(&input_map, B_A, l, after_pads, INPUT_PAD_BINDING_MAX);
        CHECK(after_npads == before_npads[l] && !memcmp(before_pads[l], after_pads, (size_t)after_npads),
              "edit: roundtrip preserves each gamepad layout");
    }
    struct { unsigned char before; char text[8]; unsigned char after; } small = {0xa5, {'Q'}, 0x5a};
    input_map_line(&input_map, B_A, NULL, 0);
    input_map_line(&input_map, B_A, small.text, 0);
    CHECK(small.text[0] == 'Q' && small.before == 0xa5 && small.after == 0x5a, "edit: zero-size output is untouched");
    input_map_line(&input_map, B_A, small.text, sizeof small.text);
    CHECK(small.before == 0xa5 && small.after == 0x5a && small.text[sizeof small.text - 1] == 0 &&
              !strncmp(small.text, full_line, sizeof small.text - 1), "edit: small output is a terminated prefix");
    cfg_load("cfg-probe-missing.ini");
    for (int a = 0; a < ACTION_COUNT; a++) {
        char var[40];
        snprintf(var, sizeof var, "TOTK_BIND_%s", input_action_name(a));
        plat_setenv(var, NULL);
    }
    size_t all_keys_len = 0;
    for (int k = KEY_A; k < KEY_COUNT; k++)
        all_keys_len += (size_t)snprintf(full_line + all_keys_len, sizeof full_line - all_keys_len,
                                       "%skey:%s", all_keys_len ? "," : "", input_key_name(k));
    snprintf(full_line + all_keys_len, sizeof full_line - all_keys_len, ",pad:default");
    cfg_set("TOTK_BIND_A", full_line);
    input_map_configure();
    int all_keys_count = input_map_keys_of(&input_map, B_A, after_keys, INPUT_BINDING_MAX);
    CHECK(KEY_COUNT - KEY_A == 98 && all_keys_count == 98, "bind: all 98 explicit keys fit before unlined defaults");
    int all_keys_kept = all_keys_count == KEY_COUNT - KEY_A;
    for (int i = 0; i < all_keys_count; i++) all_keys_kept &= after_keys[i] == KEY_A + i;
    CHECK(all_keys_kept, "bind: default actions do not displace explicit keys");
    for (int l = 0; l < PAD_LAYOUT_COUNT; l++) {
        uint8_t pads[INPUT_PAD_BINDING_MAX];
        int np = input_map_pads_of(&input_map, B_A, l, pads, INPUT_PAD_BINDING_MAX);
        CHECK(np == before_npads[l] && !memcmp(pads, before_pads[l], (size_t)np),
              "bind: full explicit key list retains each default gamepad layout");
    }
    input_map_reset();
    // defaults live in the CfgMeta table: cfg_value and the typed accessors fall back to it
    cfg_load("cfg-probe-missing.ini");
    plat_setenv("TOTK_FPS60", NULL);
    plat_setenv("TOTK_MOUSE_SENS", NULL);
    plat_setenv("TOTK_FREE_CORES", NULL);
    CHECK(cfg_bool("TOTK_FPS60") == 1, "default: unset FPS60 is on");
    plat_setenv("TOTK_VK_PRESENT", NULL);
    plat_setenv("TOTK_SPLIT_DRAWS", NULL);
    const char *present = !strcmp(cfg_device_profile(), "deck") ? "fifo" : "mailbox";
    CHECK(EQ(cfg_value("TOTK_VK_PRESENT"), present), "default: present mode follows the device profile");
    CHECK(cfg_int("TOTK_SPLIT_DRAWS") == 64, "default: split_draws is 64");
    plat_setenv("TOTK_MOUSE_SENS", "2.5");
    CHECK(cfg_double("TOTK_MOUSE_SENS") == 2.5, "double: the environment value");
    plat_setenv("TOTK_MOUSE_SENS", "fast");
    CHECK(cfg_double("TOTK_MOUSE_SENS") == 1.0, "double: a value that does not parse gives the default");
    plat_setenv("TOTK_MOUSE_SENS", NULL);
    static const struct { const char *text; unsigned w, h; } size_cases[] = {
        {"640x360", 640, 360}, {"1365x767", 1365, 767}, {"7680x4320", 7680, 4320},
        {"639x360", 0, 0}, {"1280x359", 0, 0}, {"7681x4320", 0, 0}, {"7680x4321", 0, 0},
        {"800x450px", 0, 0}, {"1280x720x2", 0, 0}, {"4294968576x720", 0, 0},
        {"1280x4294968016", 0, 0}, {"999999999999999999999999999x720", 0, 0}, {"1280x", 0, 0}
    };
    for (int window = 0; window <= 1; window++) {
        const char *key = window ? "TOTK_WINDOW_SIZE" : "TOTK_OUTPUT_RES";
        for (size_t i = 0; i < sizeof size_cases / sizeof *size_cases; i++) {
            unsigned dims[2] = {0};
            int valid = size_cases[i].w && (window || (size_cases[i].w >= 1280 && size_cases[i].h >= 720));
            plat_setenv(key, size_cases[i].text);
            CHECK(cfg_display_size(key, dims) == valid && dims[0] == (valid ? size_cases[i].w : 1920) &&
                  dims[1] == (valid ? size_cases[i].h : 1080), "display size: full dimensions or default");
        }
        plat_setenv(key, NULL);
    }
    static const struct { const char *text; int want; } integer_cases[] = {
        {"2147483647", 2147483647}, {"-2147483648", -2147483647 - 1},
        {"2147483648", 0}, {"-2147483649", 0}, {"4294967296", 0},
        {"999999999999999999999999999999999999", 0}, {"-999999999999999999999999999999999999", 0},
        {"1.5", 0}, {"2x", 0}, {"+", 0}, {" 17", 17}, {"17 ", 0}, {"", 0}
    };
    for (size_t i = 0; i < sizeof integer_cases / sizeof *integer_cases; i++) {
        plat_setenv("TOTK_REPLAY_CHUNKS", integer_cases[i].text);
        CHECK(cfg_int("TOTK_REPLAY_CHUNKS") == integer_cases[i].want, "integer: syntax and representable range");
    }
    plat_setenv("TOTK_REPLAY_CHUNKS", NULL);
    static const struct { const char *text; double want; } double_cases[] = {
        {"inf", 1}, {"-inf", 1}, {"INFINITY", 1}, {"1e999", 1}, {"-1e999", 1}, {"NaN", 1},
        {"1.25e1", 12.5}, {"-2.5e-1", -.25}, {"1e-9999", 0}, {"1e100", 1e100}, {"1.5x", 1}
    };
    for (size_t i = 0; i < sizeof double_cases / sizeof *double_cases; i++) {
        plat_setenv("TOTK_COLOR_GAMMA", double_cases[i].text);
        CHECK(cfg_double("TOTK_COLOR_GAMMA") == double_cases[i].want, "double: finite values or schema default");
    }
    plat_setenv("TOTK_COLOR_GAMMA", NULL);
    cfg_set("TOTK_MOUSE_SENS", "3");
    CHECK(cfg_double("TOTK_MOUSE_SENS") == 3.0 && cfg_int("TOTK_MOUSE_SENS") == 3, "a cfg_set value beats the default");
    CHECK(cfg_bool("TOTK_FREE_CORES") == 0, "free_cores unset: off");
    plat_setenv("TOTK_FREE_CORES", "0");
    CHECK(cfg_bool("TOTK_FREE_CORES") == 0, "free_cores 0 gives the same as unset");
    plat_setenv("TOTK_FREE_CORES", "1");
    CHECK(cfg_bool("TOTK_FREE_CORES") == 1, "free_cores 1: on");
    plat_setenv("TOTK_FREE_CORES", NULL);
    // 0.1.9's pad_layout = xbox_prompts (cfg.c migrate): read as the Nintendo layout with the Xbox prompts, saved so
    plat_setenv("TOTK_PAD_LAYOUT", NULL);
    plat_setenv("TOTK_PROMPTS", NULL);
    static const char old_layout[] = "[input]\r\npad_layout = xbox_prompts\r\n";
    CHECK(plat_file_write(path, old_layout, sizeof old_layout - 1) && cfg_load(path) == 1 &&
              EQ(cfg_get("TOTK_PAD_LAYOUT"), "nintendo") && EQ(cfg_get("TOTK_PROMPTS"), "xbox"),
          "0.1.9's pad_layout = xbox_prompts reads as nintendo with prompts = xbox");
    CHECK(cfg_save_to(path) == 1, "the read pad layout and prompts save");
    uint64_t saved_n = 0;
    char *saved = (char *)plat_file_read(path, &saved_n);
    CHECK(saved && strstr(saved, "pad_layout = nintendo") && strstr(saved, "prompts = xbox") && !strstr(saved, "xbox_prompts"),
          "the next save writes the pad layout and the prompts");
    free(saved);
    static const char old_layout_own[] = "[input]\r\npad_layout = xbox_prompts\r\nprompts = nintendo\r\n";
    CHECK(plat_file_write(path, old_layout_own, sizeof old_layout_own - 1) && cfg_load(path) == 1 &&
              EQ(cfg_get("TOTK_PAD_LAYOUT"), "nintendo") && EQ(cfg_get("TOTK_PROMPTS"), "nintendo"),
          "a prompts line of the file's own wins over 0.1.9's pad_layout = xbox_prompts");
    plat_file_delete(path);
    cfg_load("cfg-probe-missing.ini");
    int listed = 0;
    for (int i = 0; cfg_meta_at(i); i++) {
        const CfgMeta *m = cfg_meta_at(i);
        if (!*m->def) continue;
        listed++;
        char name[96];
        snprintf(name, sizeof name, "TOTK_%s", m->key);
        plat_setenv(name, "");
        // cfg_get may supply a display or device-profile default (notably OUTPUT_RES on an ultrawide monitor).
        // The metadata default is used only when those leave the setting unset.
        const char *effective = cfg_get(name);
        CHECK(EQ(cfg_value(name), effective && *effective ? effective : m->def),
              "cfg_value uses the effective default, falling back to the metadata table");
        int ok = 0;
        if (!m->values) ok = 1;
        else if (strstr(m->values, "..")) {
            // strtod: ranges such as 0.2..0.9 have fractional ends
            double lo = strtod(m->values, NULL), hi = strtod(strstr(m->values, "..") + 2, NULL);
            double d = strtod(m->def, NULL);
            ok = d >= lo && d <= hi;
        } else {
            size_t dl = strlen(m->def);
            for (const char *v = m->values; *v;) {
                size_t n = strcspn(v, "|");
                ok |= n == dl && !strncmp(v, m->def, n);
                v += n + (v[n] == '|');
            }
        }
        if (!ok) fprintf(stderr, "FAIL cfg: default '%s' of %s is not one of its values '%s'\n", m->def, m->key, m->values), fails++;
    }
    CHECK(listed >= 30, "the defaults table was walked");
    // cfg_meta answers with the first row of a key: a second row would be dead, and Reset would visit the key twice
    for (int i = 0; cfg_meta_at(i); i++)
        for (int j = i + 1; cfg_meta_at(j); j++)
            if (!strcmp(cfg_meta_at(i)->key, cfg_meta_at(j)->key))
                fprintf(stderr, "FAIL cfg: %s has two rows in the defaults table\n", cfg_meta_at(i)->key), fails++;
    printf("probe-cfg: %s\n", fails ? "FAIL" : "ok");
    return fails ? 1 : 0;
}
