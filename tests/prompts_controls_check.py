"""Check the Controls page loader (runtime/prompts_controls.c) against a synthetic controls.bin written by
tools/controls_page.py controls_bin, the writer make_romfs_patches.py --prompts live uses (no fontTools, no game files),
with the platform, input and guest memory functions stubbed and fake nn::ui2d panes.

What it checks: the file loads (version 4 with its texture list); the upload's match finds a picture or a shadow of
any set by the hash of its storage (a start choice's, padded) and, from the texture list, the game's other pictures and
shadows (set 0 has only the first of each), and refuses a changed storage or a wrong size; the worker publishes the set
of the device in use (Xbox, Steam Deck, Steam Controller) and the keyboard's picture, whose rings change with the
bindings; the page's lines follow the shown set on fake panes, are left alone when no set's values fit, and the tips'
panes take the keyboard's set. The Python side of the file's size rules is tests/controls_bin_test.py.

Usage: python tests/prompts_controls_check.py [--cc clang] [--sanitize]
"""
import argparse
import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'runtime'
spec = importlib.util.spec_from_file_location('controls_page', ROOT / 'tools' / 'controls_page.py')
page = importlib.util.module_from_spec(spec)
spec.loader.exec_module(page)

PIC_W, PIC_H, N_LINES, N_VALUES = 580, 340, 10, 8
BW, BH, BLOCK_H = 148, 88, 16
SETS = 5   # the game's own and Deck, Xbox, PlayStation, Steam Controller (controller_art.DEVICES order)
KEYS = 128


def fnv(b):
    h = 0xcbf29ce484222325
    for x in b:
        h = ((h ^ x) * 0x100000001b3) & 0xffffffffffffffff
    return h


def bflan(entries):
    """entries: [(pane, tag 'FLPA'|'FLVI', target, [(frame, value)])] -> pai1-only animation, header 0x20"""
    body = bytearray()
    eo_list = []
    blobs = []
    for pane, tag, target, keys in entries:
        info = bytearray(12) + b''.join(struct.pack('<f', f) + (struct.pack('<I', int(v)) if tag == 'FLVI'
                                                               else struct.pack('<f', v)) for f, v in keys)
        info[1] = target
        info[2] = 1   # stride 8
        struct.pack_into('<H', info, 4, len(keys))
        tagb = bytearray(tag.encode()) + bytes([1, 0, 0, 0]) + struct.pack('<I', 12) + info
        ent = bytearray(pane.encode().ljust(28, b'\0')) + bytes([1, 0, 0, 0]) + struct.pack('<I', 36) + tagb
        blobs.append(ent)
    sec_hdr = 0x14
    table = sec_hdr
    pos = table + 4 * len(blobs)
    offs = []
    for b in blobs:
        offs.append(pos)
        pos += len(b)
    sec = bytearray(b'pai1') + struct.pack('<I', pos) + bytes(6) + struct.pack('<H', len(blobs)) + struct.pack('<I', table)
    sec += b''.join(struct.pack('<I', o) for o in offs) + b''.join(blobs)
    hdr = bytearray(b'FLAN') + bytes(2) + struct.pack('<H', 0x20) + bytes(0x18)
    return bytes(hdr + sec)


def page_pattern(s):
    # frame 0 and 1 (two controller types); set s puts the line's x at 10*s + frame, the dot visible in odd sets
    return bflan([('L_Line_00', 'FLPA', 0, [(0, 10.0 * s), (1, 10.0 * s + 1)]),
                  ('L_Dot_00', 'FLVI', 0, [(0, s % 2), (1, s % 2)])])


def tip(s):
    return bflan([('T_%02d' % i, 'FLPA', 0, [(0, 100.0 * s + i)]) for i in range(21)])


def lines_blank():
    """lines_section's shape with nothing moving: N_LINES x (kind, four floats, N_VALUES x (count, six offsets)), then
    the label box's five floats."""
    out = b''
    for _ in range(N_LINES):
        out += struct.pack('<Bffff', 0, 0, 0, 0, 0) + b''.join(struct.pack('<B6I', 0, 0, 0, 0, 0, 0, 0)
                                                                for _ in range(N_VALUES))
    return out + struct.pack('<5f', 0, 0, 0, 0, 0)


def xbox_tip(s):
    return bflan([('T_%02d' % i, 'FLPA', 0, [(0, 1000.0 + 100.0 * s + i)]) for i in range(21)])


