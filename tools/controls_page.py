"""The Controls page (pause menu, System, Basic Controls) for another device's drawing (tools/controller_art.py), for
make_romfs_patches.py --prompts live: its callout lines moved to the device's controls, and the controller's shadow
redrawn from the device's outline.

The page is blyt/PaSystemController_00.bflyt of the Common layout archive. Each line is a chain of picture panes: from
the label's edge (P_Line<X>_00, mirrored for the right-hand labels) a horizontal segment (P_Horizon<X>, as wide as the
run), a vertical one at its end (P_Verti<X>, its height the rise or drop) and a dot (P_Circle<X>) or, for the d-pad and
the face buttons, a diamond window around them (W_Circle<X>). The controller types' places come from the page's
Pattern animation (anim/PaSystemController_00_Pattern.bflan: frame 0 the console, 1 the Joy-Con grip, 2 the Pro
Controller): every key of those values is set to the device's, whatever type the game shows. A child pane's position
is relative to its parent's origin (the pane's base position), so a line's run starts at its label's edge.

The picture (Pa_Controller_00, the part PaController_00 with P_Controller_00) sits at page (texel x - 291, 121 - texel
y): measured on a 1.4.3 screenshot against the lines (the left stick's and the right stick's dots on the Pro
Controller's sticks), 22 units lower than its panes' positions say.
"""
import math
import struct

PAGE = 'blyt/PaSystemController_00.bflyt'
PATTERN = 'anim/PaSystemController_00_Pattern.bflan'
SHADOWS = ('ControllerSh_Pro', 'ControllerSh_Grip', 'ControllerSh_Console')


def picture_to_page(x, y):
    return x - 291.0, 121.0 - y


# kind: 'down' (a shoulder: the vertical drops to the dot), 'up' (a stick: it rises), 'window' (the d-pad, the face
# buttons: it rises to a diamond around them), 'side' (Minus, Plus: the dot at the run's end, a short drop to it)
LINES = {
    'ZL': ('down', 'P_HorizonZL_00', 'P_VertiZL_00', 'P_CircleZL_00'),
    'ZR': ('down', 'P_HorizonZR_00', 'P_VertiZR_00', 'P_CircleZR_00'),
    'L': ('down', 'P_HorizonL_00', 'P_VertiL_00', 'P_CircleL_00'),
    'R': ('down', 'P_HorizonR_00', 'P_VertiR_00', 'P_CircleR_00'),
    'LStick': ('up', 'P_HorizonLStick_00', 'P_VertiLStick_00', 'P_CircleLStick_00'),
    'RStick': ('up', 'P_HorizonRStick_00', 'P_VertiRStick_00', 'P_CircleRStick_00'),
    'CrossKey': ('window', 'P_HorizonCrossKey_00', 'P_VertiLCrossKey_00', 'W_CircleCrossKey_00'),
    'ABXY': ('window', 'P_HorizonABXY_00', 'P_VertiLABXY_00', 'W_CircleABXY_00'),
    'Minus': ('side', 'P_HorizonMinus_00', 'P_VertiMinus_00', 'P_CircleMinus_00'),
    'Plus': ('side', 'P_HorizonPlus_00', 'P_VertiPlus_00', 'P_CirclePlus_00'),
}
TRANS_X, TRANS_Y, SIZE_W, SIZE_H = 0, 1, 8, 9   # FLPA targets
# How far a line reaches past the point a diamond's sharp corner would be at: the frame's corners are rounded, by the
# same amount at every size (the game's own lines, for all three controller types: 9.3 to 9.8)
CORNER = 9.5


