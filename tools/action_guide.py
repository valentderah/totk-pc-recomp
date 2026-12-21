"""The Special Controls tips (pause menu, System, Special Controls) for another device's drawing
(tools/controller_art.py), for make_romfs_patches.py --prompts live: each tip's callout circles moved onto the device's
controls, their lines turned and sized to still reach their labels, and the angled Switch pictures some tips use (with
the shoulder buttons outlined) replaced by the device's front drawing.

The page is blyt/PaActionGuide_00.bflyt of the Common layout archive; each controller type has a Pattern animation
whose frames are the tips: anim/PaActionGuide_00_PatternA.bflan for the console, B for the Joy-Con grip, C for the Pro
Controller. A callout is a circle (N_Guide<n>L_<i>, under N_GuideText_00 / N_CapGuideAll_00: 70 units below the page's
N_InOut_00) on an alignment pane turned to the label (A_Guide<n>LAlign_<i>, rz) with the line on it (W_Guide<n>Line_<i>,
its width). The front picture (Pa_Controller_00, the part PaController_00: P_Controller_00 20 units below its origin)
and the angled ones (N_Ctrl<Type>1_00 at 95 units below N_InOut_00, unscaled, 570 units across for the texture's 580)
are shown by visibility keys.

Only the keys' values change (the animations keep their sizes, so the game's copy can be swapped while it runs:
runtime/ov_controls.c). A key's value holds until the next key; the tips are the integral frames.
"""
import math
import re
import struct

PATTERNS = {'console': 'anim/PaActionGuide_00_PatternA.bflan', 'grip': 'anim/PaActionGuide_00_PatternB.bflan',
            'pro': 'anim/PaActionGuide_00_PatternC.bflan'}
PAGE = 'blyt/PaActionGuide_00.bflyt'
ANGLED = {'console': 'N_CtrlConsole1_00', 'grip': 'N_CtrlGrip1_00', 'pro': 'N_CtrlPro1_00'}
TRANS_X, TRANS_Y, ROT_Z, SCALE_X, SIZE_W = 0, 1, 5, 6, 8
GUIDE_Y = -70.0       # N_GuideText_00 (80) + N_CapGuideAll_00 (-150), from N_InOut_00
ANGLED_Y = -95.0      # N_Ctrl<Type>1_00, from N_InOut_00
ANGLED_SCALE = 0.9
PART_Y = -20.0        # P_Controller_00 in the part PaController_00
# Each callout: its circle, and the alignment panes on it with each one's line
CALLOUTS = {
    'N_Guide1L_00': [('A_Guide1LAlign_00', 'W_Guide1Line_00')],
    'N_Guide2L_00': [('A_Guide2LAlign_00', 'W_Guide2Line_00')],
    'N_Guide2L_01': [('A_Guide2LAlign_01', 'W_Guide2Line_01')],
    'N_Guide3L_00': [('A_Guide3LAlign_00', 'W_Guide3Line_00'), ('A_Guide3LAlign_00_NoIn', 'W_Guide3Line_00_NoIn')],
    'N_Guide3L_01': [('A_Guide3LAlign_01', 'W_Guide3Line_01'), ('A_Guide3LAlign_03', 'W_Guide3Line_03')],
    'N_Guide3L_02': [('A_Guide3LAlign_02', 'W_Guide3Line_02'), ('A_Guide3LAlign_02_NoIn', 'W_Guide3Line_02_NoIn')],
}
LABELS = {'N_Guide1L_00': 'N_Guide1B_00', 'N_Guide2L_00': 'N_Guide2B_00', 'N_Guide2L_01': 'N_Guide2B_01',
          'N_Guide3L_00': 'N_Guide3B_00', 'N_Guide3L_01': 'N_Guide3B_01', 'N_Guide3L_02': 'N_Guide3B_02'}

