// Parser of prompts-live.bin (prompts_live_file.h).
#include "prompts_live_file.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "sha256.h"

typedef struct { const uint8_t *p; size_t left; } Reader;

static int take(Reader *r, size_t n, const uint8_t **out) {
    if (n > r->left) return 0;
    *out = r->p;
    r->p += n, r->left -= n;
    return 1;
}

static int u32(Reader *r, uint32_t *v) {
    const uint8_t *b;
    if (!take(r, 4, &b)) return 0;
    *v = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    return 1;
}

int prompts_live_variant(int style, int nintendo_layout) {
    switch (style) {
    case 0: return 0;
    case 1: return nintendo_layout ? 1 : 2;
    case 2: return nintendo_layout ? 3 : 4;
    case 3: return 5;
    default: return -1;
    }
}

int prompts_live_variant_for(int setting, int active, int nintendo_layout) {
    if (setting == 4) return prompts_live_variant(active, nintendo_layout);
    return prompts_live_variant(setting, nintendo_layout);
}

static const char *const variant_names[PL_VARIANTS] = {"nintendo", "xbox", "xbox-label", "playstation",
                                                       "playstation-xbox", "pc"};

const char *prompts_live_variant_name(int v) { return v >= 0 && v < PL_VARIANTS ? variant_names[v] : "off"; }

int prompts_live_variant_by_name(const char *name) {
    for (int v = 0; name && v < PL_VARIANTS; v++) {
        const char *a = name, *b = variant_names[v];
        while (*a && *b && tolower((unsigned char)*a) == *b) a++, b++;
        if (!*a && !*b) return v;
    }
    return -1;
}

#define FAIL(...) do { snprintf(err, errn, __VA_ARGS__); return 0; } while (0)

int prompts_live_parse(const uint8_t *data, size_t n, const char *game, PromptsLiveFile *out, char *err, size_t errn) {
    Reader r = {data, n};
    const uint8_t *b;
    uint32_t v = 0, len = 0;
    if (!take(&r, 4, &b) || memcmp(b, "TKPL", 4)) FAIL("not a prompts-live.bin (magic)");
    if (!u32(&r, &v) || (v != 1 && v != 2)) FAIL("format version %u, not 1 or 2", v);
    uint32_t version = v;
    if (!u32(&r, &len) || len == 0 || len > 32 || !take(&r, len, &b)) FAIL("game version string out of range");
    if (len != strlen(game) || memcmp(b, game, len)) FAIL("made for game version %.*s, not %s", (int)len, (const char *)b, game);
    const uint8_t *digest;
    if (!take(&r, 32, &digest)) FAIL("the file ends early (header)");
    uint8_t got[32];
    sha256(r.p, r.left, got);
    if (memcmp(got, digest, 32)) FAIL("the SHA-256 of the body does not match the header");
    uint32_t variants, count;
    if (!u32(&r, &variants) || !u32(&r, &count)) FAIL("the file ends early (counts)");
    if (variants != PL_VARIANTS) FAIL("%u variants, not %d", variants, PL_VARIANTS);
    if (count == 0 || count > PL_MAX_TEXTURES) FAIL("%u textures, 1 to %d allowed", count, PL_MAX_TEXTURES);
    memset(out, 0, sizeof *out);
    for (uint32_t i = 0; i < count; i++) {
        PromptsLiveTexture *t = &out->tex[i];
        if (!u32(&r, &len) || len == 0 || len > PL_MAX_NAME || !take(&r, len, &b)) FAIL("texture %u: name out of range", i);
        memcpy(t->name, b, len);
        if (memchr(t->name, 0, len)) FAIL("texture %u: name holds a NUL", i);
        if (!u32(&r, &t->width) || !u32(&r, &t->height) || !u32(&r, &t->format) || !u32(&r, &t->size))
            FAIL("texture %s: the file ends early", t->name);
        if (!t->width || !t->height || t->width > 16384 || t->height > 16384 || !t->size || t->size > PL_MAX_BYTES)
            FAIL("texture %s: size out of range (%ux%u, %u bytes)", t->name, t->width, t->height, t->size);
        if (!take(&r, 32, &b)) FAIL("texture %s: the file ends early", t->name);
        memcpy(t->sha256, b, 32);
        for (int k = 0; k < PL_VARIANTS; k++)
            if (!take(&r, t->size, &t->data[k])) FAIL("texture %s: variant %d ends early", t->name, k);
        sha256(t->data[0], t->size, got);
        if (memcmp(got, t->sha256, 32)) FAIL("texture %s: variant 0 does not match its SHA-256", t->name);
    }
    if (version >= 2) {
        for (int k = 0; k < PL_VARIANTS; k++) {
            PromptsLiveDiamond *d = &out->diamond[k];
            if (!u32(&r, &d->flags) || !take(&r, 8, &b)) FAIL("diamond %d: the file ends early", k);
            if (d->flags & ~(uint32_t)PL_DIAMOND_XBOX) FAIL("diamond %d: flags %#x", k, d->flags);
            for (int i = 0; i < 4; i++) {
                d->letter[i] = (uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
                // a NUL or a lone surrogate cannot be the one character of a pane's text
                if (!d->letter[i] || (d->letter[i] >= 0xD800 && d->letter[i] < 0xE000))
                    FAIL("diamond %d: letter %d is U+%04X", k, i, d->letter[i]);
            }
        }
        out->has_diamond = 1;
    }
    if (r.left) FAIL("%zu bytes after the last %s", r.left, version >= 2 ? "diamond" : "texture");
    out->version = version;
    out->count = count;
    return 1;
}
