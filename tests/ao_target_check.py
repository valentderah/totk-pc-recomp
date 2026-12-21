"""Check a gameplay frame dump for a native AO write (requires Pillow).

Run with a replacement AO mode, nonzero strength, debug off and nearby geometry.
Use TOTK_DUMP and TOTK_FEEDBACK=restart. In passes.txt find the SSAO pass's
RGBA8 target 0 and the first sampled texture at that same address. Pass their
PNG paths in that order. The pass dump precedes the compute job, so marked
texels still have blue 254 there. The sampled copy should contain visibility.
"""
import argparse

from PIL import Image


def check(before, after):
    if before.mode != "RGBA" or after.mode != "RGBA" or before.size != after.size:
        raise ValueError("expected two RGBA images of the same size")
    for channel in "RGA":
        if before.getchannel(channel).tobytes() != after.getchannel(channel).tobytes():
            raise ValueError(f"AO changed channel {channel}")
    source = before.getchannel("B").tobytes()
    sampled = after.getchannel("B").tobytes()
    changed = 0
    darkened = 0
    for old, new in zip(source, sampled):
        if old == new:
            continue
        if old != 254:
            raise ValueError("AO changed an unmarked blue value")
        changed += 1
        darkened += new < old
    if not darkened:
        raise ValueError("no marked pixels received occlusion")
    print(f"{changed} of {source.count(254)} marked pixels changed, {darkened} darkened")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target")
    parser.add_argument("sampled")
    args = parser.parse_args()
    with Image.open(args.target) as before, Image.open(args.sampled) as after:
        check(before, after)


if __name__ == "__main__":
    main()
