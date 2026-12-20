"""Exercise RTAO filters on synthetic depth and occlusion, without a game or assets.

Requires numpy, moderngl and OpenGL 4.5. Use the runtime GLSL with an equivalent
uniform block in place of Vulkan push constants. No window is created.
"""
from itertools import permutations
from pathlib import Path

import moderngl
import numpy as np

SHADERS = Path(__file__).resolve().parents[1] / "runtime" / "shaders"


def shader(ctx, name, defines=""):
    src = (SHADERS / f"rtao_{name}.comp").read_text(encoding="utf-8")
    src = src.replace("layout(push_constant)", "layout(std140, binding = 0)")
    return ctx.compute_shader(src.replace("#version 450", "#version 450\n" + defines))


def inputs(ctx, depth, ao, extra, size_z=1, offset_z=0, gi=False):
    h, w = depth.shape
    params = np.array([[1, 1, 100, int(gi)], [0, 0, w, h], [w, h, size_z, 0], [0, 0, offset_z, 0], *extra], "f4")
    ctx.buffer(params).bind_to_uniform_block(0)
    return ctx.texture((w, h), 1, (depth / 100).astype("f4"), dtype="f4"), ctx.buffer(ao.astype("f4"))


def composite(ctx, program, depth, ao, scale):
    h, w = (n // scale for n in depth.shape)
    before = np.full((h, w, 4), [13, 97, 254, 203], dtype="u1")
    before[0, :, 2] = 43
    with ctx.debug_scope("RTAO composite"):
        z, samples = inputs(ctx, depth, ao, [[8, 0, 0, 0], [0, 0, 0, 0]])
        z.use(1)
        samples.bind_to_storage_buffer(2)
        target = ctx.texture((w, h), 4, before)
        target.bind_to_image(0)
        program.run((w + 7) // 8, (h + 7) // 8)
        ctx.memory_barrier()
        after = np.frombuffer(target.read(), "u1").reshape(before.shape)
    np.testing.assert_array_equal(after[0], before[0])
    np.testing.assert_array_equal(after[:, :, [0, 1, 3]], before[:, :, [0, 1, 3]])
    return after[1:, :, 2].astype(int)


def temporal(ctx, program, depth, ao, history, shift=0.0, yaw=0.0, denoise=0, shift_y=0.0, resume=True):
    h, w = ao.shape
    c, s = np.cos(yaw), np.sin(yaw)
    extra = [[c, 0, s, shift], [0, 1, 0, shift_y], [-s, 0, c, 0], [1, 1, 0, 0]]
    z, samples = inputs(ctx, depth, ao, extra, size_z=resume, offset_z=denoise)
    z.use(0)
    samples.bind_to_storage_buffer(1)
    ctx.buffer(history.astype("f4")).bind_to_storage_buffer(2)
    result = ctx.buffer(reserve=w * h * 16)
    result.bind_to_storage_buffer(3)
    ctx.buffer(reserve=w * h * 4).bind_to_storage_buffer(4)
    program.run((w + 7) // 8, (h + 7) // 8)
    ctx.memory_barrier()
    return np.frombuffer(result.read(), "f4").reshape(h, w, 4)


def check_turn(ctx, program):
    # A stationary wall seen from two camera angles. Intersect the previous camera's
    # rays with that wall, then check only the shared field of view.
    h, w = 48, 512
    yaw = np.deg2rad(20)
    x = (np.arange(w) + 0.5) * 2 / w - 1
    old_z = 10 / (np.cos(yaw) - np.sin(yaw) * x)
    ao = np.full((h // 2, w // 2), 0.6)
    prev = temporal(ctx, program, np.tile(old_z, (h, 1)), ao, np.zeros((*ao.shape, 4))).copy()
    prev[:, :, 1] = 9
    turn = temporal(ctx, program, np.full((h, w), 10), ao, prev, yaw=yaw)
    np.testing.assert_allclose(turn[5:-5, 100:200, 1], 10, atol=0.001)
    np.testing.assert_equal(turn[:, :30, 1], 1)
    print("Camera rotation and newly visible wall passed")


def check_geometry(ctx):
    # Use the production conversion shaders. Include a gap between the two regions and
    # unused slots at the end to catch writes outside the draw counts or workgroup tail.
    diagnostic = shader(ctx, "build")
    gameplay = shader(ctx, "build", "#define IN_PLACE 1")
    rng = np.random.default_rng(17)
    clips = rng.uniform(-1, 1, (256, 3, 4)).astype("f4")
    clips[:, :, 3] = rng.uniform(1, 80, (256, 3))
    clips[0] = 0
    clips[1, 2, 3] = -1
    clips[2, :, 3] = 101
    clips[3, 0, 0] = np.nan
    clips[4, 1, 1] = np.inf
    clips[5, :, 3] = [101, 99, 102]
    clips[160:166] = clips[:6]
    projection = np.array([1.25, 1.75, -0.01, 0.02], "f4")
    for opaque, cutout in ((0, 65), (63, 0), (64, 64), (117, 83)):
        params = projection.tobytes() + np.array([opaque, cutout, 160, 0], "u4").tobytes()
        ctx.buffer(params).bind_to_uniform_block(0)
        original = ctx.buffer(clips)
        original.bind_to_storage_buffer(0)
        output = ctx.buffer(clips)
        output.bind_to_storage_buffer(1)
        groups = (opaque + cutout + 63) // 64
        diagnostic.run(groups)
        ctx.memory_barrier()
        assert original.read() == clips.tobytes()
        reference = output.read()
        gameplay.run(groups)
        ctx.memory_barrier()
        data = original.read()
        assert data == reference
        converted = np.frombuffer(data, "f4").reshape(clips.shape)
        np.testing.assert_equal(converted[opaque:160], clips[opaque:160])
        np.testing.assert_equal(converted[160 + cutout:], clips[160 + cutout:])
        for start, count in ((0, opaque), (160, cutout)):
            if not count:
                continue
            assert np.isnan(converted[start:start + 5, 0, 0]).all()
            vertices = clips[start + 5:start + count]
            result = converted[start + 5:start + count]
            xy = (vertices[:, :, :2] + vertices[:, :, 3:] * projection[2:]) / projection[:2]
            np.testing.assert_allclose(result[:, :, :2], xy, atol=1e-6, rtol=1e-6)
            np.testing.assert_equal(result[:, :, 2], -vertices[:, :, 3])
    print("In-place geometry, diagnostic capture, inactive triangles and range bounds passed")


def check_layers(ctx):
    # OpenGL has no Vulkan ray queries. Exercise the actual layer functions with
    # candidate distances supplied in every traversal order.
    src = (SHADERS / "rtao_visibility.comp").read_text(encoding="utf-8")
    functions = src[src.index("const int LAYERS"):src.index("vec2 occlusion_along")]
    program = ctx.compute_shader("#version 450\n" + functions + """
        layout(local_size_x = 1) in;
        layout(std430, binding = 0) readonly buffer Distances { vec4 hits[]; };
        layout(std430, binding = 1) writeonly buffer Results { float ao[]; };
        void main() {
            uint id = gl_GlobalInvocationID.x;
            vec2 layers[LAYERS];
            int count = 0;
            for (int i = 0; i < 4; i++) add_layer(layers, count, hits[id][i]);
            ao[id] = layer_occlusion(count, 0.5);
        }
    """)
    cases = list(permutations([0.1, 0.104, 0.108, 0.3]))
    cases += [(0.1,) * 4, (0.1, 0.2, 0.3, 0.4)]
    ctx.buffer(np.array(cases, "f4")).bind_to_storage_buffer(0)
    result = ctx.buffer(reserve=len(cases) * 4)
    result.bind_to_storage_buffer(1)
    program.run(len(cases))
    ctx.memory_barrier()
    np.testing.assert_equal(np.frombuffer(result.read(), "f4"), [0.75] * 24 + [0.5, 0.9375])
    print("Foliage overlap, separated layers and 24 candidate orders passed")


def check_bounce(ctx):
    # A flat wall with neutral albedo and constant indirect light. Exercise the real
    # temporal and composite shaders, including the first frame with invalid history.
    h, w = 19, 31
    depth = np.full((h, w), 10.0)
    ao = np.full(((h + 1) // 2, (w + 1) // 2), 0.25, "f4")
    light = np.full((*ao.shape, 4), [0.5, 0.25, 0.125, 0], "f4")
    extra = [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [1, 1, 0, 0]]
    z, samples = inputs(ctx, depth, ao, extra, size_z=0, gi=True)
    z.use(0)
    samples.bind_to_storage_buffer(1)
    buffers = [ctx.buffer(np.zeros_like(light)) for _ in range(7)]
    buffers[3].write(light)
    for binding, buf in enumerate(buffers, 2):
        buf.bind_to_storage_buffer(binding)
    shader(ctx, "temporal").run(2, 2)
    ctx.memory_barrier()
    for buf in buffers[-2:]:
        np.testing.assert_allclose(np.frombuffer(buf.read(), "f4").reshape(light.shape), light)

    comp = shader(ctx, "composite", "#define SCENE_FORMAT rgba32f")
    albedo = ctx.texture((w, h), 4, np.full((h, w, 4), 0.5, "f4"), dtype="f4")
    albedo.use(4)
    buffers[-1].bind_to_storage_buffer(3)
    for strength in (0, 1):
        z, samples = inputs(ctx, depth, ao, [[8, 0, 0, 0], [strength, 0, 0, 0]])
        z.use(1)
        samples.bind_to_storage_buffer(2)
        scene = np.ones((h, w, 4), "f4")
        target = ctx.texture((w, h), 4, scene, dtype="f4")
        target.bind_to_image(0)
        comp.run((w + 7) // 8, (h + 7) // 8)
        ctx.memory_barrier()
        scene[:, :, :3] = 0.75 + strength * 0.5 * light[0, 0, :3]
        np.testing.assert_allclose(np.frombuffer(target.read(), "f4").reshape(scene.shape), scene, atol=1e-5)
    print("RTGI first-frame history, bounce strength and alpha preservation passed")


def main():
    ctx = moderngl.create_standalone_context(require=450)
    ctx.gc_mode = "context_gc"
    check_bounce(ctx)
    comp = shader(ctx, "composite", "#define SCENE_FORMAT rgba8\n#define NATIVE_AO 1")
    temp = shader(ctx, "temporal")
    # Non-multiple workgroup sizes exercise the dispatch bounds at both resolutions.
    depth = np.full((52, 76), 10.0)
    ao = np.full((26, 38), 0.5)
    for scale in (2, 4):
        blue = composite(ctx, comp, depth, ao, scale)
        np.testing.assert_allclose(blue, 128, atol=1)
        np.testing.assert_equal(composite(ctx, comp, depth * 9, ao, scale), 255)
        # Only the foreground occludes. The wall behind it should stay fully lit.
        edge = depth.copy()
        edge[:, 36:] += 2
        mask = np.zeros_like(ao)
        mask[:, :18] = 1
        blue = composite(ctx, comp, edge, mask, scale)
        np.testing.assert_equal(blue[:, :36 // scale], 0)
        np.testing.assert_equal(blue[:, 36 // scale:], 255)
    # The quarter-size target lies between samples. Flipping a thin occluder around
    # the pixel centre must give the same weight on both sides of the silhouette.
    left = np.zeros_like(ao)
    right = np.zeros_like(ao)
    left[:, 16] = 1
    right[:, 21] = 1
    np.testing.assert_equal(composite(ctx, comp, depth, left, 4)[:, 9],
                            composite(ctx, comp, depth, right, 4)[:, 9])
    print("Half and quarter resolution, channel preservation, sky and depth edges passed")
    past = temporal(ctx, temp, depth, ao, np.zeros((*ao.shape, 4))).copy()
    past[:, :, 1] = 9
    stable = temporal(ctx, temp, depth, ao, past)
    np.testing.assert_allclose(stable[:, :, 1], 10, atol=0.001)
    reset = temporal(ctx, temp, depth, ao, past, resume=False)
    np.testing.assert_equal(reset[:, :, 1], 1)
    extended = temporal(ctx, temp, depth, ao, stable, denoise=4)
    np.testing.assert_allclose(extended[:, :, 1], 11, atol=0.001)
    moved = temporal(ctx, temp, depth + 1, ao, past)
    np.testing.assert_equal(moved[:, :, 1], 1)
    # Two surfaces meet at identical depth but face different directions. Reusing
    # the old plane here leaves a trail behind a rotating object.
    slope = depth + np.clip(np.arange(depth.shape[1]) - 39, -3, 3) * 0.75
    tilted = temporal(ctx, temp, slope, ao, past)
    assert tilted[12, 19, 1] == 1, tilted[12, 19]
    # Leave just 10% of the bilinear footprint valid at one pixel.
    past[10, 11, 3] = 0
    weak = temporal(ctx, temp, depth, ao, past, 0.9 * 2 * 10 / 38)
    assert 1 <= weak[10, 10, 1] < 2, weak[10, 10]
    print("Stable history, disocclusion and weak history passed")
    # The last sample on an odd axis sits one pixel from its neighbour. Give
    # it a distinct age to detect interpolation with that neighbour at rest.
    for height, width in ((51, 76), (52, 75), (51, 75), (1, 1)):
        plane = np.full((height, width), 10.0)
        mask = np.full(((height + 1) // 2, (width + 1) // 2), 0.5)
        prior = temporal(ctx, temp, plane, mask, np.zeros((*mask.shape, 4))).copy()
        prior[-1, :, 1] += 3
        prior[:, -1, 1] += 4
        still = temporal(ctx, temp, plane, mask, prior)
        np.testing.assert_allclose(still[:, :, 1], prior[:, :, 1] + 1, atol=0.001)
        # Reproject the corner halfway to its neighbour on each odd axis.
        if width > 1 and width % 2:
            moved = temporal(ctx, temp, plane, mask, prior, shift=-10 / width)
            np.testing.assert_allclose(moved[-1, -1, 1], prior[-1, -2:, 1].mean() + 1, atol=0.001)
        if height > 1 and height % 2:
            moved = temporal(ctx, temp, plane, mask, prior, shift_y=-10 / height)
            np.testing.assert_allclose(moved[-1, -1, 1], prior[-2:, -1, 1].mean() + 1, atol=0.001)
    print("Odd-sized temporal borders passed")
    check_turn(ctx, temp)
    # Project the last sample just outside each edge. Its filter footprint still
    # touches the image, but it must not inherit any of the border's history.
    for flags in range(8):
        for axis, length in enumerate(ao.shape):
            for edge, pixels in ((0, -1.75), (-1, 0.75)):
                offsets = [0.0, 0.0]
                offsets[axis] = pixels * 10 / length
                offscreen = temporal(ctx, temp, depth, ao, past, shift=offsets[1],
                                     shift_y=offsets[0], denoise=flags)
                border = offscreen.take(edge, axis=axis)
                # The neighbourhood start counts as up to two frames.
                assert np.max(border[:, 1]) <= (2 if flags & 2 else 1)
    print("All four borders and eight denoise settings passed")
    check_layers(ctx)
    check_geometry(ctx)
    ctx.release()


if __name__ == "__main__":
    main()
