// Live button prompts, the images: the button guide in play and the action button (Nt_KeyTex*_00 of the Common layout
// archive's timg/__Combined.bntx) are R8 masks, not text, so the live font (ov_font.c) does not reach them. The live
// prompts' folder carries every style's drawing of them (hud_icons.bin, tools/button_icons.py live_hud_icons). When the
// graphics back end first uploads one of the game's images (vk_texture.c upload), its bytes are hashed and matched
// against the originals; from then on a watcher writes the drawing of the style in use (ov_prompt_style), of the
// button now bound to it (ov_follow_binding), over the image's storage. The back end's page write tracking sees the
// write and uploads the image again on its next use, so the prompt changes on the next frame it is drawn.
//
// A write goes only where the storage still holds the game's original or the drawing written last: memory the game
// freed and used for something else is left alone and forgotten.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fs.h"
#include "host.h"
#include "ov_hudtex.h"

int ov_prompt_style(void);               // ov_font.c
uint32_t ov_follow_binding(uint32_t code, int style);
int ov_bound_key(uint32_t code);

enum { NVN_R8 = 0x1, MAX_IMAGES = 32 };

static struct {
    int loaded;                // 1 loaded, -1 none (no live prompts or no file)
    uint32_t w, h, size, n_orig, n_styles, n_codes, n_keys;
    const uint32_t *codes;
    const uint64_t *orig_hash; // n_orig hashes, orig_code alongside
    const uint32_t *orig_code;
    const uint8_t *images;     // n_styles * n_codes images of size bytes, then n_keys keycaps (by runtime key id)
    uint8_t *key_drawn;        // n_keys: the keycap has a drawing (a label the text fonts lack leaves it blank)
} hud;

static struct {
    uint64_t addr;             // 0 once forgotten
    uint32_t code;             // the button the game's image shows
    uint32_t orig;             // its index in the originals
    int shown;                 // the image written last (style * n_codes + code index), -1 the game's own
    uint8_t *own;              // the game's bytes, to put back for its own prompts
} imgs[MAX_IMAGES];
static volatile int n_imgs;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t fnv1a64(const uint8_t *p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

// Under lock, on the watcher thread (no file I/O on the threads that upload textures): hud_icons.bin of the live
// prompts' folder that loaded (romfs.c overlay_init); left at 0 to try again while the overlay is not set up yet
static void hud_load(void) {
    const char *dir = romfs_prompts_dir(), *name = romfs_prompts();
    if (!name) return;
    if (!dir || strcmp(name, "romfs-patches-live")) { hud.loaded = -1; return; }
    char path[1100];
    snprintf(path, sizeof path, "%s/hud_icons.bin", dir);
    FILE *f = fopen(path, "rb");
    if (!f) { hud.loaded = -1; rt_log("hudtex: no %s: the button guide keeps the Switch's images", path); return; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = n > 32 ? malloc((size_t)n) : NULL;
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); hud.loaded = -1; return; }
    fclose(f);
    uint32_t h[8] = {0};   // version 1: seven words; 2: an eighth, the keycaps' count
    memcpy(h, d + 4, 7 * 4);
    uint32_t head = 32;
    if (h[0] == 2) memcpy(&h[7], d + 32, 4), head = 36;
    uint64_t need = head + 4ull * h[6] + 16ull * h[4] + ((uint64_t)h[5] * h[6] + h[7]) * h[3];
    uint64_t *hs = calloc(h[4] ? h[4] : 1, sizeof *hs);
    uint32_t *cs = calloc(h[4] ? h[4] : 1, sizeof *cs);
    if (memcmp(d, "TKHI", 4) || (h[0] != 1 && h[0] != 2) || (uint64_t)n != need || !h[3] || !h[5] || !h[6] || !hs ||
        !cs) {
        free(d), free(hs), free(cs);
        hud.loaded = -1;
        rt_log("hudtex: %s is not a hud_icons.bin this build reads", path);
        return;
    }
    hud.w = h[1], hud.h = h[2], hud.size = h[3], hud.n_orig = h[4], hud.n_styles = h[5], hud.n_codes = h[6];
    hud.n_keys = h[7];
    hud.codes = (const uint32_t *)(d + head);
    const uint8_t *o = d + head + 4ull * hud.n_codes;
    for (uint32_t i = 0; i < hud.n_orig; i++) memcpy(&hs[i], o + 16 * i, 8), memcpy(&cs[i], o + 16 * i + 8, 4);
    hud.orig_hash = hs, hud.orig_code = cs;
    hud.images = o + 16ull * hud.n_orig;
    hud.key_drawn = hud.n_keys ? calloc(hud.n_keys, 1) : NULL;
    for (uint32_t k = 0; hud.key_drawn && k < hud.n_keys; k++) {
        const uint8_t *img = hud.images + ((uint64_t)hud.n_styles * hud.n_codes + k) * hud.size;
        for (uint32_t i = 0; i < hud.size && !hud.key_drawn[k]; i++) hud.key_drawn[k] = img[i] != 0;
    }
    hud.loaded = 1;
    rt_log("hudtex: %u button images of %ux%u in %u styles (%s)", hud.n_orig, hud.w, hud.h, hud.n_styles, path);
}