# The Switch pictures' controls (texels of the 580 x 340 textures: Controller_<Type> front, Controller_<Type>1 angled),
# measured on them (the angled pictures' shoulders where the tips' circles point at them). North / West / East / South: the face buttons by place (X, Y, A, B on the Switch).
SWITCH = {
    ('pro', 'front'): {
        'LStick': (170, 113), 'RStick': (346, 172), 'DUp': (222, 151), 'DDown': (222, 193), 'DLeft': (201, 172),
        'DRight': (243, 172), 'North': (403, 84), 'West': (370, 113), 'East': (437, 113), 'South': (403, 142),
        'Minus': (236, 79), 'Plus': (343, 79), 'Capture': (259, 113), 'Home': (320, 113),
        'L': (170, 36), 'R': (410, 36), 'ZL': (150, 28), 'ZR': (430, 28)},
    ('grip', 'front'): {
        'LStick': (182, 97), 'RStick': (393, 180), 'DUp': (185, 157), 'DDown': (185, 203), 'DLeft': (161, 180),
        'DRight': (208, 180), 'North': (395, 77), 'West': (371, 98), 'East': (417, 98), 'South': (395, 121),
        'Minus': (215, 52), 'Plus': (364, 52), 'Capture': (200, 235), 'Home': (378, 235),
        'L': (190, 28), 'R': (390, 28), 'ZL': (170, 22), 'ZR': (410, 22)},
    ('console', 'front'): {
        'LStick': (59, 113), 'RStick': (518, 177), 'DUp': (59, 160), 'DDown': (59, 194), 'DLeft': (41, 177),
        'DRight': (77, 177), 'North': (520, 97), 'West': (501, 114), 'East': (537, 114), 'South': (520, 131),
        'Minus': (83, 78), 'Plus': (497, 78), 'Capture': (72, 220), 'Home': (507, 220),
        'L': (45, 62), 'R': (535, 62), 'ZL': (35, 55), 'ZR': (545, 55)},
    ('pro', 'angled'): {
        'LStick': (172, 145), 'RStick': (347, 203), 'DUp': (222, 182), 'DDown': (222, 212), 'DLeft': (204, 197),
        'DRight': (240, 197), 'North': (404, 120), 'West': (371, 146), 'East': (438, 146), 'South': (405, 173),
        'Minus': (237, 115), 'Plus': (344, 115), 'Capture': (261, 143), 'Home': (321, 143),
        'L': (122, 55), 'R': (460, 62), 'ZL': (146, 28), 'ZR': (434, 28)},
    ('grip', 'angled'): {
        'LStick': (175, 117), 'RStick': (400, 175), 'DUp': (178, 158), 'DDown': (178, 193), 'DLeft': (153, 175),
        'DRight': (203, 175), 'North': (402, 98), 'West': (377, 115), 'East': (427, 115), 'South': (402, 132),
        'Minus': (207, 78), 'Plus': (371, 78), 'Capture': (195, 215), 'Home': (383, 215),
        'L': (125, 45), 'R': (455, 62), 'ZL': (142, 22), 'ZR': (440, 26)},
    ('console', 'angled'): {
        'LStick': (45, 115), 'RStick': (532, 160), 'DUp': (48, 151), 'DDown': (48, 175), 'DLeft': (30, 163),
        'DRight': (66, 163), 'North': (535, 102), 'West': (517, 116), 'East': (553, 116), 'South': (535, 129),
        'Minus': (68, 85), 'Plus': (513, 87), 'Capture': (65, 195), 'Home': (516, 195),
        'L': (45, 55), 'R': (573, 48), 'ZL': (39, 30), 'ZR': (525, 38)},
}
NEAR = 60.0   # a circle further than this from every control is left where it is (it points at no control)


