"""A small ASTC 4x4 LDR encoder for flat greyscale drawings with alpha (the live prompts' controller pictures,
tools/controller_art.py): every block in one mode, so the encoder is a few lines and its output exact to check.

Mode: one partition, colour endpoint mode 4 (LDR luminance + alpha, direct), dual plane (alpha has weights of its own:
a drawing's opaque greys meet its transparent background, which one set of weights cannot follow), a 4 x 4 weight grid
of 2-bit weights per plane. Block mode 0x442: R = 0b100 (range 0..3), A = 2, B = 0, the 4 x 4 layout, D = 1. That
leaves 128 - 17 (mode, partitions, CEM) - 2 (colour component selector) - 64 (weights) = 45 bits for the four
endpoint values, which a decoder reads as 8 bits each (the largest range; ASTC specification, "Color Endpoint
Decoding"). runtime/tex_astc.c astc_decode_block decodes it; tests/astc_encode_test.py checks the two agree.
"""

MODE = 0x442          # 2D block mode: 4 x 4 grid, weight range 0..3, dual plane
CEM_LUM_ALPHA = 4
WEIGHTS = (0, 21, 43, 64)   # the four weights after unquantization (2 bits replicated to 6, +1 above 32)


def _nearest(value, lo, hi):
    """The weight (0..3) whose interpolation of lo..hi is nearest value."""
    best, best_err = 0, None
    for i, w in enumerate(WEIGHTS):
        err = abs(lo + (hi - lo) * w / 64 - value)
        if best_err is None or err < best_err:
            best, best_err = i, err
    return best


def encode_block(lum, alpha):
    """16 bytes of one block from 16 luminance and 16 alpha values (row-major texels). The luminance endpoints span the
    texels that are not transparent: a transparent texel's luminance is never seen."""
    seen = [lum[i] for i in range(16) if alpha[i] > 0] or [0]
    l0, l1, a0, a1 = min(seen), max(seen), min(alpha), max(alpha)
    bits = MODE | (0 << 11) | (CEM_LUM_ALPHA << 13)
    for k, v in enumerate((l0, l1, a0, a1)):          # the endpoint values, 8 bits each from bit 17
        bits |= (v & 0xff) << (17 + 8 * k)
    bits |= 3 << 62                                    # colour component selector, below the 64 weight bits: alpha
    stream = 0
    for i in range(16):                                # weights interleaved by texel: plane 0 (luminance), plane 1
        stream |= _nearest(lum[i], l0, l1) << (4 * i)
        stream |= _nearest(alpha[i], a0, a1) << (4 * i + 2)
    for k in range(64):                                # the weight stream runs down from the top bit
        if stream >> k & 1:
            bits |= 1 << (127 - k)
    return bits.to_bytes(16, 'little')


def encode_image(rgba, width, height):
    """ASTC 4x4 blocks, row-major, of an RGBA8 image (bytes, rows top down) whose colour is grey (R is taken as the
    luminance). Texels past the edge repeat the edge."""
    out = bytearray()
    for by in range(0, height, 4):
        for bx in range(0, width, 4):
            lum, alpha = [], []
            for y in range(by, by + 4):
                for x in range(bx, bx + 4):
                    p = (min(y, height - 1) * width + min(x, width - 1)) * 4
                    lum.append(rgba[p]), alpha.append(rgba[p + 3])
            out += encode_block(lum, alpha)
    return bytes(out)