def controls_bin(version_sets=SETS, xbox=True):
    pic, sh = BW * BH * 16, 4096
    pats = [page_pattern(s) for s in range(version_sets)]
    assert len({len(p) for p in pats}) == 1
    sets = [(bytes([0x10 + s]) * pic, bytes([0x20 + s]) * sh, pats[s]) for s in range(version_sets)]
    boxes = [(4 * k % 560, 10, 4 * k % 560 + 12, 22) if k in (1, 20) else (0, 0, 0, 0) for k in range(KEYS)]
    keyboard = (BW, BH, BLOCK_H, bytes(PIC_W * PIC_H * 2), bytes([0x77]) * sh, boxes, (0, 0, 0, 0))
    tips = [tip(s) for s in range(version_sets + 1)]
    textures = [(page.TEX_PICTURE, fnv(bytes([0x55]) * pic)), (page.TEX_SHADOW, fnv(bytes([0x56]) * sh))]
    out = page.controls_bin(0, [(0, 1)], 0, len(pats[0]), sets, keyboard, lines_blank(), [(0, len(tips[0]))],
                            [[t] for t in tips], textures, [[xbox_tip(s)] for s in range(version_sets)] if xbox else None)
    return out, pic, sh


HARNESS = r'''
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "pad_family.h"
#include "platform/platform.h"
#include "prompts_controls.h"
const int rt_game_version = 143;
volatile int g_fnprof;
static int g_style = PROMPTS_XBOX, g_family = PAD_FAMILY_XBOX, g_layout = PAD_LAYOUT_NINTENDO;
static uint32_t g_gen = 1;
static InputMap g_map;
int input_prompts_active_style(void) { return g_style; }
int input_prompts_pad_family(void) { return g_family; }
int input_prompts_pad_layout(void) { return g_layout; }
uint32_t input_prompts_generation(void) { return __atomic_load_n(&g_gen, __ATOMIC_ACQUIRE); }
void input_map_snapshot(InputMap *m) { *m = g_map; }
int input_map_keys_of(const InputMap *m, int action, uint8_t *out, int max) {
    int n = 0;
    for (int i = 0; i < m->nkeys; i++) if (m->keys[i].action == action && n < max) out[n++] = m->keys[i].key;
    return n;
}
int mem_guest_readable(uint64_t a, uint64_t n) { (void)a; (void)n; return 1; }
void mem_thaw(uint64_t a, uint64_t n) { (void)a; (void)n; }
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
void plat_mutex_lock(PlatMutex *m) { (void)m; pthread_mutex_lock(&mx); }
void plat_mutex_unlock(PlatMutex *m) { (void)m; pthread_mutex_unlock(&mx); }
void plat_sleep_ms(uint32_t ms) { usleep(ms * 1000); }
static void *tramp(void *a) { void **p = a; ((PlatThreadFn)p[0])(p[1]); return NULL; }
int plat_thread_spawn(PlatThreadFn fn, void *arg, const char *name, size_t stack) {
    (void)name; (void)stack; static void *p[2]; p[0] = (void *)fn; p[1] = arg; pthread_t t;
    return !pthread_create(&t, NULL, tramp, p) && !pthread_detach(t);
}
uint8_t *plat_file_read(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n); if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); return NULL; }
    fclose(f); *size = (uint64_t)n; return d;
}
void rt_log(const char *fmt, ...) { va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); putchar('\n'); }
static int fails;
#define CHECK(e) do { if (!(e)) { fprintf(stderr, "Failed (line %d): %s\n", __LINE__, #e); fails++; } } while (0)
static void wait_gen(uint32_t was) { for (int i = 0; i < 100 && prompts_controls_generation() == was; i++) usleep(20000); }
// fake nn::ui2d panes: a root with children, as prompts_controls.c walks them
typedef struct { uint8_t b[0x100]; } Pane;
static void name(Pane *p, const char *n) { strncpy((char *)p->b + 0xb0, n, 24); }
static void list_empty(Pane *p) { uint64_t h = (uint64_t)(uintptr_t)(p->b + 0x20); memcpy(p->b + 0x20, &h, 8); }
static void add_child(Pane *parent, Pane *c, Pane *prev) {
    uint64_t head = (uint64_t)(uintptr_t)(parent->b + 0x20), link = (uint64_t)(uintptr_t)(c->b + 8), pp = (uint64_t)(uintptr_t)parent;
    memcpy(c->b + 0x18, &pp, 8);
    memcpy(c->b + 8, &head, 8);   // its next: the head
    if (prev) memcpy(prev->b + 8, &link, 8); else memcpy(parent->b + 0x20, &link, 8);
}
static float fx(Pane *p, int t) { float f; memcpy(&f, p->b + 0x30 + 4 * t, 4); return f; }
static void setf(Pane *p, int t, float v) { memcpy(p->b + 0x30 + 4 * t, &v, 4); }
int main(int argc, char **argv) {
    uint32_t pic = (uint32_t)atoi(argv[2]), sh = (uint32_t)atoi(argv[3]);
    CHECK(prompts_controls_load(argv[1]) == 1);
    CHECK(prompts_controls_active());
    uint8_t *st = malloc(pic + 256);
    memset(st, 0x12, pic + 256);   // set 2's picture (a start choice), padded
    CHECK(prompts_controls_match(st, pic + 256) == PC_TEX_PICTURE);
    memset(st, 0x20, sh);
    CHECK(prompts_controls_match(st, sh) == PC_TEX_SHADOW);
    st[5] ^= 1;
    CHECK(prompts_controls_match(st, sh) == 0);
    memset(st, 0x55, pic);   // version 4: another of the game's pictures (Grip, Console) by its hash
    CHECK(prompts_controls_match(st, pic) == PC_TEX_PICTURE);
    memset(st, 0x56, sh);
    CHECK(prompts_controls_match(st, sh) == PC_TEX_SHADOW);
    CHECK(prompts_controls_match(st, pic + 9000) == 0);
    // the worker publishes the Xbox set (2)
    wait_gen(1);
    uint32_t gen = 0;
    memset(st, 0, pic);
    CHECK(prompts_controls_storage(PC_TEX_PICTURE, st, pic, &gen) == 1 && st[0] == 0x12 && st[pic - 1] == 0x12);
    CHECK(gen == prompts_controls_generation());
    CHECK(prompts_controls_storage(PC_TEX_SHADOW, st, sh, &gen) == 1 && st[0] == 0x22);
    // Steam Deck
    uint32_t was = prompts_controls_generation();
    g_family = PAD_FAMILY_DECK; wait_gen(was);
    CHECK(prompts_controls_storage(PC_TEX_PICTURE, st, pic, &gen) == 1 && st[0] == 0x11);
    // Steam Controller (set 4)
    was = prompts_controls_generation(); g_family = PAD_FAMILY_STEAM; wait_gen(was);
    CHECK(prompts_controls_storage(PC_TEX_PICTURE, st, pic, &gen) == 1 && st[0] == 0x14);
    // the keyboard: key 1 (A) bound to B_A, key 20 (T) to B_Y; the rings appear in the picture
    g_map.keys[0].key = 1, g_map.keys[0].action = B_A; g_map.nkeys = 1;
    was = prompts_controls_generation(); g_style = PROMPTS_PC; wait_gen(was);
    uint8_t *k1 = malloc(pic), *k2 = malloc(pic);
    CHECK(prompts_controls_storage(PC_TEX_PICTURE, k1, pic, &gen) == 1);
    CHECK(prompts_controls_storage(PC_TEX_SHADOW, st, sh, &gen) == 1 && st[0] == 0x77);
    int nz = 0; for (uint32_t i = 0; i < pic; i++) nz += k1[i] != 0;
    CHECK(nz > 0);
    g_map.keys[1].key = 20, g_map.keys[1].action = B_Y; g_map.nkeys = 2;
    was = prompts_controls_generation(); __atomic_add_fetch(&g_gen, 1, __ATOMIC_RELEASE); wait_gen(was);
    CHECK(prompts_controls_generation() != was);
    CHECK(prompts_controls_storage(PC_TEX_PICTURE, k2, pic, &gen) == 1 && memcmp(k1, k2, pic));
    // lines: a layout whose root has L_Line_00 and L_Dot_00, showing the game's frame 1
    g_style = PROMPTS_XBOX; g_family = PAD_FAMILY_XBOX;
    was = prompts_controls_generation(); wait_gen(was);
    Pane *root = calloc(1, sizeof *root), *line = calloc(1, sizeof *line), *dot = calloc(1, sizeof *dot);
    name(root, "RootPane"); name(line, "L_Line_00"); name(dot, "L_Dot_00");
    list_empty(root); list_empty(line); list_empty(dot);
    add_child(root, line, NULL); add_child(root, dot, line);
    setf(line, 0, 1.0f); dot->b[0x58] = 0;   // set 0 frame 1
    uint8_t lyt[0x40] = {0}; uint64_t r = (uint64_t)(uintptr_t)root, nm = (uint64_t)(uintptr_t)"Pa"; memcpy(lyt + 0x18, &r, 8); memcpy(lyt + 0x30, &nm, 8);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);
    CHECK(fx(line, 0) == 21.0f);          // set 2, frame 1
    CHECK((dot->b[0x58] & 0x01) == 0);    // set 2 even: stays hidden
    was = prompts_controls_generation(); g_family = PAD_FAMILY_DECK; wait_gen(was);
    dot->b[0x58] = 0;
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);
    CHECK(fx(line, 0) == 11.0f);          // from set 2's values to set 1's
    CHECK((dot->b[0x58] & 0x11) == 0x11);
    setf(line, 0, 33.0f);                 // no set's value at any frame: left alone
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);
    CHECK(fx(line, 0) == 33.0f);
    // the keyboard's set: its page Pattern is set 0's with no line offsets here, so set 0's values
    setf(line, 0, 0.0f);
    was = prompts_controls_generation(); g_style = PROMPTS_PC; wait_gen(was);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);
    CHECK(fx(line, 0) == 0.0f);
    // a tip: 21 panes that move; frame 0 of set 3 shown; the keyboard's (set 5) values go in
    Pane *t[21]; Pane *troot = calloc(1, sizeof *troot); name(troot, "TipRoot"); list_empty(troot);
    for (int i = 0; i < 21; i++) {
        t[i] = calloc(1, sizeof *t[i]); char n[24]; snprintf(n, sizeof n, "T_%02d", i); name(t[i], n); list_empty(t[i]);
        add_child(troot, t[i], i ? t[i - 1] : NULL); setf(t[i], 0, 300.0f + i);
    }
    // a last child the walk cannot follow (its parent is not the root): every pane was met once, so the tip still counts
    Pane *odd = calloc(1, sizeof *odd); name(odd, "Odd"); list_empty(odd);
    add_child(troot, odd, t[20]); { uint64_t other = 8; memcpy(odd->b + 0x18, &other, 8); }
    uint8_t tl[0x40] = {0}; r = (uint64_t)(uintptr_t)troot; memcpy(tl + 0x18, &r, 8); memcpy(tl + 0x30, &nm, 8);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 500.0f && fx(t[20], 0) == 520.0f);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);   // the page's instance is still followed
    // the Xbox layout: set 2's tips with the face buttons swapped (the file's variant, 1000 + 100 s + i), the page's not
    g_style = PROMPTS_XBOX; g_family = PAD_FAMILY_XBOX;
    was = prompts_controls_generation(); wait_gen(was);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 200.0f && fx(t[20], 0) == 220.0f);          // the Switch layout's tips of set 2
    was = prompts_controls_generation(); g_layout = PAD_LAYOUT_XBOX; wait_gen(was);
    CHECK(prompts_controls_generation() != was);                      // a change of layout alone is published
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 1200.0f && fx(t[20], 0) == 1220.0f);        // from the other layout's values (scored too)
    prompts_controls_layout_hit((uint64_t)(uintptr_t)lyt);
    CHECK(fx(line, 0) == 20.0f);                                      // the page's lines follow set 2 (frame 0), no variant
    was = prompts_controls_generation(); g_family = PAD_FAMILY_DECK; wait_gen(was);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 1100.0f);                                    // another set, the same layout
    was = prompts_controls_generation(); g_style = PROMPTS_PC; wait_gen(was);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 500.0f);                                     // the keyboard's tips have no variant
    was = prompts_controls_generation(); g_style = PROMPTS_XBOX; g_layout = PAD_LAYOUT_NINTENDO; wait_gen(was);
    prompts_controls_layout_hit((uint64_t)(uintptr_t)tl);
    CHECK(fx(t[0], 0) == 100.0f);                                     // back to the Switch layout's
    if (!fails) printf("controls check: all cases pass\n");
    return fails != 0;
}
'''

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--sanitize', action='store_true', help='build with AddressSanitizer and UBSan')
    args = ap.parse_args()
    data, pic, sh = controls_bin()
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'controls.bin').write_bytes(data)
        old, _, _ = controls_bin(xbox=False)
        assert data.startswith(old) and len(data) > len(old)   # the new section only follows the old ones
        (tmp / 'h.c').write_text(HARNESS, encoding='utf-8')
        exe = tmp / ('prompts_controls_check.exe' if os.name == 'nt' else 'prompts_controls_check')
        flags = ['-fsanitize=address,undefined', '-g'] if args.sanitize else []
        subprocess.run([args.cc, '-std=gnu23', '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-c23-extensions',
                        *flags, '-I', str(RT), str(tmp / 'h.c'), str(RT / 'prompts_controls.c'), '-o', str(exe), '-lm',
                        '-lpthread'], check=True)
        r = subprocess.run([str(exe), str(tmp), str(pic), str(sh)], capture_output=True, text=True, timeout=120)
        print(r.stdout, r.stderr)
        return r.returncode


if __name__ == '__main__':
    sys.exit(main())
