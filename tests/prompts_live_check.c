// The side file parser and the glyph remap of live button prompts (runtime/prompts_live_file.c), without the game.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prompts_live_file.h"
#include "prompts_switch.h"
#include "sha256.h"

static int failures;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint8_t *p; size_t n, cap; } Buf;
static void put(Buf *b, const void *d, size_t n) {
    if (b->n + n > b->cap) b->p = realloc(b->p, b->cap = (b->n + n) * 2);
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void put32(Buf *b, uint32_t v) {
    uint8_t x[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    put(b, x, 4);
}

// One texture's records; size bytes per variant, variant k filled with byte (k + seed)
typedef struct { const char *name; uint32_t w, h, fmt, size; int seed; int bad_hash; } Tex;
static void texture(Buf *body, const Tex *t) {
    put32(body, (uint32_t)strlen(t->name));
    put(body, t->name, strlen(t->name));
    put32(body, t->w), put32(body, t->h), put32(body, t->fmt), put32(body, t->size);
    uint8_t *v0 = malloc(t->size), digest[32];
    memset(v0, t->seed, t->size);
    sha256(v0, t->size, digest);
    if (t->bad_hash) digest[0] ^= 1;
    put(body, digest, 32);
    for (int k = 0; k < PL_VARIANTS; k++) {
        memset(v0, t->seed + k, t->size);
        put(body, v0, t->size);
    }
    free(v0);
}

// header + body hash + body: the file as the tool writes it, then the pieces the test breaks
static Buf file_of(const char *game, uint32_t version, const Buf *body) {
    Buf f = {0};
    put(&f, "TKPL", 4), put32(&f, version), put32(&f, (uint32_t)strlen(game)), put(&f, game, strlen(game));
    uint8_t digest[32];
    sha256(body->p, body->n, digest);
    put(&f, digest, 32), put(&f, body->p, body->n);
    return f;
}

static int parse(const Buf *f, PromptsLiveFile *out, char *err) {
    return prompts_live_parse(f->p, f->n, "v143", out, err, 160);
}

static Buf body_of(uint32_t variants, uint32_t count, const Tex *t, int ntex) {
    Buf b = {0};
    put32(&b, variants), put32(&b, count);
    for (int i = 0; i < ntex; i++) texture(&b, &t[i]);
    return b;
}

// One variant's diamond: flags, then the four letters
static void diamond(Buf *b, uint32_t flags, uint16_t a, uint16_t bb, uint16_t x, uint16_t y) {
    const uint16_t l[4] = {a, bb, x, y};
    uint8_t raw[8];
    for (int i = 0; i < 4; i++) raw[2 * i] = (uint8_t)l[i], raw[2 * i + 1] = (uint8_t)(l[i] >> 8);
    put32(b, flags), put(b, raw, sizeof raw);
}
// All PL_VARIANTS of them: variant k has the Xbox shape when k is 2 or 4, as the tool writes them, and letters like the
// styles' (variant 3 the PlayStation shapes)
static void diamonds(Buf *b) {
    static const uint16_t shapes[4] = {0x25CB, 0x00D7, 0x25B3, 0x25A1};
    for (int k = 0; k < PL_VARIANTS; k++) {
        uint32_t flags = k == 2 || k == 4 ? PL_DIAMOND_XBOX : 0;
        if (k == 3) diamond(b, flags, shapes[0], shapes[1], shapes[2], shapes[3]);
        else diamond(b, flags, 'A' + (k == 1), 'B' - (k == 1), 'X' + (k == 1), 'Y' - (k == 1));
    }
}

static void reject(const char *what, Buf f, const char *want) {
    PromptsLiveFile pf;
    char err[160] = "";
    int ok = parse(&f, &pf, err);
    CHECK(!ok, "%s: parsed", what);
    CHECK(ok || strstr(err, want), "%s: reason \"%s\" lacks \"%s\"", what, err, want);
    free(f.p);
}

// `prompts_live_check <file> <game>`: parse a file the Python writer made (tools/prompts_live.py pack, tests/
// prompts_live_check.py) and print what the parser read, one line per fact, for the test to compare with what it packed
static int dump(const char *path, const char *game) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return printf("fail cannot open %s\n", path), 1;
    Buf f = {0};
    uint8_t chunk[65536];
    for (size_t got; (got = fread(chunk, 1, sizeof chunk, fp)) > 0;) put(&f, chunk, got);
    fclose(fp);
    static PromptsLiveFile pf;
    char err[160] = "";
    if (!prompts_live_parse(f.p, f.n, game, &pf, err, sizeof err)) return printf("fail %s\n", err), 1;
    printf("file version %u count %u diamond %d\n", pf.version, pf.count, pf.has_diamond);
    for (uint32_t i = 0; i < pf.count; i++) {
        const PromptsLiveTexture *t = &pf.tex[i];
        printf("texture %u %s %u %u %u %u ", i, t->name, t->width, t->height, t->format, t->size);
        for (int b = 0; b < 32; b++) printf("%02x", t->sha256[b]);
        for (int v = 0; v < PL_VARIANTS; v++) {
            uint8_t digest[32];
            sha256(t->data[v], t->size, digest);
            printf(" %02x%02x%02x%02x", digest[0], digest[1], digest[2], digest[3]);
        }
        printf("\n");
    }
    for (int v = 0; pf.has_diamond && v < PL_VARIANTS; v++)
        printf("diamond %d %u %04x %04x %04x %04x\n", v, pf.diamond[v].flags, pf.diamond[v].letter[0], pf.diamond[v].letter[1],
               pf.diamond[v].letter[2], pf.diamond[v].letter[3]);
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) return dump(argv[1], argc > 2 ? argv[2] : "v143");
    const Tex two[] = {{"Nt_KeyTexA_00", 108, 108, 0x201, 64, 10, 0}, {"Nt_KeyTexL_00", 108, 108, 0x201, 32, 40, 0}};
    Buf body = body_of(PL_VARIANTS, 2, two, 2), f = file_of("v143", 1, &body);
    PromptsLiveFile pf;
    char err[160] = "";
    CHECK(parse(&f, &pf, err), "good file rejected: %s", err);
    CHECK(pf.count == 2 && !strcmp(pf.tex[1].name, "Nt_KeyTexL_00") && pf.tex[1].size == 32 && pf.tex[0].width == 108 &&
              pf.tex[0].format == 0x201, "fields");
    CHECK(pf.tex[0].data[3][0] == 13 && pf.tex[0].data[5][63] == 15 && pf.tex[1].data[0][0] == 40 && pf.tex[1].data[5][31] == 45,
          "image bytes");
    CHECK(pf.version == 1 && !pf.has_diamond, "a version 1 file has no diamond: the glyphs and images still switch");
    // every prefix of the file is a short file: none parses and none reads past the end (run under ASan to see that)
    for (size_t n = 0; n < f.n; n++) {
        char e[160];
        CHECK(!prompts_live_parse(f.p, n, "v143", &pf, e, sizeof e), "prefix of %zu bytes parsed", n);
    }
    CHECK(!prompts_live_parse(f.p, f.n, "v110", &pf, err, sizeof err) && strstr(err, "game version"), "another game: %s", err);
    free(f.p);

    // the body hash covers the images: one flipped byte is a refusal
    f = file_of("v143", 1, &body);
    f.p[f.n - 5] ^= 0xff;
    reject("flipped image byte", f, "SHA-256 of the body");
    reject("magic", (f = file_of("v143", 1, &body), f.p[0] = 'X', f), "magic");
    reject("version", file_of("v143", 3, &body), "format version");
    reject("version 0", file_of("v143", 0, &body), "format version");
    reject("version 2 without its diamond", file_of("v143", 2, &body), "diamond 0: the file ends early");
    reject("another game", file_of("v121", 1, &body), "game version");
    reject("empty game string", file_of("", 1, &body), "game version string");

    // lengths inside a body whose hash is right: the parser's own limits
    Buf b = body_of(5, 2, two, 2);
    reject("5 variants", file_of("v143", 1, &b), "variants");
    free(b.p);
    b = body_of(PL_VARIANTS, 0, NULL, 0);
    reject("0 textures", file_of("v143", 1, &b), "textures");
    free(b.p);
    b = body_of(PL_VARIANTS, PL_MAX_TEXTURES + 1, two, 2);
    reject("too many textures", file_of("v143", 1, &b), "textures");
    free(b.p);
    b = body_of(PL_VARIANTS, 3, two, 2);   // announces 3, holds 2
    reject("a texture missing", file_of("v143", 1, &b), "name out of range");
    free(b.p);
    const Tex big = {"big", 108, 108, 0x201, PL_MAX_BYTES + 1, 1, 0}, zero = {"zero", 0, 108, 0x201, 16, 1, 0},
              nosize = {"nosize", 108, 108, 0x201, 0, 1, 0}, wrong = {"wrong", 108, 108, 0x201, 16, 1, 1};
    const Tex *bad[] = {&big, &zero, &nosize, &wrong};
    const char *why[] = {"size out of range", "size out of range", "size out of range", "does not match its SHA-256"};
    for (int i = 0; i < 4; i++) {
        b = body_of(PL_VARIANTS, 1, bad[i], 1);
        reject(bad[i]->name, file_of("v143", 1, &b), why[i]);
        free(b.p);
    }
    b = body_of(PL_VARIANTS, 2, two, 2);
    put(&b, "x", 1);
    reject("trailing byte", file_of("v143", 1, &b), "after the last texture");
    free(b.p);
    // a name longer than the file, a size longer than the file
    b = (Buf){0};
    put32(&b, PL_VARIANTS), put32(&b, 1), put32(&b, 0xfffffff0u);
    reject("name length", file_of("v143", 1, &b), "name out of range");
    free(b.p);
    b = (Buf){0};
    put32(&b, PL_VARIANTS), put32(&b, 1), put32(&b, 1), put(&b, "a", 1);
    put32(&b, 4), put32(&b, 4), put32(&b, 0x201), put32(&b, 1000);
    reject("size past the end", file_of("v143", 1, &b), "ends early");
    free(b.p);
    free(body.p);

    // version 2: the diamond's data follows the textures, one record per variant
    b = body_of(PL_VARIANTS, 2, two, 2);
    diamonds(&b);
    f = file_of("v143", 2, &b);
    CHECK(parse(&f, &pf, err), "good version 2 file rejected: %s", err);
    CHECK(pf.version == 2 && pf.has_diamond && pf.count == 2 && pf.tex[1].data[5][31] == 45, "version 2 keeps the textures");
    CHECK(pf.diamond[0].flags == 0 && pf.diamond[0].letter[0] == 'A' && pf.diamond[0].letter[3] == 'Y', "variant 0 is the game's own");
    CHECK(pf.diamond[1].flags == 0 && pf.diamond[1].letter[0] == 'B' && pf.diamond[1].letter[1] == 'A' &&
              pf.diamond[1].letter[2] == 'Y' && pf.diamond[1].letter[3] == 'X', "xbox swaps the letters");
    CHECK(pf.diamond[2].flags == PL_DIAMOND_XBOX && pf.diamond[2].letter[0] == 'A', "xbox-label: the Xbox shape");
    CHECK(pf.diamond[3].flags == 0 && pf.diamond[3].letter[0] == 0x25CB && pf.diamond[3].letter[1] == 0xD7 &&
              pf.diamond[3].letter[2] == 0x25B3 && pf.diamond[3].letter[3] == 0x25A1, "playstation: the shapes");
    CHECK(pf.diamond[4].flags == PL_DIAMOND_XBOX && pf.diamond[5].flags == 0, "playstation-xbox has the shape, pc has not");
    for (size_t n = 0; n < f.n; n++) {   // as above: every prefix is refused
        char e[160];
        CHECK(!prompts_live_parse(f.p, n, "v143", &pf, e, sizeof e), "version 2 prefix of %zu bytes parsed", n);
    }
    free(f.p);
    put(&b, "x", 1);
    reject("data after the diamond", file_of("v143", 2, &b), "after the last diamond");
    free(b.p);
    // a diamond whose own values are out of range, under a body hash that is right
    const struct { const char *what; uint32_t flags; uint16_t a; const char *why; } odd[] = {
        {"an unknown flag", 2, 'A', "flags"}, {"a letter of 0", 0, 0, "letter 0 is U+0000"},
        {"a lone high surrogate", 0, 0xD83D, "letter 0 is U+D83D"}, {"a lone low surrogate", 0, 0xDFFF, "letter 0 is U+DFFF"}};
    for (int i = 0; i < 4; i++) {
        b = body_of(PL_VARIANTS, 2, two, 2);
        diamond(&b, odd[i].flags, odd[i].a, 'B', 'X', 'Y');
        for (int k = 1; k < PL_VARIANTS; k++) diamond(&b, 0, 'A', 'B', 'X', 'Y');
        reject(odd[i].what, file_of("v143", 2, &b), odd[i].why);
        free(b.p);
    }

    // the glyph remap: the button font's U+E040..E068 go to the variant's block, nothing else moves
    CHECK(prompts_live_remap(0xE040, 0) == 0xF000 && prompts_live_remap(0xE068, 0) == 0xF028, "variant 0");
    CHECK(prompts_live_remap(0xE041, 1) == 0xF041 && prompts_live_remap(0xE040, 5) == 0xF140, "variants 1 and 5");
    CHECK(prompts_live_remap(0xE03F, 3) == 0xE03F && prompts_live_remap(0xE069, 3) == 0xE069 &&
              prompts_live_remap('A', 3) == 'A' && prompts_live_remap(0xF000, 3) == 0xF000, "outside the range");
    CHECK(prompts_live_remap(0xE040, -1) == 0xE040, "off");
    // style (nintendo 0, xbox 1, playstation 2, pc 3) and layout to variant
    CHECK(prompts_live_variant(0, 1) == 0 && prompts_live_variant(0, 0) == 0, "nintendo");
    CHECK(prompts_live_variant(1, 1) == 1 && prompts_live_variant(1, 0) == 2, "xbox");
    CHECK(prompts_live_variant(2, 1) == 3 && prompts_live_variant(2, 0) == 4, "playstation");
    CHECK(prompts_live_variant(3, 1) == 5 && prompts_live_variant(3, 0) == 5 && prompts_live_variant(4, 0) == -1, "pc, other");
    // the setting to variant (prompts_live_poll): a fixed style pins its variant by the pad layout in effect, whatever input
    // is in use (the second argument); auto follows that input; nintendo pins 0, the game's own
    for (int active = 0; active <= 3; active++) {
        CHECK(prompts_live_variant_for(1, active, 1) == 1 && prompts_live_variant_for(1, active, 0) == 2, "xbox pinned");
        CHECK(prompts_live_variant_for(2, active, 1) == 3 && prompts_live_variant_for(2, active, 0) == 4, "playstation pinned");
        CHECK(prompts_live_variant_for(3, active, 1) == 5 && prompts_live_variant_for(3, active, 0) == 5, "pc pinned");
        CHECK(prompts_live_variant_for(0, active, 1) == 0 && prompts_live_variant_for(0, active, 0) == 0, "nintendo");
        CHECK(prompts_live_variant_for(4, active, 1) == prompts_live_variant(active, 1) &&
                  prompts_live_variant_for(4, active, 0) == prompts_live_variant(active, 0), "auto follows the input");
    }
    CHECK(prompts_live_variant_for(4, 9, 0) == -1 && prompts_live_variant_for(7, 1, 0) == -1, "unknown values");
    CHECK(prompts_live_variant_by_name("xbox-label") == 2 && prompts_live_variant_by_name("PlayStation-Xbox") == 4 &&
              prompts_live_variant_by_name("pc") == 5 && prompts_live_variant_by_name("xbox-labe") == -1 &&
              prompts_live_variant_by_name("") == -1 && prompts_live_variant_by_name(NULL) == -1 &&
              prompts_live_variant_by_name("xbox\rlabel") == -1, "names");
    CHECK(!strcmp(prompts_live_variant_name(3), "playstation") && !strcmp(prompts_live_variant_name(6), "off"), "name of");

    // the path prompts = auto runs: the start-time style (input_prompts_initial), then the inputs used move the style
    // (prompts_switch.h, as input.c feeds it) and prompts_live_poll turns the style and the pad layout in effect into a
    // variant (prompts_live_variant)
    {
        const uint64_t ms = 1000000ull, t = 10000 * ms;
        PromptsSwitch s;
        PromptsPad idle = {0}, press = {.buttons = 1u << PAD_SOUTH};
        uint8_t keys[KEY_COUNT] = {0};
        prompts_switch_init(&s, PROMPTS_NINTENDO);
        prompts_switch_set(&s, PROMPTS_PLAYSTATION);   // a DualSense at start
        CHECK(prompts_live_variant(s.style, 1) == 3 && prompts_live_variant(s.style, 0) == 4, "start-time playstation");
        prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &idle, t);   // the first reports only take the held state
        prompts_switch_keys(&s, keys, t);
        keys[KEY_E] = 1;
        CHECK(prompts_switch_keys(&s, keys, t + 16 * ms) == 1 && prompts_live_variant(s.style, 1) == 5, "a key: pc");
        keys[KEY_E] = 0;
        prompts_switch_keys(&s, keys, t + 32 * ms);
        // the pad again inside the dwell waits for it, then applies by itself
        CHECK(prompts_switch_pad(&s, PROMPTS_PLAYSTATION, &press, t + 48 * ms) == 0 &&
                  prompts_live_variant(s.style, 1) == 5, "a change inside the dwell");
        CHECK(prompts_switch_tick(&s, t + 16 * ms + PSW_DWELL_NS) == 1 && prompts_live_variant(s.style, 1) == 3 &&
                  prompts_live_variant(s.style, 0) == 4, "the dwell ends: playstation again, by the layout in effect");
        // a mouse that moves 40 counts in the window calls for pc once the dwell is over, 39 do not
        uint64_t u = t + 2000 * ms;
        CHECK(prompts_switch_mouse(&s, 39, u) == 0 && s.style == PROMPTS_PLAYSTATION, "39 counts");
        CHECK(prompts_switch_mouse(&s, 1, u + 10 * ms) == 1 && prompts_live_variant(s.style, 0) == 5, "40 counts: pc");
        // another pad, an Xbox one: its press shows the Xbox prompts
        prompts_switch_pad(&s, PROMPTS_XBOX, &idle, u + 20 * ms);
        CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &press, u + 700 * ms) == 1 && prompts_live_variant(s.style, 1) == 1 &&
                  prompts_live_variant(s.style, 0) == 2, "an xbox pad press");
        // the settings menu open blocks nothing (input.c blocks the switch for a text entry only): a key counts, with the
        // dwell as ever; a text entry open: nothing counts
        keys[KEY_E] = 1;
        CHECK(prompts_switch_keys(&s, keys, u + 2000 * ms) == 1 && s.style == PROMPTS_PC, "a key under the menu");
        prompts_switch_pad(&s, PROMPTS_XBOX, &idle, u + 2100 * ms);
        prompts_switch_block(&s, 1);
        CHECK(prompts_switch_pad(&s, PROMPTS_XBOX, &press, u + 4000 * ms) == 0 && s.style == PROMPTS_PC,
              "a press under a text entry");
    }

    printf("prompts_live: %s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
