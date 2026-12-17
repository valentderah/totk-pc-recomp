"""Exercise shader record I/O on Linux with synthetic data, without the translator or game.

    python3 tests/shader_records_test.py --vma /path/to/directory/containing/vk_mem_alloc.h

Uses the runtime's normal include dependencies and section GC to link only the recorder.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int oom, fail_read, reads, fail_write, writes, appended;
static int allocations, bad_alloc, buffers, bad_buffer;
static void *try_malloc(size_t n) { return oom ? NULL : malloc(n); }
static void *try_calloc(size_t n, size_t w) { return ++allocations == bad_alloc ? NULL : calloc(n, w); }
static void *try_realloc(void *p, size_t n) { return ++buffers == bad_buffer ? NULL : realloc(p, n); }
static size_t try_read(void *p, size_t n, size_t count, FILE *f) {
    return ++reads == fail_read ? 0 : fread(p, n, count, f);
}
static size_t try_write(const void *p, size_t n, size_t count, FILE *f) {
    return ++writes == fail_write ? 0 : fwrite(p, n, count, f);
}
#define calloc try_calloc
#define realloc try_realloc
#define malloc try_malloc
#define fread try_read
#define fwrite try_write
#include "gfx_shader.c"
#undef calloc
#undef realloc
#undef malloc
#undef fread
#undef fwrite

void rt_log(const char *fmt, ...) { if (strstr(fmt, "new records appended")) appended++; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
uint64_t plat_now_ns(void) { return 3000000000ull; }

static void check_read(int scenario) {
    RecHeader header = {"TOTKSANS", ANS_VERSION, ANS_REC};
    if (scenario == 4) header.version++;
    FILE *f = fopen("answers", "wb");
    assert(f && fwrite(&header, sizeof header, 1, f) == 1);
    assert(fwrite("abcdef", 6, 1, f) == 1 && !fclose(f));
    oom = scenario == 3;
    fail_read = scenario;  // 1: header, 2: body
    uint8_t *body;
    size_t n;
    int ok = rec_read("answers", "TOTKSANS", ANS_VERSION, ANS_REC, &body, &n);
    if (!scenario) {
        assert(ok == 1 && n == 6 && !memcmp(body, "abcdef", 6));
        free(body);
        return;
    }
    assert(!body && !n);
    if (scenario == 4) {
        assert(access("answers", F_OK) != 0);
        return;
    }
    f = fopen("answers", "rb");
    RecHeader check;
    char payload[6];
    assert(f && fread(&check, sizeof check, 1, f) == 1 && !memcmp(&check, &header, sizeof header));
    assert(fread(payload, 6, 1, f) == 1 && !memcmp(payload, "abcdef", 6));
    fclose(f);
}

static void flush_pair(void) {
    unsigned char payload[ANS_REC] = {0};
    assert(bytes_put(&RC.ans, payload, sizeof payload));
    assert(bytes_put(&RC.prg, payload, sizeof payload));
    gfx_shader_record_flush(1);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    int scenario = atoi(argv[1]);
    if (scenario <= 4) {
        check_read(scenario);
        return 0;
    }
    strcpy(RC.ans_path, "answers");
    strcpy(RC.prg_path, "programs");
    RC.on = 1;
    if (scenario >= 10) {
        Req req = {0};
        GfxShaderAnswers answers = {0};
        GfxShader shader = {0};
        unsigned char control[CONTROL_SIZE] = {0};
        if (scenario == 10) bad_alloc = 2;  // program hash table
        else bad_buffer = scenario - 10;   // program or answer buffer
        ans_note(&req, 0, control, NULL, &answers, &shader);
        gfx_shader_record_flush(1);
        assert(!appended && !writes);
        return 0;
    }
    fail_write = scenario - 5;  // 0: success, 1..4: each file's header and body in order
    flush_pair();
    if (!fail_write) {
        assert(appended == 1 && writes == 4);
        return 0;
    }
    assert(!appended);
    if (fail_write <= 2) assert(access("answers", F_OK) != 0);
    int before = writes;
    flush_pair();
    assert(writes == before);
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    parser.add_argument('--vma', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        src, exe = folder / 'test.c', folder / 'test'
        src.write_text(HARNESS, encoding='utf-8')
        inc = ['-I', args.vma] if args.vma else []
        subprocess.run([args.cc, '-std=gnu11', '-march=x86-64-v3', '-O2', '-ffunction-sections',
                        '-fdata-sections', '-Wl,--gc-sections', '-I', ROOT / 'runtime', *inc,
                        src, '-lm', '-o', exe], check=True)
        for case in range(13):
            work = folder / str(case)
            work.mkdir()
            subprocess.run([exe, str(case)], cwd=work, check=True)
        print('shader records: 13 cases passed')


if __name__ == '__main__':
    main()
