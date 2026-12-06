"""prompts-live.bin: what the live prompts rewrite in the running game, next to the overlay folder (tools/make_romfs_patches.py
--prompts live writes it beside the folder's manifest.tsv; this module is its writer and its reader): the button guide's
textures of every prompt style, and the action prompt's diamond (its letters and shape) of every style.

The overlay folder romfs-patches-live serves the game's own images (Nt_KeyTexA/B/X/Y/L/ZL_00, Nt_KeyTexLSt_00 and _01 of
timg/__Combined.bntx in the Common archive) and its own diamond (blyt/DoCommand_00.bflyt, the Mals messages); the runtime
shows another style by rewriting the images' bytes in guest memory with the variant of this file, and the diamond's panes
(runtime/prompts_diamond.c). The file is not a RomFS file: manifest.tsv does not list it (runtime/romfs.c overlay_load
reads only the files the manifest names, so an overlay folder may hold any other file beside them).

Layout, little-endian, no padding:
    header   char[4]  magic "TKPL"
             u32      format version, 2 (1 had no diamond section: the runtime reads it, and leaves the diamond alone)
             u32      length of the game version string, then its UTF-8 bytes ("v143")
             u8[32]   SHA-256 of everything after the header (the body below)
    body     u32      variant count V (6: nintendo, xbox, xbox-label, playstation, playstation-xbox, pc, the order of
                      button_icons.LIVE_STYLES; variant 0 is the game's own image)
             u32      texture count T
             T times: u32 name length, then the texture's name in UTF-8 (without the ^ suffix)
                      u32 width, u32 height
                      u32 format id (the bntx's, 0x201 for R8_UNORM)
                      u32 byte size S of one variant's data
                      u8[32] SHA-256 of the bytes the folder's bntx holds for this texture (as stored: the raw
                             block-linear image data the game uploads, not decoded pixels), the same as variant 0's
                      V times: S bytes of the texture's raw data for that variant, in the same layout
             V times (the diamond, version 2): u32 flags (bit 0: the diamond is laid out as an Xbox pad's, as
                      make_romfs_patches.py bflyt_xbox_diamond does), then four u16, the UTF-16 code unit each of the panes
                      T_A_nn, T_B_nn, T_X_nn and T_Y_nn shows: the same letters the style's own folder puts in the layout
                      and the messages (make_romfs_patches.py pane_letters). Variant 0 is A B X Y, the game's own.

python tools/prompts_live.py <prompts-live.bin or its folder> [game version, v143] checks what the runtime's parser checks
and prints a summary."""
import hashlib
import struct
import sys
from pathlib import Path

MAGIC, VERSION, NAME = b'TKPL', 2, 'prompts-live.bin'
SHAPE_XBOX = 1   # flags bit 0 of a variant's diamond
# The limits runtime/prompts_live_file.c (prompts_live_parse, prompts_live_file.h) takes: read() refuses what it refuses
VARIANTS, MAX_TEXTURES, MAX_NAME, MAX_BYTES, MAX_SIDE, MAX_GAME = 6, 16, 63, 1 << 20, 16384, 32


def pack(game_version, textures, variants, diamond):
    """The file's bytes. textures: [(name, width, height, format id, served, data)] where served is the texture's bytes
    in the folder's bntx and data the list of the `variants` raw images, variant 0 being served itself. diamond: one
    (xbox shape, letters) per variant, letters the characters of the panes of A, B, X and Y."""
    assert len(diamond) == variants, 'one diamond per variant'
    body = struct.pack('<II', variants, len(textures))
    for name, width, height, fmt, served, data in textures:
        assert len(data) == variants and data[0] == served and len({len(d) for d in data}) == 1, name
        raw = name.encode()
        body += struct.pack('<I', len(raw)) + raw + struct.pack('<4I', width, height, fmt, len(served))
        body += hashlib.sha256(served).digest() + b''.join(data)
    for shape, letters in diamond:
        # one UTF-16 code unit per pane, as read() and runtime/prompts_live_file.c take it: no NUL, no surrogate half
        assert len(letters) == 4 and all(len(c) == 1 and 0 < ord(c) < 0x10000 and not 0xD800 <= ord(c) < 0xE000
                                         for c in letters), letters
        body += struct.pack('<I4H', SHAPE_XBOX if shape else 0, *(ord(c) for c in letters))
    version = game_version.encode()
    return MAGIC + struct.pack('<II', VERSION, len(version)) + version + hashlib.sha256(body).digest() + body