def flyt_panes(flyt):
    """name -> dict(at, parent, tx, ty, sx, w, h) of the panes of a BFLYT (bytes)."""
    assert flyt[:4] == b'FLYT'
    pos, stack, last, out = struct.unpack_from('<H', flyt, 6)[0], [], None, {}
    while pos + 8 <= len(flyt):
        magic, size = flyt[pos:pos + 4], struct.unpack_from('<I', flyt, pos + 4)[0]
        if magic == b'pas1':
            stack.append(last)
        elif magic == b'pae1':
            stack.pop()
        elif magic in (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1'):
            name = flyt[pos + 12:pos + 36].split(b'\0')[0].decode()
            tx, ty = struct.unpack_from('<ff', flyt, pos + 0x2c)
            sx = struct.unpack_from('<f', flyt, pos + 0x44)[0]
            w, h = struct.unpack_from('<ff', flyt, pos + 0x4c)
            out[name] = dict(at=pos, parent=stack[-1] if stack else None, tx=tx, ty=ty, sx=sx, w=w, h=h)
            last = name
        if not size:
            break
        pos += size
    return out


def flan_keys(flan):
    """(pane, FLPA target) -> offsets of its keys' values in a BFLAN (bytes)."""
    assert flan[:4] == b'FLAN'
    pos, out = struct.unpack_from('<H', flan, 6)[0], {}
    while pos + 8 <= len(flan):
        magic, size = flan[pos:pos + 4], struct.unpack_from('<I', flan, pos + 4)[0]
        if magic == b'pai1':
            n, table = struct.unpack_from('<H', flan, pos + 0xe)[0], struct.unpack_from('<I', flan, pos + 0x10)[0]
            for e in range(n):
                eo = pos + struct.unpack_from('<I', flan, pos + table + 4 * e)[0]
                name = flan[eo:eo + 28].split(b'\0')[0].decode()
                for t in range(flan[eo + 28]):
                    to = eo + struct.unpack_from('<I', flan, eo + 32 + 4 * t)[0]
                    if flan[to:to + 4] != b'FLPA':
                        continue
                    for k in range(flan[to + 4]):
                        io = to + struct.unpack_from('<I', flan, to + 8 + 4 * k)[0]
                        target, kind, keys = flan[io + 1], flan[io + 2], struct.unpack_from('<H', flan, io + 4)[0]
                        stride = 12 if kind == 2 else 8
                        out[(name, target)] = [io + 0xc + stride * q + 4 for q in range(keys)]
        if not size:
            break
        pos += size
    return out


class Page:
    """The page's panes with the Pattern animation's last frame (the Pro Controller's places) over them."""

    def __init__(self, flyt, flan):
        self.flyt, self.flan = bytearray(flyt), bytearray(flan)
        self.panes, self.keys = flyt_panes(flyt), flan_keys(flan)

    def value(self, pane, target):
        offsets = self.keys.get((pane, target))
        if offsets:
            return struct.unpack_from('<f', self.flan, offsets[-1])[0]
        p = self.panes[pane]
        return {TRANS_X: p['tx'], TRANS_Y: p['ty'], SIZE_W: p['w'], SIZE_H: p['h']}[target]

    def set(self, pane, target, v):
        """Every key of pane's target to v, and the pane's own value (what an unanimated layout shows)."""
        for at in self.keys.get((pane, target), ()):
            struct.pack_into('<f', self.flan, at, v)
        at = self.panes[pane]['at'] + {TRANS_X: 0x2c, TRANS_Y: 0x30, SIZE_W: 0x4c, SIZE_H: 0x50}[target]
        struct.pack_into('<f', self.flyt, at, v)

    def origin(self, pane):
        """(x, y) of pane's origin on the page and the direction its children's x runs (-1 under a mirrored pane)."""
        chain, n = [], pane
        while n and n != 'RootPane':
            chain.append(n)
            n = self.panes[n]['parent']
        x = y = 0.0
        direction = 1.0
        for n in reversed(chain):
            x += direction * self.value(n, TRANS_X)
            y += self.value(n, TRANS_Y)
            direction *= math.copysign(1, self.panes[n]['sx'])
        return x, y, direction

    def retarget(self, line, tx, ty, size=None):
        """Line `line` (LINES) ending on page point (tx, ty); size: the diamond's for a window line."""
        kind, horizon, verti, end = LINES[line]
        hx, hy, d = self.origin(horizon)
        run = max((tx - hx) * d, 12.0)
        self.set(horizon, SIZE_W, run)
        if kind == 'side':   # the run at the label's height to the control's x, down to the dot on the control (the
            top = hy + 1.5   # vertical's x animated by free_verticals; the dot's origin is its left edge)
            gap = top - ty - 6
            if gap < 0:      # (the control at the label's height or above it: the dot on the run)
                self.set(end, TRANS_X, run - 6), self.set(end, TRANS_Y, ty - hy), self.set(verti, SIZE_H, 0.0)
                return
            self.set(verti, TRANS_X, run), self.set(verti, SIZE_H, gap + 2)
            self.set(end, TRANS_X, run - 6), self.set(end, TRANS_Y, -gap)
            return
        self.set(verti, TRANS_X, run)
        if kind == 'down':   # the vertical hangs from the run, the dot under it (as the Pro Controller's: 2 apart)
            top = hy + 1.5
            gap = top - ty - 6
            if gap < 0:
                self.set(horizon, TRANS_Y, self.value(horizon, TRANS_Y) - gap)
                gap = 0.0
            self.set(verti, SIZE_H, gap + 2), self.set(end, TRANS_Y, -gap)
        elif kind == 'up':   # the vertical stands on the run, the dot on it
            base = hy - 1.5
            rise = ty - base - 6
            if rise < 0:
                self.set(horizon, TRANS_Y, self.value(horizon, TRANS_Y) + rise)
                rise = 0.0
            self.set(verti, SIZE_H, rise), self.set(end, TRANS_Y, rise)
        else:                # the vertical stands on the run, up to the diamond's rounded corner; the diamond (a window
            base = hy - 1.5  # turned 45 degrees about its bottom centre) centred on the controls
            rise = ty - 0.707 * size + CORNER - base
            if rise < 8:
                self.set(horizon, TRANS_Y, self.value(horizon, TRANS_Y) + rise - 8)
                base += rise - 8
                rise = 8.0
            self.set(verti, SIZE_H, rise)
            self.set(end, TRANS_X, 0.354 * size), self.set(end, TRANS_Y, ty - base - 0.354 * size)
            self.set(end, SIZE_W, size), self.set(end, SIZE_H, size)


def free_verticals(flyt, flan):
    """(BFLYT, BFLAN) the layout and the Pattern animation with the Minus and Plus lines' verticals' x animated (the
    layout's own place in every key, so the game's drawing is as it was), for the devices' lines to drop where their
    controls are while the game runs: the game builds the page once, so only an animation can move a pane later. The
    animation keeps its size, and a pane's x gets an entry of its own (a second curve of the same kind in a pane's
    entry is not drawn): the entry of P_LineLStick_00's y (one key, the layout's own 0) becomes P_VertiPlus_00's x,
    and Pa_Controller_00's y (the picture's place for each controller type) becomes P_VertiMinus_00's x, the picture
    at the Pro Controller's place (the frame the game shows) in the layout instead."""
    flan, flyt = bytearray(flan), bytearray(flyt)
    panes = flyt_panes(flyt)
    assert panes['P_LineLStick_00']['ty'] == 0.0
    renames = {'P_LineLStick_00': 'P_VertiPlus_00', 'Pa_Controller_00': 'P_VertiMinus_00'}
    pos, done = struct.unpack_from('<H', flan, 6)[0], set()
    while pos + 8 <= len(flan):
        magic, size = flan[pos:pos + 4], struct.unpack_from('<I', flan, pos + 4)[0]
        if magic == b'pai1':
            n, table = struct.unpack_from('<H', flan, pos + 0xe)[0], struct.unpack_from('<I', flan, pos + 0x10)[0]
            for e in range(n):
                eo = pos + struct.unpack_from('<I', flan, pos + table + 4 * e)[0]
                name = flan[eo:eo + 28].split(b'\0')[0].decode()
                if name not in renames:
                    continue
                to = eo + struct.unpack_from('<I', flan, eo + 32)[0]
                io = to + struct.unpack_from('<I', flan, to + 8)[0]
                assert flan[eo + 28] == 1 and flan[to:to + 4] == b'FLPA' and flan[to + 4] == 1, name
                assert flan[io + 1] == TRANS_Y, name
                keys = struct.unpack_from('<H', flan, io + 4)[0]
                stride = 12 if flan[io + 2] == 2 else 8
                if name == 'Pa_Controller_00':   # the picture where the Pro Controller's frame (the last key) has it
                    last = struct.unpack_from('<f', flan, io + 0xc + stride * (keys - 1) + 4)[0]
                    struct.pack_into('<f', flyt, panes[name]['at'] + 0x30, last)
                new = renames[name]
                flan[eo:eo + 28] = new.encode().ljust(28, b'\0')
                flan[io + 1] = TRANS_X
                for q in range(keys):
                    struct.pack_into('<f', flan, io + 0xc + stride * q + 4, panes[new]['tx'])
                done.add(new)
        if not size:
            break
        pos += size
    assert done == set(renames.values()), done
    return bytes(flyt), bytes(flan)


def page_for(flyt, flan, places, sizes):
    """(BFLYT, BFLAN) of the page with every line moved to places (control -> picture texel x, y; sizes: the d-pad's
    and the face buttons' diamond sizes, in page units)."""
    page = Page(flyt, flan)
    for line in LINES:
        tx, ty = picture_to_page(*places[line])
        page.retarget(line, tx, ty, sizes.get(line))
    return bytes(page.flyt), bytes(page.flan)


# ---- the shadow: ControllerSh_<type>, BC4, the left half of the controller's outline blurred (the pane mirrors it
# for the right half), at the picture's scale: shadow texel (x, y) under picture texel (x - 24, y - 10)
SHADOW_W, SHADOW_H, SHADOW_BLUR = 314, 360, 9


def shadow(rgba, width, height):
    """The shadow (one byte a texel, SHADOW_W x SHADOW_H) of a picture: its alpha, blurred (three box passes)."""
    mask = [0.0] * (SHADOW_W * SHADOW_H)
    for y in range(SHADOW_H):
        py = y - 10
        for x in range(SHADOW_W):
            px = x - 24
            if 0 <= px < width and 0 <= py < height:
                mask[y * SHADOW_W + x] = rgba[(py * width + px) * 4 + 3] / 255.0
    for _ in range(3):
        mask = _box(mask, SHADOW_W, SHADOW_H, SHADOW_BLUR, 1)
        mask = _box(mask, SHADOW_W, SHADOW_H, SHADOW_BLUR, SHADOW_W)
    return bytes(min(255, round(v * 255)) for v in mask)


def _box(src, w, h, r, step):
    """A box blur of radius r along x (step 1) or y (step w), edges clamped."""
    out = [0.0] * len(src)
    n = w if step == 1 else h
    lines = h if step == 1 else w
    for line in range(lines):
        base = line * w if step == 1 else line
        acc = sum(src[base + min(max(i, 0), n - 1) * step] for i in range(-r, r + 1))
        for i in range(n):
            out[base + i * step] = acc / (2 * r + 1)
            acc += src[base + min(i + r + 1, n - 1) * step] - src[base + max(i - r, 0) * step]
    return out


def bc4(gray, width, height):
    """BC4 blocks, row-major, of a one-byte-a-texel image: each block's darkest and lightest texels as its endpoints
    (the eight-value form, the lighter first), every texel the nearest of the eight values."""
    out = bytearray()
    for by in range(0, height, 4):
        for bx in range(0, width, 4):
            texels = [gray[min(y, height - 1) * width + min(x, width - 1)]
                      for y in range(by, by + 4) for x in range(bx, bx + 4)]
            hi, lo = max(texels), min(texels)
            if hi == lo:
                out += bytes((hi, lo)) + bytes(6)
                continue
            values = [hi, lo] + [((7 - i) * hi + i * lo) // 7 for i in range(1, 7)]
            bits = 0
            for k, t in enumerate(texels):
                bits |= min(range(8), key=lambda i: abs(values[i] - t)) << (3 * k)
            out += bytes((hi, lo)) + bits.to_bytes(6, 'little')
    return bytes(out)


# ---- the keyboard's page, which the game draws as the bindings change (runtime/ov_controls.c): what it needs of the
# page, measured here. Per line: its kind, its run's start and direction, the Horizon's height there, and the places
# in the Pattern animation of each value it sets (offsets from the animation's start); the label rows of the face
# buttons (the A, B, X and Y rows split the box evenly, top to bottom: the alignment pane lays them out, so their own
# positions do not say it).
KINDS = {'down': 0, 'up': 1, 'window': 2, 'side': 3}
LINE_ORDER = ('ZL', 'ZR', 'L', 'R', 'LStick', 'RStick', 'CrossKey', 'ABXY', 'Minus', 'Plus')
VALUES = (('h', SIZE_W), ('h', TRANS_Y), ('v', TRANS_X), ('v', SIZE_H), ('e', TRANS_X), ('e', TRANS_Y),
          ('e', SIZE_W), ('e', SIZE_H))
MAX_KEYS = 6


def lines_section(flyt, flan):
    """The lines' table: per LINE_ORDER line '<BffffB' (kind, direction, run start x, y, the Horizon's height) and for
    each of VALUES a count and MAX_KEYS offsets ('<B6I')."""
    page = Page(flyt, flan)
    out = bytearray()
    for line in LINE_ORDER:
        kind, horizon, verti, end = LINES[line]
        hx, hy, d = page.origin(horizon)
        out += struct.pack('<Bffff', KINDS[kind], d, hx, hy, page.value(horizon, TRANS_Y))
        names = {'h': horizon, 'v': verti, 'e': end}
        for which, target in VALUES:
            offsets = page.keys.get((names[which], target), [])[:MAX_KEYS]
            out += struct.pack('<B6I', len(offsets), *(offsets + [0] * (MAX_KEYS - len(offsets))))
    box_x, box_y, _ = page.origin('P_LineABXY_00')
    height = page.panes['P_LineABXY_00']['h']
    rows = [box_y + height * (1.5 - i) / 4 for i in range(4)]   # A, B, X, Y
    out += struct.pack('<5f', box_x, *rows)
    return bytes(out)


# ---- controls.bin (runtime/prompts_controls.c, whose header comment is the format's documentation)
CONTROLS_VERSION = 4
TEX_PICTURE, TEX_SHADOW = 9, 10   # runtime/prompts_controls.h PC_TEX_PICTURE, PC_TEX_SHADOW


def controls_bin(archive_size, slots, pat_at, pat_size, sets, keyboard, lines, tips, tip_sets, textures, xbox_tip_sets=None):
    """The blob, from: the Common archive's size; slots [(archive offset, kind)]; the Pattern animation's offset and
    size in the archive; sets [(picture storage, shadow storage, Pattern bytes)], the game's own first; keyboard
    (picture width in blocks, height in blocks, block height, luminance+alpha picture, its shadow storage, key boxes
    [(x0, y0, x1, y1)] by key id, the mouse's box); lines (lines_section's bytes); tips [(offset, size)] of the tips'
    animations in the archive; tip_sets one list of the tips' animations per set and the keyboard's last; textures
    [(kind, FNV-1a 64 of that texture's storage as the archive holds it)]; xbox_tip_sets (optional) one list of the
    tips' animations per set (not the keyboard's) for the Xbox pad layout, written as a last section 'TKXL', u32 sets,
    then those animations. The section is optional, so the file's version stays: a loader that knows it reads it,
    and a file without it loads as before."""
    pic_size, sh_size = len(sets[0][0]), len(sets[0][1])
    out = bytearray(b'TKCP') + struct.pack('<8I', CONTROLS_VERSION, archive_size, len(slots), pat_at, pat_size,
                                           pic_size, sh_size, len(sets))
    for offset, kind in slots:
        out += struct.pack('<II', offset, kind)
    for picture, shadow, pattern in sets:
        assert (len(picture), len(shadow), len(pattern)) == (pic_size, sh_size, pat_size)
        out += picture + shadow + pattern
    bw, bh, block, la, shadow, boxes, mouse = keyboard
    assert len(shadow) == sh_size
    out += struct.pack('<4I', bw, bh, block, len(boxes)) + la + shadow
    for box in boxes:
        out += struct.pack('<4h', *(round(v) for v in box))
    out += struct.pack('<4h', *(round(v) for v in mouse))
    out += lines
    out += b'TKAG' + struct.pack('<I', len(tips))
    for offset, size in tips:
        out += struct.pack('<II', offset, size)
    assert len(tip_sets) == len(sets) + 1
    for anims in tip_sets:
        assert [len(a) for a in anims] == [size for _, size in tips]
        out += b''.join(anims)
    out += b'TKTX' + struct.pack('<I', len(textures))
    for kind, digest in textures:
        out += struct.pack('<IIQ', kind, 0, digest)
    if xbox_tip_sets is not None:
        assert len(xbox_tip_sets) == len(sets)
        out += b'TKXL' + struct.pack('<I', len(xbox_tip_sets))
        for anims in xbox_tip_sets:
            assert [len(a) for a in anims] == [size for _, size in tips]
            out += b''.join(anims)
    return bytes(out)
