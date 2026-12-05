// Exit to Desktop in TotK 1.4.3's own menus (TOTK_EXIT_BUTTONS, default 0): the System tab of the pause menu, above To
// Title Screen, and the bottom of the title menu.
//
// The System tab's slide list (layout Pouch_00, Pa_SlideList_00) has six buttons: Save, Load, Options, Special
// Controls, To Title Screen and Nintendo Switch 2 Edition (Pa_Button_05). The list's constructor (main+0xb4d34c) shows
// the last one only on a Switch 2 that lacks the upgrade pack: +0xf1 = !purchased (main+0xb6206c, add-on content 1)
// && running on Switch 2 (main+0xb162dc, nn::pl::IsRunningOnOunce), so the port never shows it. Pressing it opens the
// game's yes/no window with question LayoutMsg/SystemWindow_00 0017 (buttons 1009 and 1001), and yes runs an action
// whose only system call is nn::ec::ShowShopApplicationInformationForUpgrade (main+0x1fed034).
//
// The patch set "exitbtn" (recomp/patches-v143.txt) turns that button into Exit to Desktop:
//  - the constructor's two calls become constants (not purchased, on Switch 2), for this list only: the game's own
//    "is Switch 2" answer stays false everywhere else (the title and save-slot sequences ask it too);
//  - the two reads of the button's "seen" flag (GameData bool 0xa9dc3920) read true, so no "New" tag shows on it;
//  - the message lookup (main+0xb3e3c0, every call of it) gives the button's label and the window's question from the
//    port's catalog, in the game's language (ui_text);
//  - the title menu's slot of the same button (Title_00 0005) is set by the title's sequences; their query of "running
//    on Switch 2" answers yes, for the title's two modules only (host_title_ounce);
//  - an observer of nn::ec::ShowShopApplicationInformationForUpgrade asks the window to close, as the F1 menu's Quit
//    game does (gfx_window_request_close: the running save commit finishes, the settings are saved, the process ends),
//    and holds the game's thread until the process ends, so the action never opens its next window (SystemWindow_00
//    0018). It makes no game save: the question says progress since the last save is lost (over the title menu, where
//    there is none, it only asks).
// With the set off every site runs the game's code and the observer calls the game's function.
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "cpu.h"
#include "dispatch.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "platform/platform.h"
#include "ui_text.h"
#if __has_include("patches.h")
#include "patches.h"
#endif

void gfx_window_request_close(void);   // ui/menu.h (which needs the Vulkan headers): as the window's close button

static _Atomic int g_exiting;   // Exit to Desktop was confirmed: the window the action opens next says so

static int exit_set(void) {
    static int set = -2;
    if (set == -2) set = rt_patch_set("exitbtn");
    return set >= 0 && rt_patch_enabled(set);
}

// nn::Result ShowShopApplicationInformationForUpgrade(UpgradeEdition, const UserHandle &): reached only from the yes of
// the window above (the hidden button's), so with the set on it is Exit to Desktop
static void obs_upgrade_shop(Cpu *c) {
    if (!exit_set()) {
        c->x[0] = rt_original(c);
        return;
    }
    rt_log("exit buttons: Exit to Desktop confirmed in the game's menu, closing");
    atomic_store(&g_exiting, 1);
    gfx_window_request_close();
    // The window thread ends the process (gfx_window_closed: the save flush, the settings, then exit), and the game's
    // thread waits here meanwhile, so the action does not go on to open its next window. Should the close not come,
    // the call returns after 3 s and that window says the game is closing.
    for (int ms = 0; ms < 3000; ms += 10) plat_sleep_ms(10);
    rt_log("exit buttons: the game is still running 3 s after the close request");
    c->x[0] = 0;
}
HOST_OBSERVER("_ZN2nn2ec40ShowShopApplicationInformationForUpgradeENS0_14UpgradeEditionERKNS_7account10UserHandleE",
              obs_upgrade_shop);

#ifdef RT_PATCH_PAGE
#define G_MSG_LOOKUP (MOD_MAIN_BASE + 0xb3e3c0ull)   // (mgr, handle, &archive, &label) -> 0 when found
#define HOST_MSG (RT_PATCH_PAGE + 0xe10)

