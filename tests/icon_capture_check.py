"""Exercise the target history used when an icon draw finds a pending shader or pipeline.

    python tests/icon_capture_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

TEST = r'''
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uintptr_t VkImage;
typedef struct { VkImage image; uint32_t level, base_layer; } VkExecTarget;
typedef struct { VkExecTarget color[8], depth; unsigned pass_w, pass_h, pass_depth; } VkExec;
enum { VK_FORMAT_D32_SFLOAT = 126, VK_FORMAT_D16_UNORM = 124 };
static struct { uint64_t frames; } gfx_counters;
static void resolve_rt(VkExec *ex) { (void)ex; }
typedef int PlatMutex;
#define PLAT_MUTEX_INIT 0
#define plat_mutex_lock(m) ((void)(m))
#define plat_mutex_unlock(m) ((void)(m))
int pipe_icon_wait = 1;  // Set at renderer startup in vk_exec.c vk_exec_record.

TARGET_HISTORY

#define EXPECT(test) do { if (!(test)) { fprintf(stderr, "failed at %d: %s\n", __LINE__, #test); return 1; } } while (0)
int main(void) {
    EXPECT(vk_exec_tfr_check());
    gfx_counters.frames = 99;
    VkExec ex = {.pass_w = 432, .pass_h = 432, .pass_depth = VK_FORMAT_D32_SFLOAT};
    EXPECT(!vk_exec_targets_recent(&ex, 0));
    EXPECT(!vk_exec_targets_recent(&ex, 1));
    ex.depth.image = 9;
    tfr_note(&ex.depth, 99);
    EXPECT(vk_exec_targets_recent(&ex, 1));  // Depth-only work repeats.
    ex.color[0].image = 1;
    EXPECT(!vk_exec_targets_recent(&ex, 1)); // First use was already protected.

    // The previous icon used these five images. The next item reuses the depth from its preview.
    // Clears in this frame must not erase the distinction between the two histories.
    const int slots[] = {0, 1, 3, 4, 5};
    for (int i = 0; i < 5; ++i) {
        VkExecTarget *c = &ex.color[slots[i]];
        c->image = slots[i] + 1;
        tfr_note(c, 89);
        tfr_note(c, 100);
    }
    tfr_note(&ex.depth, 100);
    EXPECT(!vk_exec_targets_recent(&ex, 0));
    EXPECT(!vk_exec_targets_recent(&ex, 1));
    pipe_icon_wait = 0;
    EXPECT(vk_exec_targets_recent(&ex, 1));
    pipe_icon_wait = 1;
    ex.pass_w = ex.pass_h = 426;
    EXPECT(!vk_exec_targets_recent(&ex, 1));
    ex.pass_depth = VK_FORMAT_D16_UNORM;
    EXPECT(vk_exec_targets_recent(&ex, 1));
    ex.pass_depth = VK_FORMAT_D32_SFLOAT;
    ex.pass_w = 1920;
    ex.pass_h = 1080;
    EXPECT(vk_exec_targets_recent(&ex, 1));  // Ordinary effects can still share the depth buffer.
    EXPECT(!vk_exec_targets_recent(&ex, 0));
    // A rotating cubemap face reuses one colour image with a more recent depth buffer.
    ex.pass_w = ex.pass_h = 64;
    memset(ex.color + 1, 0, 7 * sizeof ex.color[0]);
    EXPECT(vk_exec_targets_recent(&ex, 1));
    EXPECT(!vk_exec_targets_recent(&ex, 0));
    ex.pass_w = ex.pass_h = 144;
    EXPECT(vk_exec_targets_recent(&ex, 1));  // A single reused colour still qualifies at other sizes.
    ex.color[5].image = 6;
    EXPECT(!vk_exec_targets_recent(&ex, 1)); // Two reused colours, even with gaps between the slots.
    gfx_counters.frames++;
    EXPECT(vk_exec_targets_recent(&ex, 1));
    EXPECT(vk_exec_targets_recent(&ex, 0));
    ex.color[1].image = 8;
    EXPECT(vk_exec_targets_recent(&ex, 1));  // One recent colour still suffices.
    EXPECT(!vk_exec_targets_recent(&ex, 0));

    // The capture goes on with a full-screen pass into its light buffer alone, with the same depth. That image
    // served another pass some frames ago, so nothing but the capture before it tells this pass from a cubemap face.
    gfx_counters.frames = 1198;
    memset(&ex, 0, sizeof ex);
    ex.pass_w = ex.pass_h = 177;
    ex.pass_depth = VK_FORMAT_D32_SFLOAT;
    ex.depth.image = 20;
    tfr_note(&ex.depth, 1198);               // the preview
    for (int i = 0; i < 5; ++i) ex.color[slots[i]].image = 21 + i;
    tfr_note(&ex.color[5], 1184);
    EXPECT(!vk_exec_targets_recent(&ex, 1)); // the item's parts
    tfr_note_pass(&ex, 1199);
    VkExec light = ex;
    memset(light.color, 0, sizeof light.color);
    light.color[0] = ex.color[5];
    EXPECT(!vk_exec_targets_recent(&light, 1));
    pipe_icon_wait = 0;
    EXPECT(vk_exec_targets_recent(&light, 1));
    pipe_icon_wait = 1;
    tfr_note_pass(&light, 1199);
    EXPECT(!vk_exec_targets_recent(&light, 1)); // Its own end does not make it a per-frame pass.
    // A cubemap face with a depth buffer of its own goes on in several passes of one frame and still skips.
    VkExec face = {.pass_w = 64, .pass_h = 64, .pass_depth = VK_FORMAT_D32_SFLOAT};
    face.color[0].image = 40, face.depth.image = 41;
    tfr_note(&face.color[0], 1180);
    tfr_note(&face.depth, 1198);
    EXPECT(vk_exec_targets_recent(&face, 1));
    tfr_note_pass(&face, 1199);
    EXPECT(vk_exec_targets_recent(&face, 1));
    // The next frame renders the capture again: recent colours, so its draws can skip as before.
    gfx_counters.frames++;
    EXPECT(vk_exec_targets_recent(&light, 1));
    puts("icon capture target history passed");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=shutil.which("clang") or "cc")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_exec.c").read_text(encoding="utf-8")
    start = source.index("#define TFR_SETS")
    end = source.index("\n}", source.index("int vk_exec_targets_recent(", start)) + 2
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="icon-", dir=ROOT / "build") as directory:
        test = Path(directory) / "check.c"
        exe = Path(directory) / "check.exe"
        test.write_text(TEST.replace("TARGET_HISTORY", source[start:end]), encoding="utf-8")
        subprocess.run([args.cc, "-std=c11", "-O2", "-Wall", "-Werror", str(test), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
