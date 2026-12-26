"""Exercise the HDR FSR output matcher using small instruction streams, without game files."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile


def compile_matcher(path, cc, folder):
    text = path.read_text(encoding='utf-8')
    code = text[text.index('enum { SPV_OP_NAME'):text.index('void vk_hdr_shader_swap(')]
    source = folder / 'matcher.c'
    source.write_text('#include <stdint.h>\n#include <string.h>\n#include <stdlib.h>\n' + code + """
#include <stdio.h>
int main(void) {
    uint32_t w[512];
    uint64_t n = 0;
    while (n < 512 && scanf("%u", &w[n]) == 1) n++;
    if (n < 5) return 1;
    int count = fsr_unclamp(w, &n);
    printf("%d", count);
    for (uint64_t i = 0; i < n; i++) printf(" %u", w[i]);
    return 0;
}
""", encoding='utf-8')
    exe = folder / ('matcher.exe' if os.name == 'nt' else 'matcher')
    subprocess.run([cc, str(source), '-o', str(exe)], check=True)
    return exe


def ins(op, *args):
    return [(len(args) + 1) << 16 | op, *args]


def stream(scale, reverse, changed=False):
    w = [0x07230203, 0x10000, 0, 100, 0]
    w += ins(11, 1, *struct.unpack('<4I', b'GLSL.std.450\0\0\0\0'))
    w += ins(5, 2, *struct.unpack('<3I', b'fp_t_tcb_8\0\0'))
    w += ins(22, 3, 32)
    for ident, bits in enumerate((0, 0x3f800000, 0x7ef07ebb, 0x7ef19fff, 0x40600000, 0x40800000, 0x40000000), 4):
        w += ins(43, 3, ident, bits)
    w += ins(59, 11, 12, 3)
    w += ins(12, 3, 13, 1, 43, 4, 4, 5)  # internal filter weight
    w += ins(133, 3, 14, 13, 8)          # scaled but never stored
    for i in range(3):
        val = 20 + i
        w += ins(12, 3, val, 1, 40, 14, 4) if changed else ins(12, 3, val, 1, 43, 14, 4, 5)
        if scale:
            w += ins(133, 3, val + 10, *((scale, val) if reverse else (val, scale)))
            val += 10
        w += ins(62, 12, val)
    return w


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check = compile_matcher(Path(__file__).resolve().parents[1] / 'runtime/vk_hdr.c', args.cc, Path(tmp))
        for scale in (0, 8, 9, 10):
            for reverse in (False, True):
                words = stream(scale, reverse)
                result = subprocess.check_output([check], input=' '.join(map(str, words)), text=True)
                count, *actual = map(int, result.split())
                assert count == (-1 if scale == 10 else 3), (scale, reverse, count)
                assert actual == stream(scale, reverse, scale != 10)
    print('HDR FSR: direct, 3.5x, 4x, both operand orders, internal weights and unrelated 2x passed')


if __name__ == '__main__':
    main()