static uint64_t rd64(uint64_t a) {
    uint64_t v;
    memcpy(&v, (const void *)(uintptr_t)a, 8);
    return v;
}

// The texts the set replaces: (archive, label) -> catalog id
static const struct {
    const char *archive, *label;
    UiTextId id;
} replaced[] = {
    {"LayoutMsg/Pouch_00", "Pa_SlideList_00-Pa_Button_05-T_Btn_00", UI_GAME_EXIT},
    {"LayoutMsg/SystemWindow_00", "0017", UI_GAME_EXIT_CONFIRM},
    {"LayoutMsg/SystemWindow_00", "1009", UI_GAME_EXIT_YES},   // only right after 0017: other windows share it
    {"LayoutMsg/Title_00", "0005", UI_GAME_EXIT},              // the title menu's slot of the same button
    {"LayoutMsg/SystemWindow_00", "0018", UI_GAME_EXIT_CLOSING},   // what the action opens next: only after exit
    {"LayoutMsg/SystemWindow_00", "0017", UI_GAME_EXIT_CONFIRM_TITLE},   // 0017 over the title menu: nothing to lose
};
enum { N_REPLACED = sizeof replaced / sizeof *replaced };

// UTF-16 copies in guest memory, one per text and game language, made once
static struct {
    const char *src;   // the catalog string the copy was made from (a language change gives another)
    uint64_t text;
    uint32_t len;
} copies[N_REPLACED];
static PlatMutex g_lock = PLAT_MUTEX_INIT;

static uint64_t utf16(const char *s, uint32_t *len) {
    size_t n = strlen(s);
    uint16_t *out = mem_kernel_alloc((n + 1) * 2, 16);
    if (!out) return 0;
    size_t k = 0;
    for (const uint8_t *p = (const uint8_t *)s; *p;) {
        uint32_t cp = *p++;
        if (cp >= 0xc0) {
            int more = cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
            cp &= 0x3f >> more;
            for (; more && (*p & 0xc0) == 0x80; more--) cp = cp << 6 | (*p++ & 0x3f);
        }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out[k++] = (uint16_t)(0xd800 + (cp >> 10));
            out[k++] = (uint16_t)(0xdc00 + (cp & 0x3ff));
        } else {
            out[k++] = (uint16_t)cp;
        }
    }
    out[k] = 0;
    *len = (uint32_t)k;
    return (uint64_t)(uintptr_t)out;
}

static int replaced_index(uint64_t archive_ref, uint64_t label_ref) {
    if (!archive_ref || !label_ref) return -1;
    const char *archive = (const char *)(uintptr_t)rd64(archive_ref), *label = (const char *)(uintptr_t)rd64(label_ref);
    if (!archive || !label) return -1;
    // The window asks for its question (a label 00NN), then its buttons' (10NN): the yes button's label is shared
    // with other windows, so it is replaced only while the last question was the one replaced above
    static _Atomic int exit_window;
    if (!strcmp(archive, "LayoutMsg/SystemWindow_00") && label[0] == '0' && label[1] == '0')
        atomic_store(&exit_window, !strcmp(label, "0017"));
    for (int i = 0; i < N_REPLACED; i++)
        if (!strcmp(archive, replaced[i].archive) && !strcmp(label, replaced[i].label))
            return replaced[i].id == UI_GAME_EXIT_CONFIRM   ? (menu_ui_open("Title_00") ? N_REPLACED - 1 : i)
                   : replaced[i].id == UI_GAME_EXIT_YES     ? (atomic_load(&exit_window) ? i : -1)
                   : replaced[i].id == UI_GAME_EXIT_CLOSING ? (atomic_load(&g_exiting) ? i : -1)
                                                            : i;
    return -1;
}

