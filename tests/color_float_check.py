"""Compile the production numeric reader and color settings conversion without Vulkan."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r"""
#include <assert.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
typedef struct { const char *def; } CfgMeta;
static const CfgMeta metadata[] = {{"0"},{"100"},{"100"},{"1"}};
static const char *names[] = {"TOTK_COLOR_BRIGHTNESS","TOTK_COLOR_CONTRAST","TOTK_COLOR_SATURATION","TOTK_COLOR_GAMMA"};
static const char *values[4];
static unsigned version;
static struct { unsigned seen; float adj[4]; } C;
static int index_of(const char *name) {
    for (int i = 0; i < 4; i++) if (!strcmp(names[i], name)) return i;
    abort();
}
static const CfgMeta *cfg_meta(const char *name) { return &metadata[index_of(name)]; }
static const char *cfg_value(const char *name) { return values[index_of(name)]; }
static unsigned cfg_version(void) { return version; }
NUMERIC_READERS
COLOR_READER
int main(void) {
    const float neutral[] = {0,1,1,1};
    for (int i = 0; i < 4; i++) values[i] = metadata[i].def;
    version++;
    assert(!adjusting());
    const char *invalid[] = {"1e100","-1e100","1.7976931348623157e308","nan","inf"};
    for (int selected = 0; selected < 4; selected++) {
        for (int k = 0; k < 5; k++) {
            values[0]="10"; values[1]="120"; values[2]="80"; values[3]="1.1";
            values[selected]=invalid[k];
            version++;
            adjusting();
            for (int i = 0; i < 4; i++) assert(isfinite(C.adj[i]));
            assert(C.adj[selected] == neutral[selected]);
            assert(C.adj[(selected+1)%4] != neutral[(selected+1)%4]);
        }
        values[selected] = "1e30";
        version++;
        adjusting();
        assert(isfinite(C.adj[selected]) && C.adj[selected] > 1e27f);
    }
    return 0;
}
"""

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default='clang')
    args = parser.parse_args()
    cfg = (ROOT / 'runtime/cfg.c').read_text()
    color = (ROOT / 'runtime/vk_color.c').read_text()
    numeric = cfg[cfg.index('static double default_number('):cfg.index('int cfg_bool(')]
    reader = color[color.index('static int adjusting('):color.index('static void barrier(')]
    code = HARNESS.replace('NUMERIC_READERS', numeric).replace('COLOR_READER', reader)
    with tempfile.TemporaryDirectory(prefix='totk-color-') as tmp:
        folder = Path(tmp)
        source = folder / 'check.c'
        source.write_text(code)
        exe = folder / 'check.exe'
        subprocess.run([args.cc, '-std=c11', '-O1', '-Wall', '-Wextra', str(source), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print('color_float_check: passed')


if __name__ == '__main__':
    main()
