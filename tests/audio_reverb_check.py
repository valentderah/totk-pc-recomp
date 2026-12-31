"""Unit tests for 5.1 surround early-reflection routing and center write in audio_reverb.c."""
import argparse
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_reverb.h"
static void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }
#include "reverb.inc"

static void test_center_overwrite_and_inplace(void) {
    Reverb3dParam p = {
        .sample_rate = 48000,
        .channels = 6,
        .decay_time = 1.0f,
        .hf_decay_ratio = 1.0f,
        .hf_reference = 5000.0f,
        .room_gain = 0.0f,
        .reflections_gain = 0.0f,
        .reverb_gain = -12000.0f,
        .reflection_delay = 0.0f,
        .reverb_delay = 0.0f,
        .density = 50.0f,
        .diffusion = 50.0f,
        .dry_gain = 0.25f,
    };

    Reverb3d *r = audio_reverb_create(&p);
    assert(r);
    float in[6][8] = {0}, out[6][8];
    for (int c = 0; c < 6; c++) {
        for (int k = 0; k < 8; k++) out[c][k] = 7.5f;
    }
    in[4][0] = 2.0f;
    float *pin[6] = {in[0], in[1], in[2], in[3], in[4], in[5]};
    float *pout[6] = {out[0], out[1], out[2], out[3], out[4], out[5]};
    audio_reverb_process(r, pin, pout, 8);
    assert(fabsf(out[4][0] - 0.5f) < 1e-4f);
    audio_reverb_free(r);

    float io[6][8];
    for (int c = 0; c < 6; c++) {
        for (int k = 0; k < 8; k++) io[c][k] = 4.0f;
    }
    float *pio[6] = {io[0], io[1], io[2], io[3], io[4], io[5]};
    Reverb3d *r_io = audio_reverb_create(&p);
    assert(r_io);
    audio_reverb_process(r_io, pio, pio, 1);
    assert(fabsf(io[4][0] - 1.0f) < 1e-4f);
    audio_reverb_free(r_io);
}

static void test_surround_tap_routing_and_lfe(void) {
    const int map[20] = {4, 0, 0, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 0, 0, 0, 0, 3, 3, 3};
    Reverb3dParam p = {
        .sample_rate = 48000,
        .channels = 6,
        .decay_time = 1.0f,
        .hf_decay_ratio = 1.0f,
        .hf_reference = 5000.0f,
        .room_gain = 0.0f,
        .reflections_gain = 0.0f,
        .reverb_gain = -12000.0f,
        .reflection_delay = 0.0f,
        .reverb_delay = 0.0f,
        .density = 50.0f,
        .diffusion = 50.0f,
        .dry_gain = 0.0f,
    };

    for (int tap = 0; tap < 20; tap++) {
        Reverb3d *r = audio_reverb_create(&p);
        assert(r);
        for (int i = 0; i < 20; i++) r->early_time[i] = 2;
        r->early_time[tap] = 1;
        unsigned pos = (r->pre.write + r->pre.cap - 1) % (r->pre.cap + 1);
        r->pre.data[pos] = 1.0f;

        float input[6] = {0}, output[6] = {0};
        float *in[6], *out[6];
        for (int c = 0; c < 6; c++) {
            in[c] = &input[c];
            out[c] = &output[c];
        }
        audio_reverb_process(r, in, out, 1);

        for (int c = 0; c < 6; c++) {
            float want = (c == map[tap] || c == 5) ? early_gains[tap] : 0.0f;
            assert(fabsf(output[c] - want) < 1e-5f);
        }
        audio_reverb_free(r);
    }
}

int main(void) {
    test_center_overwrite_and_inplace();
    test_surround_tap_routing_and_lfe();
    puts("audio_reverb surround checks passed");
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = ap.parse_args()

    src_text = (ROOT / "runtime/audio_reverb.c").read_text(encoding="utf-8")
    hdr_text = (ROOT / "runtime/audio_reverb.h").read_text(encoding="utf-8")
    reverb_inc = src_text[src_text.index("typedef struct { float *data;") :]

    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="audio-reverb-check-", dir=ROOT / "build") as tmp:
        d = Path(tmp)
        (d / "audio_reverb.h").write_text(hdr_text, encoding="utf-8")
        (d / "reverb.inc").write_text(reverb_inc, encoding="utf-8")
        c_path, exe_path = d / "test_audio_reverb.c", d / "test_audio_reverb.exe"
        c_path.write_text(HARNESS, encoding="utf-8")
        cmd = [args.cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(d), str(c_path), "-o", str(exe_path)]
        if os.name != "nt":
            cmd.append("-lm")
        subprocess.run(cmd, check=True)
        subprocess.run([str(exe_path)], check=True)


if __name__ == "__main__":
    main()
