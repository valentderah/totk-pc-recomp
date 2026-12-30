// The optional 1.4.3 travel overlays. All offsets refer to decompressed files. Check the complete
// event or all affected layout members before making a change. Nothing grows in the resource heap.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

#include "fs.h"
#include "sha256.h"
#include "travel.h"

static void hex32(const uint8_t d[32], char out[65]) {
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static uint16_t travel_u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

static uint32_t travel_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return v;
}

// BFLAN offsets are relative to the enclosing section, entry, tag or curve. The digest in travel_layout
// covers the offset tables and key counts. Scale Hermite tangents inversely to time (units per frame).
static void travel_retime(uint8_t *anim, uint16_t frames) {
    uint8_t *pai = anim + 20 + travel_u32(anim + 24);
    uint16_t duration = travel_u16(pai + 8), end = travel_u16(anim + 44) + frames;
    memcpy(anim + 46, &end, 2);   // pat1 tag end
    memcpy(pai + 8, &frames, 2);
    uint8_t *table = pai + travel_u32(pai + 16);
    for (unsigned i = 0; i < travel_u16(pai + 14); i++) {
        uint8_t *entry = pai + travel_u32(table + 4 * i);
        for (unsigned j = 0; j < entry[28]; j++) {
            uint8_t *tag = entry + travel_u32(entry + 32 + 4 * j);
            for (unsigned k = 0; k < tag[4]; k++) {
                uint8_t *curve = tag + travel_u32(tag + 8 + 4 * k);
                uint8_t *key = curve + travel_u32(curve + 8);
                int hermite = curve[2] == 2;
                for (unsigned q = 0; q < travel_u16(curve + 4); q++) {
                    float time;
                    memcpy(&time, key, 4);
                    time = time * frames / duration;
                    memcpy(key, &time, 4);
                    if (hermite) {
                        float slope;
                        memcpy(&slope, key + 8, 4);
                        slope = slope * duration / frames;
                        memcpy(key + 8, &slope, 4);
                    }
                    key += hermite ? 12 : 8;
                }
            }
        }
    }
}

static int travel_layout(uint8_t *raw, size_t n) {
    static const char *const parts[] = {"", "Bar", "Guide", "Logo", "Status", "Tips", "TipsNext"};
    enum { COUNT = 1 + 2 * (sizeof parts / sizeof parts[0]) };
    uint8_t *member[COUNT];
    size_t size[COUNT];
    Sha256 hash;
    sha256_init(&hash);
    for (unsigned i = 0; i < COUNT; i++) {
        char name[64] = "blyt/LoadingFade_00.bflyt";
        if (i) snprintf(name, sizeof name, "anim/LoadingFade_00_%s%s.bflan", parts[(i - 1) / 2], i % 2 ? "In" : "Out");
        size_t at;
        if (!romfs_sarc_member(raw, n, name, &at, &size[i])) return 0;
        member[i] = raw + at;
        for (unsigned j = 0; j < i; j++)
            if (member[i] < member[j] + size[j] && member[j] < member[i] + size[i]) return 0;
        uint32_t len = (uint32_t)size[i];   // SARC members have 32-bit offsets
        sha256_update(&hash, &len, sizeof len);
        sha256_update(&hash, member[i], size[i]);
    }
    // SHA-256 over each little-endian length and its bytes, in the order above. Accept the original and
    // tools/ultrawide_layout.py apply at 3440x1440. Check all members before writing any of them.
    uint8_t digest[32];
    char hex[65];
    sha256_final(&hash, digest);
    hex32(digest, hex);
    if (strcmp(hex, "0f7e0ae7c1544c1138a952df6ac12acc0e53b386d5bf4c39cbe0fd2817e2ee8a") &&
        strcmp(hex, "1d50905c1096f81681c78b4fae4ac48674eaec7c6389f8483b2cadd5536306d6")) return 0;

    // The controller waits for the panel exits. Keep them running at zero scale because the tracks animate
    // visibility. BFLYT pane offsets for N_BarInOut, P_Bar, N_Logo, N_Tips and N_Status, respectively.
    static const unsigned panels[] = {0x2c4c, 0x3268, 0x32f8, 0x3f3c, 0x53b0};
    for (unsigned i = 0; i < sizeof panels / sizeof panels[0]; i++) memset(member[0] + panels[i] + 68, 0, 8);
    // P_BG_00: its untextured material multiplies the four vertex colors, so give it a white tint.
    static const uint8_t colors[16] = {6, 17, 23, 255, 6, 17, 23, 255, 17, 69, 63, 255, 17, 69, 63, 255};
    memcpy(member[0] + 0x2bc4 + 84, colors, sizeof colors);
    memset(member[0] + 0x664, 255, 3);
    for (unsigned i = 1; i < COUNT; i++) travel_retime(member[i], i <= 2 ? 5 : 1);
    return 1;
}

