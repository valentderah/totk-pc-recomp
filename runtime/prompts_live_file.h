// prompts-live.bin, the side file of the live prompts folder (tools/prompts_live.py writes it; docs/controls.md, "Live
// prompts folder"): the button guide's textures in every prompt style. The file is external input, so the parser checks
// every length against the buffer and the limits below. No dependency on the runtime: tests/prompts_live_check.c
// compiles this file alone with sha256.c.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum {
    PL_VARIANTS = 6,         // nintendo, xbox, xbox-label, playstation, playstation-xbox, pc (button_icons.LIVE_STYLES)
    PL_MAX_TEXTURES = 16,    // the file has 8
    PL_MAX_NAME = 63,
    PL_MAX_BYTES = 1 << 20,  // one variant's image: the 108x108 R8 guide images are 16 KiB
    PL_GLYPH_FIRST = 0xE040, // the button font's glyphs the variants copy (U+E040..E068)
    PL_GLYPH_LAST = 0xE068,
    PL_GLYPH_BASE = 0xF000,  // variant v's copy of glyph c is at PL_GLYPH_BASE + 0x40 * v + (c - PL_GLYPH_FIRST)
};

typedef struct {
    char name[PL_MAX_NAME + 1];
    uint32_t width, height, format, size;   // size: bytes of one variant's image
    uint8_t sha256[32];                      // of variant 0, the bytes the folder's bntx holds
    const uint8_t *data[PL_VARIANTS];        // into the parsed buffer
} PromptsLiveTexture;

// The action prompt's diamond (layout DoCommand_00) of one variant: PL_DIAMOND_XBOX when it is laid out as an Xbox pad's
// (tools/make_romfs_patches.py bflyt_xbox_diamond), and the UTF-16 code unit each of the panes T_A_nn, T_B_nn, T_X_nn and
// T_Y_nn shows. Variant 0 is the game's own (A B X Y, the Switch shape).
enum { PL_DIAMOND_XBOX = 1 };
typedef struct {
    uint32_t flags;
    uint16_t letter[4];
} PromptsLiveDiamond;

typedef struct {
    uint32_t version;                  // the file's format version: 1 has no diamond, 2 has
    uint32_t count;
    PromptsLiveTexture tex[PL_MAX_TEXTURES];
    int has_diamond;
    PromptsLiveDiamond diamond[PL_VARIANTS];
} PromptsLiveFile;

// Parses data[0, n) for game version `game` ("v143"). 1 on success, with out pointing into data (keep the buffer);
// 0 with a one-line reason in err (magic, version, game, body hash, a count or size out of range, a length past the end,
// variant 0 not matching its hash, a diamond with an unknown flag or no letter, bytes left over). A version 1 file
// parses with has_diamond 0: the glyphs and the images switch, the diamond is left alone.
int prompts_live_parse(const uint8_t *data, size_t n, const char *game, PromptsLiveFile *out, char *err, size_t errn);

// The code point a glyph request is made with for style variant v (0..PL_VARIANTS-1): the button font's glyph in the
// variant's block, any other code point as it is. v < 0 (live prompts off) changes nothing.
static inline uint32_t prompts_live_remap(uint32_t code, int v) {
    return v >= 0 && code >= PL_GLYPH_FIRST && code <= PL_GLYPH_LAST
               ? PL_GLYPH_BASE + 0x40u * (uint32_t)v + (code - PL_GLYPH_FIRST) : code;
}

// The variant for a prompt style (PROMPTS_NINTENDO 0, XBOX 1, PLAYSTATION 2, PC 3, input_map.h) and the pad layout in
// effect (nonzero: the Nintendo layout, where an Xbox or PlayStation pad's face buttons are named the other way round):
// nintendo 0; xbox 1 (nintendo layout) or 2 (xbox label); playstation 3 or 4; pc 5. -1 for another style.
int prompts_live_variant(int style, int nintendo_layout);

// The variant the prompts setting calls for (PROMPTS_NINTENDO 0 .. PROMPTS_PC 3, PROMPTS_AUTO 4): prompts = auto follows
// `active`, the style the input in use calls for (input_prompts_active); nintendo pins variant 0, the game's own
// prompts; xbox, playstation and pc pin theirs, by the pad layout in effect as above. -1 for another setting.
int prompts_live_variant_for(int setting, int active, int nintendo_layout);

// The variants' names (the order of the file): nintendo, xbox, xbox-label, playstation, playstation-xbox, pc.
// prompts_live_variant_by_name: the variant of a name (any case), -1 for another string.
const char *prompts_live_variant_name(int v);
int prompts_live_variant_by_name(const char *name);