def read(data, game):
    """(game version, variants, textures, diamond): textures is [dict(name, width, height, format, size, sha256, data)]
    with the raw image of each variant in data; diamond is [(xbox shape, letters)] per variant, None for a version 1 file.
    game is the game version the file must be for ("v143"). Raises ValueError for what runtime/prompts_live_file.c
    refuses: another magic, version or game version, a wrong hash, a variant or texture count, a name, size or letter
    out of range, a file cut short or with bytes left over."""
    def take(at, size):
        if at + size > len(data):
            raise ValueError('the file ends early')
        return data[at:at + size], at + size

    def number(at):
        raw, at = take(at, 4)
        return struct.unpack('<I', raw)[0], at
    magic, at = take(0, 4)
    if magic != MAGIC:
        raise ValueError(f'magic {magic!r}, not {MAGIC!r}')
    version, at = number(at)
    if version not in (1, VERSION):
        raise ValueError(f'format version {version}, not 1 or {VERSION}')
    length, at = number(at)
    if not 1 <= length <= MAX_GAME:
        raise ValueError('game version string out of range')
    made_for, at = take(at, length)
    if made_for != game.encode():
        raise ValueError(f'made for game version {made_for.decode(errors="replace")}, not {game}')
    digest, at = take(at, 32)
    if hashlib.sha256(data[at:]).digest() != digest:
        raise ValueError('the SHA-256 of the body does not match the header')
    variants, at = number(at)
    count, at = number(at)
    if variants != VARIANTS:
        raise ValueError(f'{variants} variants, not {VARIANTS}')
    if not 1 <= count <= MAX_TEXTURES:
        raise ValueError(f'{count} textures, 1 to {MAX_TEXTURES} allowed')
    textures = []
    for _ in range(count):
        length, at = number(at)
        if not 1 <= length <= MAX_NAME:
            raise ValueError('texture name out of range')
        name, at = take(at, length)
        if b'\0' in name:
            raise ValueError('texture name holds a NUL')
        name = name.decode(errors='backslashreplace')   # the C parser takes any bytes but NUL, so a name is not always UTF-8
        width, at = number(at)
        height, at = number(at)
        fmt, at = number(at)
        size, at = number(at)
        if not (0 < width <= MAX_SIDE and 0 < height <= MAX_SIDE and 0 < size <= MAX_BYTES):
            raise ValueError(f'{name}: size out of range ({width}x{height}, {size} bytes)')
        served, at = take(at, 32)
        images = []
        for _ in range(variants):
            image, at = take(at, size)
            images.append(image)
        if hashlib.sha256(images[0]).digest() != served:
            raise ValueError(f'{name}: variant 0 does not match the SHA-256 of the bytes the folder serves')
        textures.append(dict(name=name, width=width, height=height, format=fmt, size=size, sha256=served.hex(),
                             data=images))
    diamond = None
    if version >= 2:
        diamond = []
        for _ in range(variants):
            raw, at = take(at, 12)
            flags, *letters = struct.unpack('<I4H', raw)
            if flags & ~SHAPE_XBOX:
                raise ValueError(f'diamond flags {flags:#x}')
            if any(c == 0 or 0xD800 <= c < 0xE000 for c in letters):   # not one character of a pane's text
                raise ValueError(f'diamond letters {letters}')
            diamond.append((bool(flags & SHAPE_XBOX), ''.join(map(chr, letters))))
    if at != len(data):
        raise ValueError(f'{len(data) - at} bytes after the last {"diamond" if diamond else "texture"}')
    return game, variants, textures, diamond


if __name__ == '__main__':
    path = Path(sys.argv[1]) if len(sys.argv) in (2, 3) else None
    if path is None:
        raise SystemExit('python tools/prompts_live.py <prompts-live.bin or its folder> [game version, v143]')
    path = path / NAME if path.is_dir() else path
    try:
        game, variants, textures, diamond = read(path.read_bytes(), sys.argv[2] if len(sys.argv) == 3 else 'v143')
    except (OSError, ValueError) as e:
        raise SystemExit(f'{path}: {e}')
    print(f'{path}: {path.stat().st_size} bytes, game {game}, {variants} variants, {len(textures)} textures')
    for t in textures:
        print(f'  {t["name"]}: {t["width"]}x{t["height"]}, format {t["format"]:#x}, {t["size"]} bytes per variant, '
              f'SHA-256 {t["sha256"][:16]}..., distinct variants {len({bytes(d) for d in t["data"]})}')
    for v, d in enumerate(diamond or ()):
        # code points, not the characters: a console without UTF-8 cannot print the shapes
        print(f'  diamond {v}: letters {" ".join(f"U+{ord(c):04X}" for c in d[1])}, {"Xbox" if d[0] else "Switch"} shape')
    if diamond is None:
        print('  no diamond section (format version 1)')