class Anim:
    """A BFLAN's keys: (pane, tag, target) -> [(frame, value, value offset, raw)] in order; raw: visibility keys,
    whose values are integers."""

    def __init__(self, flan):
        self.data = bytearray(flan)
        self.curves = {}
        pos = struct.unpack_from('<H', flan, 6)[0]
        while pos + 8 <= len(flan):
            magic, size = flan[pos:pos + 4], struct.unpack_from('<I', flan, pos + 4)[0]
            if magic == b'pai1':
                n, table = struct.unpack_from('<H', flan, pos + 0xe)[0], struct.unpack_from('<I', flan, pos + 0x10)[0]
                for e in range(n):
                    eo = pos + struct.unpack_from('<I', flan, pos + table + 4 * e)[0]
                    name = flan[eo:eo + 28].split(b'\0')[0].decode()
                    for t in range(flan[eo + 28]):
                        to = eo + struct.unpack_from('<I', flan, eo + 32 + 4 * t)[0]
                        tag = flan[to:to + 4].decode('latin1')
                        for k in range(flan[to + 4]):
                            io = to + struct.unpack_from('<I', flan, to + 8 + 4 * k)[0]
                            target, kind, count = flan[io + 1], flan[io + 2], struct.unpack_from('<H', flan, io + 4)[0]
                            stride = 12 if kind == 2 else 8
                            raw = tag == 'FLVI'
                            keys = []
                            for q in range(count):
                                at = io + 0xc + stride * q
                                frame = struct.unpack_from('<f', flan, at)[0]
                                value = struct.unpack_from('<I' if raw else '<f', flan, at + 4)[0]
                                keys.append((frame, value, at + 4, raw))
                            self.curves[(name, tag, target)] = keys
            if not size:
                break
            pos += size

    def at(self, pane, tag, target, frame, default):
        keys = self.curves.get((pane, tag, target))
        if not keys:
            return default
        value = keys[0][1]
        for f, v, _, _ in keys:
            if f <= frame + 1e-4:
                value = v
        return value

    def set_each(self, pane, tag, target, wanted):
        """Each key of the curve to wanted(frame) of the tip it holds for (None: left)."""
        keys = self.curves.get((pane, tag, target), [])
        for i, (f, v, at, raw) in enumerate(keys):
            # a key followed by one at the same frame ends the value held before: it belongs to the earlier tip
            holds = keys[i - 1][0] if i + 1 < len(keys) and keys[i + 1][0] == f and i > 0 else f
            new = wanted(int(round(holds)))
            if new is None:
                continue
            struct.pack_into('<I' if raw else '<f', self.data, at, int(new) if raw else float(new))


