// Catalog of the text the host shows the player (ui_text.h). One array per catalog language, indexed by UiTextId: a new
// string gets an id in ui_text.h and an entry in every language that has one (a missing entry falls back to English).
// The software keyboard has every language; the menu has every game language except Portugal's Portuguese and
// Traditional Chinese (English, Russian, Brazilian Portuguese, Simplified Chinese, German, French, Spanish, Italian,
// Dutch, Japanese, Korean), and Vietnamese.
#include <ctype.h>
#include <stdatomic.h>
#include <string.h>

#include "cfg.h"
#include "ov.h"
#include "platform/platform.h"
#include "ui_text.h"

typedef struct { const char *lang; const char *const *text; } Row;

// The language names are the same in every row.
#define LANG_NAMES \
    [UI_MENU_LANGNAME_EN] = "English", [UI_MENU_LANGNAME_JA] = "日本語", [UI_MENU_LANGNAME_FR] = "Français", \
    [UI_MENU_LANGNAME_DE] = "Deutsch", [UI_MENU_LANGNAME_IT] = "Italiano", [UI_MENU_LANGNAME_ES] = "Español", \
    [UI_MENU_LANGNAME_NL] = "Nederlands", [UI_MENU_LANGNAME_RU] = "Русский", \
    [UI_MENU_LANGNAME_ZH_HANS] = "简体中文", [UI_MENU_LANGNAME_ZH_HANT] = "繁體中文", [UI_MENU_LANGNAME_KO] = "한국어", \
    [UI_MENU_LANGNAME_PT_BR] = "Português (Brasil)", [UI_MENU_LANGNAME_VI] = "Tiếng Việt", [UI_MENU_LANGNAME_EN_GB] = "English (UK)", \
    [UI_MENU_LANGNAME_FR_CA] = "Français (Canada)", [UI_MENU_LANGNAME_ES_419] = "Español (Latinoamérica)"

// SWKBD: TITLE, PROMPT, DEFAULT_NAME (at most 9 UTF-16 units, no '@' '%' '\'), OK, CANCEL, PAD_HINT.
#define SWKBD(title, prompt, name, ok, cancel, hint) \
    [UI_SWKBD_TITLE] = title, [UI_SWKBD_PROMPT] = prompt, [UI_SWKBD_DEFAULT_NAME] = name, [UI_SWKBD_OK] = ok, \
    [UI_SWKBD_CANCEL] = cancel, [UI_SWKBD_PAD_HINT] = hint, LANG_NAMES

// The DLSS model file and the executable, as the player sees them on this platform.
#ifdef _WIN32
#define DLSS_FILE "nvngx_dlss.dll"
#define EXE_FILE "totk.exe"
#else
#define DLSS_FILE "libnvidia-ngx-dlss.so"
#define EXE_FILE "totk"
#endif
// AMD's FSR 4 libraries (Windows only), as the setup downloads them next to the executable.
#define FFX_FILES "amd_fidelityfx_loader_vk.dll, amd_fidelityfx_upscaler_vk.dll"

#include "ui_text_hd_rumble.inc"

static const char *const text_en[UI_TEXT_COUNT] = {
#include "ui_text/en.inc"
    HD_RUMBLE_EN_TEXTS,
};

static const char *const text_ru[UI_TEXT_COUNT] = {
#include "ui_text/ru.inc"
    HD_RUMBLE_RU_TEXTS,
};

static const char *const text_pt_br[UI_TEXT_COUNT] = {
#include "ui_text/pt_br.inc"
    HD_RUMBLE_PT_BR_TEXTS,
};

// Simplified Chinese: this row covers the software keyboard and the whole menu, so the menu and the overlay read Chinese
// when the menu language is zh-Hans (ui_text.h menu_text). The rows are fixed width, so the strings stay close to the
// English length; an id without a Chinese entry falls back to English.
static const char *const text_zh_hans[UI_TEXT_COUNT] = {
#include "ui_text/zh_hans.inc"
    HD_RUMBLE_ZH_HANS_TEXTS,
};

// German
static const char *const text_de[UI_TEXT_COUNT] = {
#include "ui_text/de.inc"
    HD_RUMBLE_DE_TEXTS,
};

// French
static const char *const text_fr[UI_TEXT_COUNT] = {
#include "ui_text/fr.inc"
    HD_RUMBLE_FR_TEXTS,
};

// Spanish
static const char *const text_es[UI_TEXT_COUNT] = {
#include "ui_text/es.inc"
    HD_RUMBLE_ES_TEXTS,
};

// Italian
static const char *const text_it[UI_TEXT_COUNT] = {
#include "ui_text/it.inc"
    HD_RUMBLE_IT_TEXTS,
};