static void host_msg(Cpu *c) {
    int i = replaced_index(c->x[2], c->x[3]);
    if (i >= 0) {
        const char *s = ui_text(replaced[i].id);
        plat_mutex_lock(&g_lock);
        if (copies[i].src != s) {
            uint32_t len = 0;
            uint64_t t = utf16(s, &len);
            if (t) copies[i].text = t, copies[i].len = len, copies[i].src = s;
        }
        uint64_t text = copies[i].text;
        uint32_t len = copies[i].len;
        plat_mutex_unlock(&g_lock);
        if (text) {   // the handle as the game's lookup fills it: the text and its length in UTF-16 units
            uint64_t handle = c->x[1];
            memcpy((void *)(uintptr_t)handle, &text, 8);
            memcpy((void *)(uintptr_t)(handle + 8), &len, 4);
            c->x[0] = 0;
            return;
        }
    }
    c->x[0] = rt_call(c, G_MSG_LOOKUP, 4, c->x[0], c->x[1], c->x[2], c->x[3]);
}

// The layout's pane texts: main+0x858e44 (msbt, label) fills x8 -> {text, UTF-16 length, attributes}. The pane's label
// names the part and the pane, so the System tab's button is known without the archive.
#define G_LABEL_LOOKUP (MOD_MAIN_BASE + 0x858e44ull)
#define HOST_PANE_MSG (RT_PATCH_PAGE + 0xe20)
static const char PANE_LABEL[] = "Pa_SlideList_00-Pa_Button_05-T_Btn_00";

static void host_pane_msg(Cpu *c) {
    uint64_t out = c->x[8];
    char label[64] = "";
    if (c->x[1]) {
        memcpy(label, (const void *)(uintptr_t)c->x[1], sizeof label - 1);
        label[strnlen(label, sizeof label - 1)] = 0;
    }
    c->x[0] = rt_call(c, G_LABEL_LOOKUP, 2, c->x[0], c->x[1]);
    if (strcmp(label, PANE_LABEL)) return;
    // the replaced text as in host_msg (index 0: the button's label)
    const char *s = ui_text(replaced[0].id);
    plat_mutex_lock(&g_lock);
    if (copies[0].src != s) {
        uint32_t len = 0;
        uint64_t t = utf16(s, &len);
        if (t) copies[0].text = t, copies[0].len = len, copies[0].src = s;
    }
    uint64_t text = copies[0].text;
    uint32_t len = copies[0].len;
    plat_mutex_unlock(&g_lock);
    if (text && out) {
        memcpy((void *)(uintptr_t)out, &text, 8);
        memcpy((void *)(uintptr_t)(out + 8), &len, 4);
    }
}

// The title menu's slot (layout Title_00) is set by the title's sequences (OpenTitle, NormalTitle), which ask the query
// node SeqQueryIsOunce (main+0xb162b4 -> main+0xb162dc). The same query is asked by the save-slot sequences
// (ConfirmationLoad, ConfirmationNewGame, SelectChannelOrAdd: a Switch 2 has save channels) and by Option, so its
// answer changes only for the nodes of the two title modules: node +0x8 -> +0x20 -> +0x8 is the name of the node's
// module.
#define G_IS_OUNCE (MOD_MAIN_BASE + 0xb162dcull)
#define HOST_TITLE_OUNCE (RT_PATCH_PAGE + 0xe30)

static int title_node(uint64_t node) {
    uint64_t a = node + 0x8;
    for (int step = 0; step < 2; step++) {
        if (!mem_guest_readable(a, 8)) return 0;
        a = rd64(a) + (step ? 0x8 : 0x20);
    }
    if (!mem_guest_readable(a, 8)) return 0;
    uint64_t name = rd64(a);
    if (!name || !mem_guest_readable(name, 24)) return 0;
    const char *n = (const char *)(uintptr_t)name;
    return !strncmp(n, "OpenTitle.", 10) || !strncmp(n, "NormalTitle.", 12);
}

static void host_title_ounce(Cpu *c) {
    if (title_node(c->x[0])) {
        c->x[0] = 1;
        return;
    }
    c->x[0] = rt_call(c, G_IS_OUNCE, 0);
}

__attribute__((constructor)) static void exit_buttons_register(void) {
    rt_register_host(HOST_MSG, host_msg);
    rt_register_host(HOST_PANE_MSG, host_pane_msg);
    rt_register_host(HOST_TITLE_OUNCE, host_title_ounce);
}
#endif