void ov_hudtex_upload(uint64_t addr, uint64_t size, uint32_t format, uint32_t w, uint32_t h, int again, int mirrored) {
    if (!again) ov_controls_upload(addr);
    if (again || !mirrored || format != NVN_R8 || hud.loaded <= 0) return;   // (hudtex_watch loads it)
    if (w != hud.w || h != hud.h || size != hud.size) return;
    uint64_t hash = fnv1a64((const uint8_t *)(uintptr_t)addr, size);
    for (uint32_t i = 0; i < hud.n_orig; i++) {
        if (hud.orig_hash[i] != hash) continue;
        pthread_mutex_lock(&lock);
        int k = 0;
        while (k < n_imgs && imgs[k].addr != addr) k++;
        if (k == n_imgs && n_imgs < MAX_IMAGES) {
            uint8_t *own = malloc(size);
            if (own) {
                memcpy(own, (const void *)(uintptr_t)addr, size);
                imgs[k].addr = addr, imgs[k].code = hud.orig_code[i], imgs[k].orig = i, imgs[k].shown = -1;
                imgs[k].own = own;
                n_imgs = k + 1;
                rt_log("hudtex: the game's U+%04X image at %#llx", hud.orig_code[i], (unsigned long long)addr);
            }
        }
        pthread_mutex_unlock(&lock);
        return;
    }
}

static int code_index(uint32_t code) {
    for (uint32_t i = 0; i < hud.n_codes; i++)
        if (hud.codes[i] == code) return (int)i;
    return -1;
}

// The image a held texture should show now: its button after the bindings (the keyboard's are drawn from its keys)
// in the style in use, or -1 for the game's own (style 0 with the button where it was).
static int wanted(uint32_t code, int style) {
    if (style == 5) {   // the keycap of the key bound to the button, as the font's keyboard prompts follow the bindings
        int key = ov_bound_key(code);
        if (key > 0 && (uint32_t)key < hud.n_keys && hud.key_drawn && hud.key_drawn[key])
            return (int)(hud.n_styles * hud.n_codes) + key;
    }
    uint32_t bound = style == 5 ? code : ov_follow_binding(code, style);
    if (style == 0 && bound == code) return -1;
    int c = code_index(bound);
    if (c < 0) c = code_index(code);
    if (c < 0 || style < 0 || (uint32_t)style >= hud.n_styles) return -1;
    return style * (int)hud.n_codes + c;
}

static void *hudtex_watch(void *arg) {
    (void)arg;
    for (;;) {
        struct timespec ts = {0, 16000000};
        nanosleep(&ts, NULL);
        if (!hud.loaded) {
            pthread_mutex_lock(&lock);
            if (!hud.loaded) hud_load();
            pthread_mutex_unlock(&lock);
        }
        if (hud.loaded <= 0 || !n_imgs) continue;
        int style = ov_prompt_style();
        pthread_mutex_lock(&lock);
        for (int k = 0; k < n_imgs; k++) {
            if (!imgs[k].addr) continue;
            int want = wanted(imgs[k].code, style);
            if (want == imgs[k].shown) continue;
            uint8_t *p = (uint8_t *)(uintptr_t)imgs[k].addr;
            const uint8_t *was = imgs[k].shown >= 0 ? hud.images + (uint64_t)imgs[k].shown * hud.size : imgs[k].own;
            if (memcmp(p, was, hud.size)) {   // freed and reused, or reloaded: not ours to write any more
                rt_log("hudtex: U+%04X image at %#llx holds something else now: left alone", imgs[k].code,
                       (unsigned long long)imgs[k].addr);
                imgs[k].addr = 0;
                continue;
            }
            memcpy(p, want >= 0 ? hud.images + (uint64_t)want * hud.size : imgs[k].own, hud.size);
            imgs[k].shown = want;
        }
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}

__attribute__((constructor)) static void hudtex_start(void) {
    pthread_t t;
    if (!pthread_create(&t, NULL, hudtex_watch, NULL)) pthread_detach(t);
}