// Dutch
static const char *const text_nl[UI_TEXT_COUNT] = {
#include "ui_text/nl.inc"
    HD_RUMBLE_NL_TEXTS,
};

// Japanese
static const char *const text_ja[UI_TEXT_COUNT] = {
#include "ui_text/ja.inc"
    HD_RUMBLE_JA_TEXTS,
};

// Korean
static const char *const text_ko[UI_TEXT_COUNT] = {
#include "ui_text/ko.inc"
    HD_RUMBLE_KO_TEXTS,
};

// Vietnamese: the software keyboard and the whole menu, so the menu and the overlay read Vietnamese when the menu
// language is vi (ui_text.h menu_text). An id without a Vietnamese entry falls back to English.
static const char *const text_vi[UI_TEXT_COUNT] = {
#include "ui_text/vi.inc"
    HD_RUMBLE_VI_TEXTS,
};

// The rows with the software keyboard's texts and the game's own menus' (exit_buttons.c) only
#define SWKBD_ONLY(name, exit, confirm, confirm_title, yes, closing, ...) \
    static const char *const name[UI_TEXT_COUNT] = {SWKBD(__VA_ARGS__), [UI_GAME_EXIT] = exit, \
                                                    [UI_GAME_EXIT_CONFIRM] = confirm, \
                                                    [UI_GAME_EXIT_CONFIRM_TITLE] = confirm_title, \
                                                    [UI_GAME_EXIT_YES] = yes, [UI_GAME_EXIT_CLOSING] = closing}
SWKBD_ONLY(text_pt, "Sair para o ambiente de trabalho",
           "Sair para o ambiente de trabalho?\nO progresso desde a última gravação será perdido.",
           "Sair para o ambiente de trabalho?", "Sair", "A fechar o jogo...",
           "Inserir texto",
           "Introduz um nome", "Cavalo", "OK", "Cancelar", "Comando: A = OK, B = Cancelar");
SWKBD_ONLY(text_zh_hant, "退出至桌面", "要退出至桌面嗎？\n上次存檔之後的進度將會遺失。", "要退出至桌面嗎？", "退出",
           "正在關閉遊戲…",
           "文字輸入", "請輸入名字", "馬兒", "確定", "取消", "手把：A 確定，B 取消");
SWKBD_ONLY(text_es_419, "Salir al escritorio",
           "¿Quieres salir al escritorio?\n(Se perderán los avances que no hayas guardado).",
           "¿Quieres salir al escritorio?", "Al escritorio", "Cerrando el juego...",
           "Introducir texto", "Introduce un nombre", "Caballo", "Aceptar", "Cancelar",
           "Mando: A = Aceptar, B = Cancelar");

static const Row rows[] = {
    {"en", text_en}, {"ja", text_ja}, {"fr", text_fr}, {"de", text_de}, {"it", text_it}, {"es", text_es},
    {"es-419", text_es_419},
    {"nl", text_nl}, {"pt", text_pt}, {"ru", text_ru}, {"zh-Hans", text_zh_hans}, {"zh-Hant", text_zh_hant},
    {"ko", text_ko}, {"pt-BR", text_pt_br}, {"vi", text_vi},
};

// The region precedes extensions/private use; an optional script is not a region.
static int locale_region(const char *tag, const char *language, char region[4]) {
    size_t n = strcspn(tag, "-_.@");
    if (n != 2 || tolower((unsigned char)tag[0]) != language[0] ||
        tolower((unsigned char)tag[1]) != language[1]) return 0;
    region[0] = 0;
    for (const char *p = tag + n; *p && *p != '.' && *p != '@';) {
        p += strspn(p, "-_");
        size_t k = strcspn(p, "-_.@");
        if (k == 1) break;
        if ((k == 2 && isalpha((unsigned char)p[0]) && isalpha((unsigned char)p[1])) ||
            (k == 3 && isdigit((unsigned char)p[0]) && isdigit((unsigned char)p[1]) &&
             isdigit((unsigned char)p[2]))) {
            for (size_t i = 0; i < k; i++) region[i] = (char)tolower((unsigned char)p[i]);
            region[k] = 0;
            break;
        }
        p += k;
    }
    return 1;
}

const char *ui_text_lang(const char *code) {
    static const struct { const char *code, *lang; } map[] = {
        {"en-US", "en"}, {"en-GB", "en"}, {"fr-CA", "fr"},
        {"zh-CN", "zh-Hans"}, {"zh-TW", "zh-Hant"},
    };
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (!strcmp(code, map[i].code)) return map[i].lang;
    char region[4];
    if (locale_region(code, "pt", region)) return !strcmp(region, "br") ? "pt-BR" : "pt";
    return code;
}

