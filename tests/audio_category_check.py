"""Check category ownership when streams and decoded audio reuse the same buffers."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
DRIVER = r'''
#include "audio_cat.h"
#include "platform/platform.h"
#include <stdio.h>

// Single-threaded fixture. No game memory, device, or configuration is needed.
void plat_mutex_lock(PlatMutex *m) {}
void plat_mutex_unlock(PlatMutex *m) {}
void plat_mutex_lock_shared(PlatMutex *m) {}
void plat_mutex_unlock_shared(PlatMutex *m) {}
unsigned cfg_version(void) { return 0; }
double cfg_double(const char *key) { return 100; }
int mem_guest_readable(uint64_t addr, uint64_t size) { return 0; }
void rt_log(const char *fmt, ...) {}

static int failures;
static void expect(uint64_t addr, int want) {
    int got = audio_cat_lookup(addr);
    if (got != want) {
        fprintf(stderr, "at %llu: expected %d, got %d\n", (unsigned long long)addr, want, got);
        failures++;
    }
}

int main(void) {
    // An exact refill covers an earlier subrange. A later partial refill takes only its own bytes.
    audio_cat_tag_range(1000, 400, AUDIO_CAT_SFX);
    audio_cat_tag_range(1100, 100, AUDIO_CAT_VOICE);
    audio_cat_tag_range(1000, 400, AUDIO_CAT_MUSIC);
    expect(1100, AUDIO_CAT_MUSIC);
    audio_cat_tag_range(1100, 100, AUDIO_CAT_VOICE);
    expect(1099, AUDIO_CAT_MUSIC);
    expect(1100, AUDIO_CAT_VOICE);
    expect(1199, AUDIO_CAT_VOICE);
    expect(1200, AUDIO_CAT_MUSIC);
    expect(1400, AUDIO_CAT_UNKNOWN);

    // Alternating decoders overwrite part of a PCM buffer. Its untouched neighbours keep their category.
    audio_cat_tag_range(2000, 32, AUDIO_CAT_MUSIC);
    audio_cat_tag_range(3000, 32, AUDIO_CAT_SFX);
    audio_cat_on_opus_decode(1, 2000, 100000, 200);
    audio_cat_on_opus_decode(2, 3000, 100050, 100);
    audio_cat_on_opus_decode(1, 2000, 100075, 25);
    expect(100074, AUDIO_CAT_SFX);
    expect(100075, AUDIO_CAT_MUSIC);
    expect(100099, AUDIO_CAT_MUSIC);
    expect(100100, AUDIO_CAT_SFX);
    expect(100150, AUDIO_CAT_MUSIC);

    // Nearby output packets must not classify bytes in the gap between them.
    audio_cat_on_opus_decode(1, 2000, 300000, 100);
    audio_cat_on_opus_decode(1, 2000, 300200, 100);
    expect(300150, AUDIO_CAT_UNKNOWN);
    expect(300200, AUDIO_CAT_MUSIC);
    return failures != 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        driver = Path(tmp) / 'driver.c'
        exe = Path(tmp) / 'check.exe'
        driver.write_text(DRIVER, encoding='utf-8')
        subprocess.run([args.cc, '-std=gnu11', '-I', ROOT / 'runtime', ROOT / 'runtime/audio_cat.c',
                        driver, '-o', exe], check=True)
        subprocess.run([exe], check=True)


if __name__ == '__main__':
    main()
