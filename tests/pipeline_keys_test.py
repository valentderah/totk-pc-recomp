"""Exercise pipeline key recovery on Linux with synthetic data, without the translator or game.

    python3 tests/pipeline_keys_test.py --vma /path/to/directory/containing/vk_mem_alloc.h

Uses the runtime's normal include dependencies and section GC to link only the recorder.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
// 0: ordinary recovery, 1/2: header or body read, 3: allocation, 4: truncate,
// 5: short append, 6: sync, 7: clean file, 8: incompatible version, 9: header plus fragment.
static int failure, reads, writes;
static size_t read_test(void *p, size_t size, size_t n, FILE *f) {
    return ++reads == failure ? 0 : fread(p, size, n, f);
}
static size_t write_test(const void *p, size_t size, size_t n, FILE *f) {
    if (!writes++ && failure == 5) { fwrite(p, 1, 3, f); return 0; }
    return fwrite(p, size, n, f);
}
static void *alloc_test(size_t n) { return failure == 3 ? NULL : malloc(n); }
#define fread read_test
#define fwrite write_test
#define malloc alloc_test
#include "vk_pipeline.c"
#undef fread
#undef fwrite
#undef malloc
void rt_log(const char *fmt, ...) { (void)fmt; }
void plat_mutex_lock(PlatMutex *m) { (void)m; }
void plat_mutex_unlock(PlatMutex *m) { (void)m; }
void gfx_shader_record_at(const char *path) { (void)path; }
int plat_file_truncate(const char *path, uint64_t n) { return failure != 4 && !truncate(path, n); }
int plat_file_sync(FILE *f) { return !fflush(f) && failure != 6; }
int main(int argc, char **argv) {
    assert(argc == 2);
    failure = atoi(argv[1]);
    A.on = 1;
    strcpy(P.cache_path, "./pipeline-cache.bin");
    KeysHeader h = {"TOTKPKEY", KEYS_VERSION, sizeof(KeyRec)};
    KeyRec key = {0};
    key.vs[0] = 9;
    if (failure == 8) h.version++;
    FILE *f = fopen("pipeline-keys.bin", "wb");
    assert(f && fwrite(&h, sizeof h, 1, f));
    if (failure != 9) assert(fwrite(&key, sizeof key, 1, f));
    if (failure <= 4 || failure == 9) assert(fwrite("end", 3, 1, f));
    assert(!fclose(f));
    keys_open();
    if (!failure || (failure >= 4 && failure <= 7)) assert(K.file_n == 1 && !memcmp(K.file, &key, sizeof key));
    if (failure == 8 || failure == 9) assert(!K.file_n);
    // Simulate a second batch arriving while the first was being written.
    for (int i = 0; i < 2; i++) {
        K.pend = realloc(K.pend, (K.pend_n + 1) * sizeof key);
        assert(K.pend);
        memset(&K.pend[K.pend_n], 0, sizeof key);
        K.pend[K.pend_n++].vs[0] = 10 + i;
        keys_flush();
    }
    f = fopen("pipeline-keys.bin", "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    long length = ftell(f);
    rewind(f);
    KeysHeader check;
    KeyRec first;
    h.version = KEYS_VERSION;
    if (failure == 8 || failure == 9) key.vs[0] = 10;
    assert(fread(&check, sizeof check, 1, f) && !memcmp(&check, &h, sizeof h));
    assert(fread(&first, sizeof first, 1, f) && !memcmp(&first, &key, sizeof key));
    fclose(f);
    if (failure >= 1 && failure <= 4) assert(!writes);
    if (failure == 5 || failure == 6) assert(writes == 1);
    size_t expected = sizeof h + sizeof key;
    if (!failure || failure == 7) expected += 2 * sizeof key;
    else if (failure == 6 || failure >= 8) expected += sizeof key;
    else expected += 3;
    assert(length == (long)expected);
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
        for case in range(10):
            work = folder / str(case)
            work.mkdir()
            subprocess.run([exe, str(case)], cwd=work, check=True)
        print('pipeline keys: 10 cases passed')


if __name__ == '__main__':
    main()