def flyt_static(flyt):
    """name -> (tx, ty, rz, sx, w) of a BFLYT's panes."""
    out = {}
    pos = struct.unpack_from('<H', flyt, 6)[0]
    while pos + 8 <= len(flyt):
        magic, size = flyt[pos:pos + 4], struct.unpack_from('<I', flyt, pos + 4)[0]
        if magic in (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1'):
            name = flyt[pos + 12:pos + 36].split(b'\0')[0].decode()
            tx, ty = struct.unpack_from('<ff', flyt, pos + 0x2c)
            rz = struct.unpack_from('<f', flyt, pos + 0x40)[0]
            sx = struct.unpack_from('<f', flyt, pos + 0x44)[0]
            w = struct.unpack_from('<f', flyt, pos + 0x4c)[0]
            out[name] = (tx, ty, rz, sx, w)
        if not size:
            break
        pos += size
    return out


def flyt_parents(flyt):
    """name -> parent name of a BFLYT's panes."""
    out, stack, last = {}, [], None
    pos = struct.unpack_from('<H', flyt, 6)[0]
    while pos + 8 <= len(flyt):
        magic, size = flyt[pos:pos + 4], struct.unpack_from('<I', flyt, pos + 4)[0]
        if magic == b'pas1':
            stack.append(last)
        elif magic == b'pae1':
            stack.pop()
        elif magic in (b'pan1', b'pic1', b'txt1', b'wnd1', b'bnd1', b'prt1', b'ali1', b'scr1'):
            last = flyt[pos + 12:pos + 36].split(b'\0')[0].decode()
            out[last] = stack[-1] if stack else None
        if not size:
            break
        pos += size
    return out


class Tips:
    def __init__(self, flyt, flan, kind):
        self.anim, self.static, self.kind = Anim(flan), flyt_static(flyt), kind
        self.parents = flyt_parents(flyt)
        last = max((k[-1][0] for k in self.anim.curves.values() if k), default=0)
        self.frames = range(int(last) + 1)

    def v(self, pane, target, frame):
        tx, ty, rz, sx, w = self.static[pane]
        default = {TRANS_X: tx, TRANS_Y: ty, ROT_Z: rz, SCALE_X: sx, SIZE_W: w}[target]
        return self.anim.at(pane, 'FLPA', target, frame, default)

    def shown(self, pane, frame):
        return self.anim.at(pane, 'FLVI', 0, frame, 1) != 0

    def visible(self, pane, frame):   # the pane and all its parents shown
        while pane:
            if not self.shown(pane, frame):
                return False
            pane = self.parents.get(pane)
        return True

    def angled(self, frame):
        return self.shown(ANGLED[self.kind], frame)

    # the circle's place (its pane's tx, ty) <-> a texel of the picture the tip shows
    def picture(self, frame):
        return self.v('Pa_Controller_00', TRANS_X, frame), self.v('Pa_Controller_00', TRANS_Y, frame), \
               self.v('Pa_Controller_00', SCALE_X, frame)

    def to_texel(self, x, y, frame):
        if self.angled(frame):   # (N_Ctrl<Type>1_00 at 0.9, its picture 570 units across for the texture's 580)
            return 290 + x / ANGLED_SCALE * 580 / 570, 170 - (y + GUIDE_Y - ANGLED_Y) / ANGLED_SCALE
        px, py, s = self.picture(frame)
        return 290 + (x - px) / s, 170 + PART_Y - (y + GUIDE_Y - py) / s

    def from_texel(self, X, Y, frame):   # on the front picture (which the tips of other devices always show)
        px, py, s = self.picture(frame)
        return px + (X - 290) * s, py + (170 + PART_Y - Y) * s - GUIDE_Y

    def far_end(self, circle, align, line, frame, model):
        """The line's far end from the circle's place (its label's side), under model 'centre' (the window centred
        where the layout puts it) or 'row' (the alignment pane's row: the line's near end where it is)."""
        cx, cy = self.v(circle, TRANS_X, frame), self.v(circle, TRANS_Y, frame)
        rz = math.radians(self.v(align, ROT_Z, frame))
        w, at = self.v(line, SIZE_W, frame), self.static[line][0]
        reach = at + w / 2 if model == 'centre' else at - self.static[line][4] / 2 + w
        return cx + reach * math.cos(rz), cy + reach * math.sin(rz)


def check_model(flyt, flans):
    """For each line model, how many of the tips' lines end inside their label's box (331 x 50 at N_Guide<n>B):
    the one the layout follows ends in them."""
    out = {}
    for model in ('centre', 'row'):
        inside = total = 0
        for kind, flan in flans.items():
            t = Tips(flyt, flan, kind)
            for f in t.frames:
                for circle, lines in CALLOUTS.items():
                    bx, by = t.v(LABELS[circle], TRANS_X, f), t.v(LABELS[circle], TRANS_Y, f)
                    for align, line in lines:
                        if (circle, 'FLPA', TRANS_X) not in t.anim.curves or not t.visible(line, f):
                            continue
                        ex, ey = t.far_end(circle, align, line, f, model)
                        total += 1
                        inside += abs(ex - bx) <= 175 and abs(ey - by) <= 35
        out[model] = (inside, total)
    return out


OVERLAY = ('Pro_', 'Grip_', 'Cons_')   # P_Guide<n><Type>_<button>[Line]_00: the angled pictures' shoulder outlines


def nearest(t, circle, f):
    """(control, distance) the circle points at in tip f, on the picture the tip shows."""
    X, Y = t.to_texel(t.v(circle, TRANS_X, f), t.v(circle, TRANS_Y, f), f)
    table = SWITCH[(t.kind, 'angled' if t.angled(f) else 'front')]
    return min(((n, math.hypot(X - px, Y - py)) for n, (px, py) in table.items()), key=lambda e: e[1])


SHOULDERS = ('L', 'R', 'ZL', 'ZR')
OUTLINES = {'console': 'Cons', 'grip': 'Grip', 'pro': 'Pro'}


def outlined(t, frame):
    """{callout number: {'R' or 'ZR', ...}} the shoulder outlines tip frame shows on its angled picture. They come as R
    and ZR only, for callouts on the left too: they tell a bumper (R) from a trigger (ZR), not the side."""
    out = {}
    for name in t.static:
        m = re.fullmatch(rf'P_Guide(\d){OUTLINES[t.kind]}_(Z?R)(?:Line)?_00', name)
        if m and t.visible(name, frame):
            out.setdefault(m.group(1), set()).add(m.group(2))
    return out


def controls_pointed(flyt, flans):
    """{(tip, circle): control} each callout points at, by the three controller types' vote (each picture's controls
    are measured: where they disagree, two of three are right). The bumper and the trigger of a side are too close for
    that: where the tip outlines one of them and its callout number has one shoulder, the outline decides between them."""
    votes, outlines = {}, {}
    for kind, flan in flans.items():
        t = Tips(flyt, flan, kind)
        for f in t.frames:
            for number, kinds in outlined(t, f).items():
                outlines.setdefault((f, number), set()).update(kinds)
            for circle in CALLOUTS:
                if (circle, 'FLPA', TRANS_X) in t.anim.curves:
                    name, d = nearest(t, circle, f)
                    if d <= NEAR:
                        votes.setdefault((f, circle), []).append((name, kind))
    out = {}
    for key, v in votes.items():
        count = {}
        for name, kind in v:
            count[name] = count.get(name, 0) + 1 + (kind == 'pro') * 0.5   # (a tie: the Pro Controller's)
        out[key] = max(count, key=count.get)
    tips = {kind: Tips(flyt, flan, kind) for kind, flan in flans.items()}
    for (f, circle), name in list(out.items()):
        number = circle[len('N_Guide')]
        shown = outlines.get((f, number), set())
        same = [c for c in CALLOUTS if c[len('N_Guide')] == number and out.get((f, c)) in SHOULDERS and
                any(t.visible(c, f) for t in tips.values())]
        if name in SHOULDERS and same == [circle] and len(shown) == 1:
            out[(f, circle)] = ('Z' if shown == {'ZR'} else '') + name[-1]
    return out


# The Xbox layout's face buttons. The controls are named by place (SWITCH): the game's A is the east button on the
# Switch layout and the south one on the Xbox layout, its B the other way round, its X the north button there and the
# west one here, its Y the reverse.
SWAP = {'East': 'South', 'South': 'East', 'North': 'West', 'West': 'North'}


def retarget(flyt, flan, kind, device, pointed, layout='nintendo'):
    """(BFLAN, report) the Pattern animation of controller type kind ('console', 'grip', 'pro') for device's front
    drawing: device {control: texel} (controller_art.controls), or None for the keyboard's (no circles nor lines: its
    labels show the keys); pointed: controls_pointed(); layout 'xbox': a callout that points at the east button
    points at the south one, south at east, north at west and west at north (the game's A is the south button there)."""
    t = Tips(flyt, flan, kind)
    want = {}   # (pane, tag, target) -> {frame: value}
    report = []
    for f in t.frames:
        angled = t.angled(f)
        want.setdefault(('Pa_Controller_00', 'FLVI', 0), {})[f] = int(t.shown('Pa_Controller_00', f) or angled)
        for circle, lines in CALLOUTS.items():
            if (circle, 'FLPA', TRANS_X) not in t.anim.curves:
                continue
            cx, cy = t.v(circle, TRANS_X, f), t.v(circle, TRANS_Y, f)
            if device is None:   # under its label, the lines no length
                nx, ny = t.v(LABELS[circle], TRANS_X, f), t.v(LABELS[circle], TRANS_Y, f)
            else:
                X, Y = t.to_texel(cx, cy, f)
                name = pointed.get((f, circle))
                if layout == 'xbox':
                    name = SWAP.get(name, name)
                if name in device:
                    X, Y = device[name]
                    if t.visible(circle, f):
                        report.append((kind, f, circle, name))
                nx, ny = t.from_texel(X, Y, f)
            want.setdefault((circle, 'FLPA', TRANS_X), {})[f] = nx
            want.setdefault((circle, 'FLPA', TRANS_Y), {})[f] = ny
            for align, line in lines:
                ex, ey = t.far_end(circle, align, line, f, 'row')
                start = t.static[line][0] - t.static[line][4] / 2   # the line's near end, from the circle
                if device is None:
                    w, rz = 0.0, t.v(align, ROT_Z, f)
                else:
                    w = max(math.hypot(ex - nx, ey - ny) - start, 4.0)
                    rz = math.degrees(math.atan2(ey - ny, ex - nx))
                want.setdefault((align, 'FLPA', ROT_Z), {})[f] = rz
                want.setdefault((line, 'FLPA', SIZE_W), {})[f] = w
    for (pane, tag, target), by_frame in want.items():
        t.anim.set_each(pane, tag, target, lambda f, m=by_frame: m.get(f))
    for (pane, tag, target) in list(t.anim.curves):   # the angled pictures and their outlines hidden
        if tag == 'FLVI' and (pane == ANGLED[kind] or pane in ANGLED.values() or
                              (pane.startswith('P_Guide') and any(o in pane for o in OVERLAY))):
            t.anim.set_each(pane, tag, target, lambda f: 0)
    assert len(t.anim.data) == len(flan)
    return bytes(t.anim.data), report
