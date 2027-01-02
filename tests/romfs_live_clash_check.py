"""Check overlay_clash in runtime/romfs.c decouples live prompts from Common.Product.* (#2218).

Live button prompts (romfs-patches-live) carry Common.Product.* solely for the port's
60 fps quick-menu and aspect-ratio layout edits, not button-prompt art. When a RomFS mod
ships its own Common.Product.*, overlay_clash must not drop the live prompt folder:
overlay_contest lets the mod's Common win and layout_overlay applies the port's edits to
it, while font clashes still drop the prompt folder and non-live prompt folders (which
bake prompt textures/letters into Common) still treat Common as a clash.

    python tests/romfs_live_clash_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / 'runtime' / 'romfs.c'

HARNESS = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ADDED UINT32_MAX

typedef struct {
    uint32_t index;
    const char *name;
    int mod;
    int prio;
} Overlay;

static Overlay overlays[16];
static size_t noverlay;
static const char *restbl_rel = "System/Resource/ResourceSizeTable.Product.140.rsizetable.zs";

static int ends_with(const char *s, const char *suf) {
    size_t n = strlen(s), m = strlen(suf);
    return n >= m && !strcmp(s + n - m, suf);
}

__PROD__

static int check_case(const char *prompts_loaded, const char *mod_file, const char *want_clash, int want_port_layout) {
    overlays[0] = (Overlay){10, "UI/LayoutArchive/Common.Product.140.Nin_NX_NVN.blarc.zs", 0, 0};
    overlays[1] = (Overlay){20, "Font/Font.Nin_NX_NVN.bfarc.zs", 0, 0};
    overlays[2] = (Overlay){30, restbl_rel, 0, 0};
    size_t prompts_end = 3;

    uint32_t mod_idx = !strcmp(mod_file, overlays[0].name) ? 10
                     : !strcmp(mod_file, overlays[1].name) ? 20
                     : !strcmp(mod_file, restbl_rel)       ? 30
                                                           : 99;
    overlays[3] = (Overlay){mod_idx, mod_file, 1, 0};
    noverlay = 4;

    int live_loaded = prompts_loaded && !strcmp(prompts_loaded, "romfs-patches-live");
    const char *clash = prompts_loaded ? overlay_clash(0, prompts_end, prompts_end, noverlay, live_loaded) : NULL;
    if (want_clash) {
        assert(clash && !strcmp(clash, want_clash));
    } else {
        assert(clash == NULL);
    }
    assert(port_layout_loaded() == want_port_layout);
    return 0;
}

int main(void) {
    const char *common = "UI/LayoutArchive/Common.Product.140.Nin_NX_NVN.blarc.zs";
    const char *font = "Font/Font.Nin_NX_NVN.bfarc.zs";

    // Live prompts do not clash with a mod's Common.Product.* or RESTBL.
    check_case("romfs-patches-live", common, NULL, 1);
    check_case("romfs-patches-live", restbl_rel, NULL, 1);
    // Live prompts still clash with a mod replacing a font archive.
    check_case("romfs-patches-live", font, font, 1);

    // Non-live prompt folders bake prompt data into Common, so they still clash.
    check_case("romfs-patches-pc", common, common, 1);
    check_case("romfs-patches-xbox", common, common, 1);
    check_case("romfs-patches-playstation", common, common, 1);
    check_case("romfs-patches-pc", restbl_rel, NULL, 1);

    // Unrelated file never clashes.
    check_case("romfs-patches-live", "Model/Link.bfres.zs", NULL, 1);

    printf("romfs_live_clash_check: ok\n");
    return 0;
}
'''


def extract(text):
    start_clash = text.index('static const char *overlay_clash(')
    end_clash = text.index('\n}', start_clash) + 2
    start_layout = text.index('static int is_layout_archive(const char *name) {')
    end_layout = text.index('\n}', text.index('static int port_layout_loaded(')) + 2
    return (text[start_layout:end_layout] + '\n\n' + text[start_clash:end_clash])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='clang')
    ap.add_argument('--src', type=Path, default=SRC)
    args = ap.parse_args()
    cc = shutil.which(args.cc) or args.cc
    text = args.src.read_text(encoding='utf-8')
    src = HARNESS.replace('__PROD__', extract(text))
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'romfs_live_clash_check.c'
        exe = Path(tmp) / ('romfs_live_clash_check.exe' if shutil.which('cmd.exe') else 'romfs_live_clash_check')
        c.write_text(src, encoding='utf-8')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