// WarpIn has separate paths for the player's state at departure. Retime the waits and camera
// moves together, including MoveToTargetPosCameraAsToPose, and scale the matching model fade.
// The event stores frame counts as integers and FadeFrame as a float.
static void warp_in(uint8_t *data) {
    static const uint16_t frames[] = {
        9560, 22792, 26456, 31752, 7600, 8176, 20632, 23216, 28480, 32176,
        7736, 22928, 28192, 31888, 17184, 17320, 22432, 28056, 34216, 16056,   // EventWait
        11440, 12680, 31088, 14376, 15672, 33680, 24296, 27232, 25888, 29848   // MoveTime
    };
    for (size_t i = 0; i < sizeof frames / sizeof frames[0]; i++) {
        uint32_t shorter = (travel_u32(data + frames[i]) + 9) / 10;
        memcpy(data + frames[i], &shorter, 4);
    }
    static const uint16_t fades[] = {8288, 8424, 23328, 28592, 32288};
    float fade = 12.0f;
    for (size_t i = 0; i < sizeof fades / sizeof fades[0]; i++) memcpy(data + fades[i], &fade, 4);
}

static void warp_out(uint8_t *data) {
    uint32_t first = 7, second = 3, third = 5;
    float fade = 6.0f;
    memcpy(data + 2584, &first, 4);   // EventWait 70, 30 and 50 frames
    memcpy(data + 2312, &second, 4);
    memcpy(data + 2720, &third, 4);
    memcpy(data + 3992, &fade, 4);
}

static void shrine_enter(uint8_t *data) {
    uint32_t pause = 3;
    uint16_t reserve = 0;
    memcpy(data + 0x810, &pause, 4);       // EventWait in parallel with the portal walk
    memcpy(data + 0x372, &reserve, 2);     // SoundRequestDucking directly to ReserveBancChange, before the shared fade
}

static void shrine_arrive(uint8_t *data) {
    // The 185-frame walk moves the player. Shortening its wait leaves them at the door. After
    // PlayerWait, jump over the paired skip region to SoundReleaseDucking, then take the game's
    // skipped branch. It positions the player relative to Dm_Locator and calls WarpOnGround.
    uint16_t release = 60, skipped = 44;
    memcpy(data + 0x5fa, &release, 2);   // index 20, Event7 next
    memcpy(data + 0xc3a, &skipped, 2);   // index 60, Event12 next
    uint32_t immediate = 0x80000001;
    memcpy(data + 0x4610, &immediate, 4);   // EventEventFadeIn.IsNoPlayAnime
}

typedef struct {
    const char *path, *digest;
    void (*edit)(uint8_t *data);
} TravelEvent;

static const TravelEvent events[] = {
    {"Event/EventFlow/DmF_SY_WarpIn.110.bfevfl.zs",
     "4ca98f19aca2f6701fdeccba26d97ee9a7337547ae19fe3b704b29726793ca63", warp_in},
    {"Event/EventFlow/DmF_SY_WarpOut.bfevfl.zs",
     "bcd05dc225c12b8c55c77d47911127a4cbe1b2aa0a96876e85f440cb646ce0a6", warp_out},
    {"Event/EventFlow/DmF_SY_SmallDungeon2Go.bfevfl.zs",
     "e96ebf745e2dc7f849f219ff8a2208262e2e3b8886cf714bdde8ad06d070ef43", shrine_enter},
    {"Event/EventFlow/DmF_SY_SmallDungeon3Arrive.101.bfevfl.zs",
     "89a004af0c75880d42b4c31da15f771c24c307f54a917e1ad63aaf6850ab6d1b", shrine_arrive},
};

const char *travel_path(unsigned index) {
    if (!index) return "UI/LayoutArchive/Common.Product.140.Nin_NX_NVN.blarc.zs";
    return index <= sizeof events / sizeof events[0] ? events[index - 1].path : NULL;
}

static int travel_edit(unsigned index, uint8_t *raw, size_t n) {
    if (!index) return travel_layout(raw, n);
    const TravelEvent *event = &events[index - 1];
    uint8_t digest[32];
    char hex[65];
    sha256(raw, n, digest);
    hex32(digest, hex);
    if (strcmp(hex, event->digest)) return 0;
    event->edit(raw);
    return 1;
}

void *travel_build(unsigned index, const void *in, size_t n, size_t *out_n) {
    const void *dict;
    size_t dict_n, rn;
    if (!travel_path(index) || !romfs_zsdic("zs.zsdic", &dict, &dict_n) ||
        ZSTD_getDictID_fromFrame(in, n) != ZSTD_getDictID_fromDict(dict, dict_n)) return NULL;
    uint8_t *raw = romfs_zs_unpack(in, n, 64u << 20, &rn);
    if (!raw) return NULL;
    void *out = NULL;
    if (travel_edit(index, raw, rn)) {
        ZSTD_CCtx *ctx = ZSTD_createCCtx();
        size_t cap = ZSTD_compressBound(rn);
        if (ctx && (out = malloc(cap))) {
            size_t size = ZSTD_compress_usingDict(ctx, out, cap, raw, rn, dict, dict_n, 5);
            if (ZSTD_isError(size)) {
                free(out);
                out = NULL;
            } else *out_n = size;
        }
        ZSTD_freeCCtx(ctx);
    }
    free(raw);
    return out;
}
