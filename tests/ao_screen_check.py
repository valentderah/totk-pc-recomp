"""Exercise HBAO+ and XeGTAO on synthetic geometry without launching the game.

Requires numpy, moderngl and OpenGL 4.5. Optionally pass the old full-resolution
contact_shadow.comp as a positional argument for a byte-for-byte comparison.
"""
import argparse
from pathlib import Path

import moderngl
import numpy as np


def compile_shader(ctx, path, quality):
    src = path.read_text(encoding="utf-8-sig")
    # Replace Vulkan push constants and the pipeline's specialization constant.
    src = src.replace("layout(push_constant)", "layout(std140, binding = 0)")
    defines = "#define NATIVE_AO 1"
    if quality is not None:
        defines += "\n#define XE_GTAO 1"
        key = "layout(constant_id = 0) const uint xe_quality = 2;"
        if key not in src:
            raise ValueError("missing XeGTAO preset")
        src = src.replace(key, f"const uint xe_quality = {quality};")
    return ctx.compute_shader(src.replace("#version 450", "#version 450\n" + defines))


def draw(ctx, program, before, tile):
    h, w = before.shape[:2]
    target = ctx.texture((w, h), 4, before)
    target.bind_to_image(1)
    program.run((w + tile - 1) // tile, (h + tile - 1) // tile)
    ctx.memory_barrier()
    return np.frombuffer(target.read(), "u1").reshape(before.shape)


def check(ctx, current, reference, tile, w, h, scale):
    # Sloped ground, narrow ridges, sky and invalid depths across workgroup boundaries.
    y, x = np.indices((h, w))
    depth = 3 + 0.002 * x + 0.003 * y + 0.25 * (x % 25 < 9) + 0.12 * (y % 39 < 20)
    depth[(x + y) % 199 == 0] = 100
    depth[(2 * x + y) % 49 == 0] = 0
    params = np.array([[1.2, 1.8, 100, 0], [0, 0, 0, 0], [w, h, 1 / w, 1 / h],
                       [0, 0, 1, 1], [0, 0, 0, 0]], "f4")
    ctx.buffer(params).bind_to_uniform_block(0)
    ctx.texture((w, h), 1, (depth / 100).astype("f4"), dtype="f4").use(0)
    before = np.full((h // scale, w // scale, 4), [57, 189, 254, 202], "u1")
    before[::7, ::3, 2] = 65
    after = draw(ctx, current, before, tile)
    np.testing.assert_array_equal(after[::7, ::3], before[::7, ::3])
    np.testing.assert_array_equal(after[:, :, [0, 1, 3]], before[:, :, [0, 1, 3]])
    marked = before[:, :, 2] == 254
    if not np.any(after[:, :, 2][marked] < 254):
        raise AssertionError("no marked texel received AO")
    if reference:
        expected = draw(ctx, reference, before, 8 // scale)
        np.testing.assert_array_equal(after, expected)
    # Every marked texel, including the final partial group, must become fully lit on sky.
    ctx.texture((w, h), 1, np.ones((h, w), "f4"), dtype="f4").use(0)
    np.testing.assert_equal(draw(ctx, current, before, tile)[:, :, 2][marked], 255)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reference", type=Path, nargs="?")
    args = parser.parse_args()
    path = Path(__file__).resolve().parents[1] / "runtime" / "shaders" / "contact_shadow.comp"
    ctx = moderngl.create_standalone_context(require=450)
    ctx.gc_mode = "context_gc"
    for quality in (None, 0, 1, 2, 3):
        current = compile_shader(ctx, path, quality)
        reference = compile_shader(ctx, args.reference, quality) if args.reference else None
        for scale in (2, 4):
            for w, h in ((76, 52), (1064, 600), (1600, 896)):
                check(ctx, current, reference, 8 if quality is None else 4, w, h, scale)
                ctx.gc()
        print("HBAO+" if quality is None else f"XeGTAO preset {quality}", "passed")
    ctx.release()


if __name__ == "__main__":
    main()
