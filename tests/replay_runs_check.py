"""Check record boundaries and state changes inside a combined replay of binds and draws."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

OPS
enum { NVN_STAGE_FS = 1 };
typedef struct {
    int bind_gen, fs_gen;
} VkExecDraw;
typedef struct {
    VkExecDraw *draw;
    struct { int draws_seen, dispatches; } fr;
    int split_draws, in_pass, chunked;
} VkExec;
typedef struct { op_hdr header; int32_t stage; uint32_t id; } Record;
static Record commands[130];

static void rt_fatal(const char *msg, const char *name) { (void)msg; (void)name; abort(); }
static const char *nvn_op_name(uint32_t op) { (void)op; return ""; }
static VkExecDraw *draw_new(VkExec *ex) { (void)ex; abort(); }
static void vk_exec_pass_end(VkExec *ex) { ex->in_pass = 0; }

typedef struct { uint32_t i, op; int pass, draws, dispatch, split, bind, fs, cursor; } Result;
static Result results[130];
static int n, cursor;
static void ub_cursor(VkExec *ex, const void *payload) { (void)ex; (void)payload; cursor++; }
static int visit(VkExec *ex, uint32_t op, const void *payload) {
    const Record *r = (const Record *)((const op_hdr *)payload - 1);
    assert(op == r->header.op && r == commands + n);
    results[n++] = (Result){r->id, op, ex->in_pass, ex->fr.draws_seen, ex->fr.dispatches, ex->split_draws,
                           ex->draw->bind_gen, ex->draw->fs_gen, cursor};
    if (op == OP_DISPATCH || op == OP_DISPATCH_IND || (op == OP_UPDATE_UB && (r->id & 1))) ex->in_pass = 0;
    if (op == OP_DRAW || op == OP_DRAW_IDX || op == OP_DRAW_IDX_IND) ex->in_pass = 1;
    return r->id % 3 != 0;
}
#define apply_bind visit
#define vk_exec_bind visit
#define op_draw(a,b) visit(a,OP_DRAW,b)
#define op_draw_idx(a,b) visit(a,OP_DRAW_IDX,b)
#define op_draw_idx_ind(a,b) visit(a,OP_DRAW_IDX_IND,b)
#define op_dispatch(a,b) visit(a,OP_DISPATCH,b)
#define op_dispatch_ind(a,b) visit(a,OP_DISPATCH_IND,b)
#define op_update_ub(a,b) visit(a,OP_UPDATE_UB,b)

REPLAY

static uint32_t rng = 173;
static uint32_t random_word(void) {
    rng = rng * 1664525u + 1013904223u;
    return rng;
}

int main(void) {
    const unsigned ops[] = {OP_BIND_PROGRAM, OP_BIND_STATE, OP_BIND_VATTR, OP_BIND_VSTREAM, OP_BIND_VBUF,
                            OP_BIND_UBO, OP_BIND_SSBO, OP_BIND_TEX, OP_BIND_SAMP, OP_BIND_IMG, OP_UPDATE_UB,
                            OP_DRAW, OP_DRAW_IDX, OP_DRAW_IDX_IND, OP_DISPATCH, OP_DISPATCH_IND};
    size_t combined = 0;
    for (unsigned t = 0; t < 25000; ++t) {
        unsigned count = 1 + random_word() % 128;
        for (unsigned k = 0; k < count; ++k) {
            uint32_t op = ops[(random_word() >> 9) % (sizeof ops / sizeof *ops)];
            commands[k] = (Record){{op, sizeof(Record)}, (random_word() >> 14) % 6, random_word()};
        }
        // No valid payload follows the last command. The outer walk handles every non-draw op
        // and rejects undersized, misaligned and unknown records before dispatch.
        unsigned next = t % (OP_COUNT_ + 1), malformed = (t / (OP_COUNT_ + 1)) % 2;
        unsigned size = sizeof(Record);
        for (unsigned k = 0; k < sizeof ops / sizeof *ops; ++k)
            if (next == ops[k]) size = malformed ? 4 : 12;
        commands[count] = (Record){{next, size}, 0, 0};
        VkExecDraw saved;
        Result expected[130];
        int split = 0, open = 0, draws = 0, dispatches = 0, advances = 0;
        for (int mode = 0; mode <= 1; ++mode) {
            VkExecDraw state = {.bind_gen = 1, .fs_gen = 1};
            VkExec ex = {.draw = &state, .in_pass = t & 1};
            n = cursor = 0;
            for (int pos = 0; pos < (int)count;) {
                const op_hdr *last = vk_exec_op_draw(&ex, &commands[pos].header, mode);
                assert(last == &commands[n - 1].header && n > pos && n <= (int)count);
                if (!mode) assert(n == pos + 1);
                else {
                    combined += n - pos - 1;
                    for (int j = pos + 1; j < n; ++j) assert(results[j].pass);
                }
                pos = n;
                if (!ex.in_pass && ex.split_draws >= 4) ex.split_draws = 0;
            }
            if (!mode) {
                saved = state;
                split = ex.split_draws, open = ex.in_pass, draws = ex.fr.draws_seen;
                dispatches = ex.fr.dispatches, advances = cursor;
                memcpy(expected, results, n * sizeof *expected);
            } else {
                assert(!memcmp(expected, results, n * sizeof *expected));
                assert(saved.fs_gen == state.fs_gen && saved.bind_gen == state.bind_gen);
                assert(split == ex.split_draws && open == ex.in_pass && draws == ex.fr.draws_seen);
                assert(dispatches == ex.fr.dispatches && advances == cursor);
            }
        }
    }
    assert(combined > 100000);
    printf("replay boundaries passed, %zu records handled together\n", combined);
}
'''


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = p.parse_args()
    folder = ROOT / "runtime"
    obj = (folder / "nvn_obj.h").read_text(encoding="utf-8")
    api = (folder / "nvn_api.h").read_text(encoding="utf-8")
    draw = (folder / "vk_exec_draw.c").read_text(encoding="utf-8")
    op = obj[obj.index("typedef struct { uint32_t op, size; } op_hdr;"):obj.index("};", obj.index("OP_COUNT_")) + 2]
    helpers = "\n".join(line for line in api.splitlines() if line.startswith("static inline") and "nvn_op_" in line
                        and ("nvn_op_next(" in line or "nvn_op_payload(" in line))
    start = draw.index("const op_hdr *vk_exec_op_draw(")
    body = draw[start:draw.index("\n}", start) + 2]
    code = HARNESS.replace("OPS", op + "\n" + helpers).replace("REPLAY", body)
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "test.c"
        path.write_text(code, encoding="utf-8")
        out = path.with_suffix(".exe")
        subprocess.run([args.cc, "-O2", "-std=gnu11", str(path), "-o", str(out)], check=True)
        subprocess.run([out], check=True)


if __name__ == "__main__":
    main()