// Every game language: the Mals files EUen/USen, USfr/EUfr, USes/EUes ship in both builds; USpt only from 1.4.3.
int ui_text_game_langs(int game_version, UiGameLang *out, int max) {
    static const struct { const char *code; UiTextId name; int since; } all[] = {
        {"en-US", UI_MENU_LANGNAME_EN, 0}, {"en-GB", UI_MENU_LANGNAME_EN_GB, 0}, {"ja", UI_MENU_LANGNAME_JA, 0},
        {"fr", UI_MENU_LANGNAME_FR, 0}, {"fr-CA", UI_MENU_LANGNAME_FR_CA, 0}, {"de", UI_MENU_LANGNAME_DE, 0},
        {"it", UI_MENU_LANGNAME_IT, 0}, {"es", UI_MENU_LANGNAME_ES, 0}, {"es-419", UI_MENU_LANGNAME_ES_419, 0},
        {"pt-BR", UI_MENU_LANGNAME_PT_BR, 143}, {"nl", UI_MENU_LANGNAME_NL, 0}, {"ru", UI_MENU_LANGNAME_RU, 0},
        {"zh-Hans", UI_MENU_LANGNAME_ZH_HANS, 0}, {"zh-Hant", UI_MENU_LANGNAME_ZH_HANT, 0},
        {"ko", UI_MENU_LANGNAME_KO, 0},
    };
    int n = 0;
    for (size_t i = 0; i < sizeof all / sizeof *all && n < max; i++)
        if (game_version >= all[i].since) out[n++] = (UiGameLang){all[i].code, all[i].name};
    return n;
}

static const Row *find_row(const char *lang) {
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++)
        if (!strcmp(rows[i].lang, lang)) return &rows[i];
    return NULL;
}

int ui_text_defined(const char *lang, UiTextId id) {
    const Row *r = find_row(lang);
    return (unsigned)id < UI_TEXT_COUNT && r && r->text[id] && *r->text[id];
}

const char *ui_text_in(const char *lang, UiTextId id) {
    if ((unsigned)id >= UI_TEXT_COUNT) return "";
    return ui_text_defined(lang, id) ? find_row(lang)->text[id] : rows[0].text[id];
}

const char *ui_text(UiTextId id) { return ui_text_in(ui_text_lang(ov_language()), id); }

// A language's own strings, for the font that draws them: the merged system font must cover the whole menu of the
// language, not only its name (ui/menu.cpp fonts_up).
void ui_text_visit(const char *lang, void (*visit)(void *ctx, const char *text), void *ctx) {
    const Row *r = find_row(lang);
    if (!r) return;
    for (int id = 0; id < (int)UI_TEXT_COUNT; id++)
        if (r->text[id] && *r->text[id]) visit(ctx, r->text[id]);
}

// The menu language, re-read when cfg_version changes. TOTK_MENU_LANG names a catalog language ("en", "ru", "pt-BR",
// "zh-Hans"); unset, it follows the system UI language, through the same code map the game language uses ("zh-CN" ->
// "zh-Hans"). Windows names a region with it ("ru-RU"), so a tag without menu text tries its language alone ("ru"). A
// language whose row has no menu text (only the software keyboard does) shows English, so other Windows locales keep the
// English menu.
static const char *resolve_menu_lang(void) {
    const char *v = cfg_value("TOTK_MENU_LANG");
    const char *sys = plat_ui_language();
    const char *lang = v && *v ? ui_text_lang(v) : sys && *sys ? ui_text_lang(sys) : "en";
    if (ui_text_defined(lang, UI_MENU_TITLE)) return lang;
    static char base[16];   // menu_text calls this on one thread at a time, on a cfg_version change
    size_t n = strcspn(lang, "-");
    if (n < sizeof base && lang[n]) {
        memcpy(base, lang, n), base[n] = 0;
        if (ui_text_defined(base, UI_MENU_TITLE)) return find_row(base)->lang;
    }
    // Traditional Chinese has no menu text: a Chinese reader gets the Simplified Chinese menu, not the English one.
    if (!strncmp(lang, "zh", 2)) return "zh-Hans";
    return "en";
}

const char *menu_text_lang(void) {
    static _Atomic(const char *) lang = "en";
    static _Atomic unsigned seen = ~0u;
    unsigned v = cfg_version();
    if (v != atomic_load_explicit(&seen, memory_order_relaxed)) {
        atomic_store_explicit(&lang, resolve_menu_lang(), memory_order_relaxed);
        atomic_store_explicit(&seen, v, memory_order_relaxed);
    }
    return atomic_load_explicit(&lang, memory_order_relaxed);
}

const char *menu_text(UiTextId id) { return ui_text_in(menu_text_lang(), id); }
