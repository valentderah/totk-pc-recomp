# The signed-distance painter, the stroke labels and the Steam Deck's and Steam Controller's small parts (d-pad, sticks,
# face buttons, the Steam Deck's speaker holes, the Steam Controller's trackpads) are ported from Savage Wind Recomp
# runtime/nvn/hw_illust.c @ 8b473e8 (MIT License, Copyright (c) 2026 Revivedx and the Savage Wind Recomp contributors,
# Copyright (c) 2026 Peiikai), drawn here in TotK's greys.
# The bodies and the places of the controls: the Xbox Series controller's are traced from Kjaskren's photo "Black Xbox
# Controller" (CC0 1.0, https://commons.wikimedia.org/wiki/File:Black_Xbox_Controller.jpg), the DualSense's and the
# Steam Deck's from the contributor's own photos. The Steam Controller's outline and controls are traced off our own photos of one.
"""The Controls page's controller picture for the device in use: the Steam Deck, an Xbox controller, a DualSense or a
Steam Controller drawn in the style of TotK's own (Controller_Pro of the Common layout archive: a flat dark body,
lighter controls, a dark outline about 3 texels wide, on a transparent background, 580 x 340), for
make_romfs_patches.py --prompts live.

The Steam Deck and the Steam Controller are drawn in Savage Wind's coordinates (its 576 x 288 picture of BOTW's
Controls page), the Xbox controller and the DualSense in the picture's own texels; all are fitted into the box TotK's
Pro Controller fills. draw() returns the RGBA texels and where each control the page's callout lines point
at ended up (BUTTONS), in texels of the picture. No artwork of Nintendo's, Valve's, Microsoft's or Sony's is included
and no logos are drawn. The greys and the box are measured off the game's own picture; the photos the shapes were traced
from are not included.
"""
import math

W, H = 580, 340
FIT = (73, 22, 506, 323)   # the box TotK's Pro Controller fills in its picture (x0, y0, x1, y1)
# TotK's greys (measured off Controller_Pro) in the roles Savage Wind's palette has
OUTLINE, BODY, GRIP, BEZEL, SCREEN, DARK, BUTTON, CAP, PAD, MARK = 10, 51, 43, 33, 18, 10, 100, 10, 72, 205
# The controls the callout lines point at (PaSystemController_00.bflyt P_Line<name>_00)
BUTTONS = ('ZL', 'ZR', 'L', 'R', 'Minus', 'Plus', 'LStick', 'RStick', 'CrossKey', 'ABXY')


class Paint:
    """Luminance and alpha planes of the picture; shapes come in Savage Wind's coordinates and are placed by
    (s, ox, oy): x -> ox + x * s."""

    def __init__(self, s=1.0, ox=0.0, oy=0.0, w=W, h=H):
        self.s, self.ox, self.oy, self.w, self.h = s, ox, oy, w, h
        self.lum = [0.0] * (w * h)
        self.alpha = [0.0] * (w * h)

    # shapes, as (kind, params, radius), in texels of the picture
    def circle(self, x, y, r):
        return ('circle', (self.ox + x * self.s, self.oy + y * self.s), r * self.s)

    def box(self, x, y, hw, hh, r):
        return ('box', (self.ox + x * self.s, self.oy + y * self.s, hw * self.s, hh * self.s), r * self.s)

    def seg(self, ax, ay, bx, by, r):
        s = self.s
        return ('seg', (self.ox + ax * s, self.oy + ay * s, self.ox + bx * s, self.oy + by * s), r * s)

    def ellipse(self, x, y, rx, ry):
        return ('ellipse', (self.ox + x * self.s, self.oy + y * self.s, rx * self.s, ry * self.s), 0.0)

    def at(self, x, y):
        """A point in Savage Wind's coordinates, in the picture's texels."""
        return (self.ox + x * self.s, self.oy + y * self.s)

    @staticmethod
    def sd(shape, x, y):
        kind, p, r = shape
        if kind == 'circle':
            return math.hypot(x - p[0], y - p[1]) - r
        if kind == 'ellipse':
            return (math.hypot((x - p[0]) / p[2], (y - p[1]) / p[3]) - 1) * min(p[2], p[3])
        if kind == 'box':
            qx, qy = abs(x - p[0]) - p[2] + r, abs(y - p[1]) - p[3] + r
            return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r
        dx, dy = p[2] - p[0], p[3] - p[1]
        h = min(max(((x - p[0]) * dx + (y - p[1]) * dy) / max(dx * dx + dy * dy, 1e-6), 0), 1)
        return math.hypot(x - p[0] - dx * h, y - p[1] - dy * h) - r

    def _over(self, i, c, lum):
        a0 = self.alpha[i]
        a = c + a0 * (1 - c)
        self.lum[i] = (lum * c + self.lum[i] * a0 * (1 - c)) / max(a, 1e-6)
        self.alpha[i] = a

    def _bounds(self, shape, pad):
        kind, p, r = shape
        if kind == 'box':
            x0, x1, y0, y1 = p[0] - p[2], p[0] + p[2], p[1] - p[3], p[1] + p[3]
        elif kind == 'circle':
            x0, x1, y0, y1 = p[0] - r, p[0] + r, p[1] - r, p[1] + r
        elif kind == 'ellipse':
            x0, x1, y0, y1 = p[0] - p[2], p[0] + p[2], p[1] - p[3], p[1] + p[3]
        else:
            x0, x1, y0, y1 = min(p[0], p[2]) - r, max(p[0], p[2]) + r, min(p[1], p[3]) - r, max(p[1], p[3]) + r
        return (max(int(math.floor(x0 - pad)), 0), min(int(math.ceil(x1 + pad)), self.w),
                max(int(math.floor(y0 - pad)), 0), min(int(math.ceil(y1 + pad)), self.h))

    def paint(self, shape, lum, ring=0.0):
        """shape in grey lum over what is there; ring > 0 (Savage Wind's units): only a band that thick on its edge."""
        ring *= self.s
        X0, X1, Y0, Y1 = self._bounds(shape, ring + 2)
        for y in range(Y0, Y1):
            for x in range(X0, X1):
                d = self.sd(shape, x + 0.5, y + 0.5)
                if ring > 0:
                    d = abs(d + ring / 2) - ring / 2
                c = min(max(0.5 - d, 0), 1)
                if c > 0:
                    self._over(y * self.w + x, c, lum)

    def body(self, parts, k=0.0, cut=None, tone=()):
        """The body: parts as one shape, their joins rounded k (Savage Wind's units), less cut (the arch between a
        controller's grips); the outline grey 3 texels in, the body inside, GRIP inside the shapes of tone."""
        k *= self.s
        for y in range(self.h):
            py = y + 0.5
            for x in range(self.w):
                px, d = x + 0.5, 1e9
                for part in parts:
                    e = self.sd(part, px, py)
                    if k > 0:   # polynomial smooth minimum
                        hh = min(max(0.5 + 0.5 * (e - d) / k, 0), 1)
                        d = e * (1 - hh) + d * hh - k * hh * (1 - hh)
                    else:
                        d = min(d, e)
                if cut:        # smooth maximum with the cut's outside
                    e, kc = -self.sd(cut, px, py), 10 * self.s
                    hh = min(max(0.5 - 0.5 * (e - d) / kc, 0), 1)
                    d = e * (1 - hh) + d * hh + kc * hh * (1 - hh)
                c = min(max(0.5 - d, 0), 1)
                if c <= 0:
                    continue
                inner, fill = min(max(0.5 - (d + 3), 0), 1), BODY
                for t in tone:
                    g = min(max(0.5 - self.sd(t, px, py), 0), 1)
                    fill = fill * (1 - g) + GRIP * g
                self._over(y * self.w + x, c, OUTLINE * (1 - inner) + fill * inner)

    def label(self, text, cx, cy, h, lum):
        """Capitals and digits drawn as strokes, h tall, centred on (cx, cy) (Savage Wind's units)."""
        w, gap, t = h * 0.62, h * 0.28, max(h * 0.09, 0.8 / self.s)
        x = cx - (len(text) * w + (len(text) - 1) * gap) / 2
        top, bot, mid = cy - h / 2, cy + h / 2, cy
        s = lambda ax, ay, bx, by: self.paint(self.seg(ax, ay, bx, by, t), lum)
        for ch in text:
            r, c = x + w, x + w / 2
            if ch == 'A':
                s(x, bot, c, top), s(c, top, r, bot), s(x + w * 0.22, mid + h * 0.12, r - w * 0.22, mid + h * 0.12)
            elif ch == 'B':
                s(x, top, x, bot), s(x, top, r - w * 0.3, top), s(x, mid, r - w * 0.25, mid), s(x, bot, r - w * 0.25, bot)
                s(r - w * 0.3, top, r - w * 0.05, top + h * 0.12), s(r - w * 0.05, top + h * 0.12, r - w * 0.05, mid - h * 0.12)
                s(r - w * 0.05, mid - h * 0.12, r - w * 0.3, mid), s(r - w * 0.25, mid, r, mid + h * 0.13)
                s(r, mid + h * 0.13, r, bot - h * 0.13), s(r, bot - h * 0.13, r - w * 0.25, bot)
            elif ch == 'X':
                s(x, top, r, bot), s(r, top, x, bot)
            elif ch == 'Y':
                s(x, top, c, mid), s(r, top, c, mid), s(c, mid, c, bot)
            x += w + gap

    def rgba(self):
        out = bytearray(self.w * self.h * 4)
        for i, (l, a) in enumerate(zip(self.lum, self.alpha)):
            g, al = max(0, min(255, round(l))), max(0, min(255, round(a * 255)))
            out[4 * i:4 * i + 4] = bytes((g, g, g, al))
        return bytes(out)


# ---- the parts, as Savage Wind draws them (its stick, face button, d-pad and trackpad)
def stick(p, x, y):
    p.paint(p.circle(x, y, 17), DARK), p.paint(p.circle(x, y, 14), BUTTON), p.paint(p.circle(x, y, 10), CAP, ring=1.4)


def pad_stick(p, x, y, r):
    p.paint(p.circle(x, y, r), DARK), p.paint(p.circle(x, y, r * 0.8), BUTTON)
    p.paint(p.circle(x, y, r * 0.55), CAP, ring=1.4)


def face_button(p, x, y, text, r=7.5):
    p.paint(p.circle(x, y, r), CAP), p.paint(p.circle(x, y, r * 0.8), BUTTON)
    p.label(text, x, y, r * 0.8, MARK)


def dpad(p, x, y):
    p.paint(p.box(x, y, 17, 6.5, 2.5), DARK), p.paint(p.box(x, y, 6.5, 17, 2.5), DARK)
    p.paint(p.box(x, y, 15.5, 5, 2), BUTTON), p.paint(p.box(x, y, 5, 15.5, 2), BUTTON)
    for dx, dy in ((0, -10.5), (0, 10.5), (-10.5, 0), (10.5, 0)):   # the arrows' notches
        p.paint(p.circle(x + dx, y + dy, 1.8), CAP)


def trackpad(p, x, y):
    p.paint(p.box(x, y, 26, 28, 7), OUTLINE), p.paint(p.box(x, y, 24, 26, 6), PAD)


def pill(p, x, y, hw, hh, lum=BUTTON):
    p.paint(p.box(x, y, hw, hh, hh), lum)


def grille(p, x, y):   # a speaker's holes
    for r in range(3):
        for c in range(6 - (r & 1)):
            p.paint(p.circle(x - 10 + c * 4 + (r & 1) * 2, y - 4 + r * 4, 1.1), BEZEL)


def ps_symbol(p, x, y, which, lum):
    r, t = 5.2, 0.9
    if which == 0:   # triangle
        for a, b in (((x, y - r), (x - r * 0.9, y + r * 0.6)), ((x - r * 0.9, y + r * 0.6), (x + r * 0.9, y + r * 0.6)),
                     ((x + r * 0.9, y + r * 0.6), (x, y - r))):
            p.paint(p.seg(*a, *b, t), lum)
    elif which == 1:   # square
        p.paint(p.box(x, y, r * 0.75, r * 0.75, 0.5), lum, ring=t * 2)
    elif which == 2:   # circle
        p.paint(p.circle(x, y, r * 0.85), lum, ring=t * 2)
    else:   # cross
        p.paint(p.seg(x - r * 0.75, y - r * 0.75, x + r * 0.75, y + r * 0.75, t), lum)
        p.paint(p.seg(x + r * 0.75, y - r * 0.75, x - r * 0.75, y + r * 0.75, t), lum)


# ---- the devices, each: (draw(p), bounds in Savage Wind's coordinates, the controls' places in them, the d-pad's and
# the face buttons' extents across, for the page's diamonds around them)
# The Steam Deck's front, traced off our own photo of one (levelled, its halves averaged) in the drawing's coordinates,
# as the controls' places are. Its sides are straight on the device: they are straightened by hand, as the grips, which
# fall away to the back (DECK_BEVEL), look drawn in on the photo. The shoulders and the display's edge are estimates.
DECK_OUTLINE = [
    (288, 37.5), (480.9, 36.5), (525.6, 36.8), (530.3, 37.1), (532.7, 37.4), (537.2, 38.6), (539.4, 39.4),
    (543.5, 41.7), (545.4, 43.1), (548.7, 46.4), (550.1, 48.3), (552.5, 52.3), (553.6, 54.4), (555.1, 58.8),
    (556.6, 65.7), (557.3, 70.4), (557.7, 75), (558, 86.8), (558, 183), (557.7, 190), (556.8, 196.9),
    (555.1, 203.7), (552.7, 210.4), (549.6, 216.9), (547.1, 221.1), (542.7, 226.9), (539.3, 230.5), (535.6, 233.8),
    (529.4, 238.2), (525, 240.7), (520.5, 243), (515.8, 244.9), (508.5, 247.3), (503.6, 248.5), (496.1, 250),
    (488.7, 250.9), (481.3, 251.5), (471.6, 251.9), (459.8, 252), (288, 251.3), (116.2, 252), (104.4, 251.9),
    (94.7, 251.5), (87.3, 250.9), (79.9, 250), (72.4, 248.5), (67.5, 247.3), (60.2, 244.9), (55.5, 243),
    (51, 240.7), (46.6, 238.2), (40.4, 233.8), (36.7, 230.5), (33.3, 226.9), (28.9, 221.1), (26.4, 216.9),
    (23.3, 210.4), (20.9, 203.7), (19.2, 196.9), (18.3, 190), (18, 183), (18, 86.8), (18.3, 75),
    (18.7, 70.4), (19.4, 65.7), (20.9, 58.8), (22.4, 54.4), (23.5, 52.3), (25.9, 48.3), (27.3, 46.4),
    (30.6, 43.1), (32.5, 41.7), (36.6, 39.4), (38.8, 38.6), (43.3, 37.4), (45.7, 37.1), (50.4, 36.8),
    (95.1, 36.5),
]
# the right grip, which falls away to the back
DECK_BEVEL = [
    (558, 89.2), (558, 183), (557.7, 190), (557.2, 194.6), (556.3, 199.2), (555.1, 203.7), (552.7, 210.4),
    (550.7, 214.8), (548.4, 219), (545.8, 223.1), (542.7, 226.9), (539.3, 230.5), (533.6, 235.3), (529.4, 238.2),
    (525, 240.7), (520.5, 243), (515.8, 244.9), (506, 247.9), (496.1, 250), (486.2, 251.2), (474, 251.8),
    (455.1, 252), (487.2, 223.1), (490.3, 218.6), (498.7, 204.6), (509.6, 185.6), (521.3, 160.9), (533.5, 130.5),
    (542.5, 104.7),
]


def deck(p):
    """The Steam Deck from the front: each side the d-pad / face buttons outside at the top, the stick inside, the
    trackpad under it, View / Menu above the stick; the screen between."""
    p.paint(p.box(82, 40, 46, 10, 8), DARK), p.paint(p.box(494, 40, 46, 10, 8), DARK)   # the shoulders, behind the top
    traced_body(p, [p.at(*xy) for xy in DECK_OUTLINE])
    for poly in (DECK_BEVEL, [(576 - x, y) for x, y in DECK_BEVEL]):
        fill_polys(p, [[p.at(*xy) for xy in poly]], 41)
    stroke(p, _inset(DECK_OUTLINE, 1.9), 1.9)                       # the outline again over the grips' edges
    p.paint(p.box(288, 141.2, 158.9, 99.8, 3), BEZEL)
    p.paint(p.box(288, 141.2, 138.2, 88.8, 2), SCREEN)
    dpad(p, 48, 68), pill(p, 78, 47, 6, 3.5), pill(p, 498, 47, 6, 3.5)   # d-pad, View, Menu
    for x in (100, 476):
        pad_stick(p, x, 78, 23)
    for x in (95, 481):
        p.paint(p.box(x, 138, 29.9, 29.9, 6), OUTLINE), p.paint(p.box(x, 138, 27.9, 27.9, 5), PAD)
    for x, y, t in ((528, 51.2, 'Y'), (511.2, 68, 'X'), (544.8, 68, 'B'), (528, 84.8, 'A')):
        face_button(p, x, y, t)
    for x in (111, 465):                                    # STEAM, ...
        p.paint(p.box(x, 185, 13, 5.5, 2.5), BUTTON)
    for i in (-1, 0, 1):
        p.paint(p.circle(465 + i * 4.5, 185, 1.2), MARK)
    grille(p, 111, 209), grille(p, 465, 209)


DECK = (deck, (18, 30, 558, 252), {
    'ZL': (66, 32), 'ZR': (510, 32), 'L': (98, 36), 'R': (478, 36), 'Minus': (78, 47), 'Plus': (498, 47),
    'LStick': (100, 78), 'RStick': (476, 78), 'CrossKey': (48, 68), 'ABXY': (528, 68)},
    {'CrossKey': 55, 'ABXY': 55})   # larger than the controls: the diamond's frame has corners that overlap below
                                      # about 40 page units


# ---- the Xbox controller and the DualSense, drawn in the picture's own texels in the style of TotK's Pro Controller
# (its sticks, round face buttons with their letters, grey d-pad and shoulders showing over the top edge), on a body of
# its proportions shaped as the device's
def pro_stick(p, x, y, r=31.0):
    p.paint(p.circle(x, y, r), OUTLINE), p.paint(p.circle(x, y, r - 3), 33)
    p.paint(p.circle(x, y, r * 0.71), BUTTON), p.paint(p.circle(x, y, r * 0.52), 72, ring=2)


def pro_face(p, x, y, text=None, symbol=None, r=15.0):
    p.paint(p.circle(x, y, r + 2), OUTLINE), p.paint(p.circle(x, y, r), BUTTON)
    if text:
        p.label(text, x, y, 11, MARK)
    if symbol is not None:
        _symbol(p, x, y, symbol)


def _symbol(p, x, y, which):   # the PlayStation shapes, white, about a letter's size
    r, t = 7.0, 1.1
    if which == 0:
        for a, b in (((x, y - r), (x - r, y + r * 0.7)), ((x - r, y + r * 0.7), (x + r, y + r * 0.7)),
                     ((x + r, y + r * 0.7), (x, y - r))):
            p.paint(p.seg(*a, *b, t), MARK)
    elif which == 1:
        p.paint(p.box(x, y, r * 0.8, r * 0.8, 0.5), MARK, ring=t * 2)
    elif which == 2:
        p.paint(p.circle(x, y, r * 0.85), MARK, ring=t * 2)
    else:
        p.paint(p.seg(x - r * 0.75, y - r * 0.75, x + r * 0.75, y + r * 0.75, t), MARK)
        p.paint(p.seg(x + r * 0.75, y - r * 0.75, x - r * 0.75, y + r * 0.75, t), MARK)


def pro_dpad(p, x, y):
    p.paint(p.box(x, y, 34, 13, 4), OUTLINE), p.paint(p.box(x, y, 13, 34, 4), OUTLINE)
    p.paint(p.box(x, y, 32, 11, 3), BUTTON), p.paint(p.box(x, y, 11, 32, 3), BUTTON)
    for dx, dy in ((0, -22), (0, 22), (-22, 0), (22, 0)):
        p.paint(p.circle(x + dx, y + dy, 2.5), 72)


def small_button(p, x, y, r=9):
    p.paint(p.circle(x, y, r + 2), OUTLINE), p.paint(p.circle(x, y, r), BUTTON)


def shoulders(p, lx, rx, y, hw, hh):   # the shoulder buttons over the top edge, behind the body
    for x in (lx, rx):
        p.paint(p.box(x, y, hw + 2.5, hh + 2.5, hh), OUTLINE), p.paint(p.box(x, y, hw, hh, hh - 2), 72)


def pill_button(p, x, y, hw, hh):
    p.paint(p.box(x, y, hw + 2, hh + 2, hh + 1.5), OUTLINE), p.paint(p.box(x, y, hw, hh, hh), BUTTON)


def _inset(poly, d):
    """poly moved d texels inward along each vertex's normal (the outlines are smooth: no sharp corners)."""
    area = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(poly, poly[1:] + poly[:1]))
    sign = 1 if area > 0 else -1
    out, n = [], len(poly)
    for i in range(n):
        (ax, ay), (bx, by) = poly[i - 1], poly[(i + 1) % n]
        tx, ty = bx - ax, by - ay
        l = math.hypot(tx, ty) or 1
        out.append((poly[i][0] - sign * ty / l * d, poly[i][1] + sign * tx / l * d))
    return out


def traced_body(p, poly):
    """A body outlined as TotK's: the outline grey, the body 3 texels in."""
    fill_polys(p, [poly], OUTLINE)
    fill_polys(p, [_inset(poly, 3.0)], BODY)


def stroke(p, poly, r=0.9, closed=True):
    pts = poly + poly[:1] if closed else poly
    for a, b in zip(pts, pts[1:]):
        p.paint(p.seg(*a, *b, r), OUTLINE)


# The outlines in texels of the picture, the right bumper apart (the left one is its mirror image): the Xbox Series
# controller's from Kjaskren's CC0 photo, the DualSense's from our own (the sources are at the top of this file). Both
# are levelled, their halves averaged and smoothed; the controls' places are measured off the same photos. The
# DualSense fills 92 % of the box and stands 12 texels above its top: the page's left stick and face button lines only
# rise from their labels, so a lower drawing takes the lines away from them (the left stick's leaves its label's box).
XBOX_OUTLINE = [
    (289.5, 30.6), (327.9, 30.9), (346.2, 31.5), (379.1, 34.0), (393.6, 35.8), (400.8, 37.2), (409.7, 39.4),
    (418.4, 42.1), (425.3, 44.7), (430.2, 47.0), (434.9, 49.8), (439.2, 53.0), (443.0, 56.7), (447.5, 62.4),
    (452.3, 70.2), (457.2, 80.0), (465.5, 98.4), (471.2, 111.9), (475.8, 123.9), (481.3, 139.4), (486.3, 155.1),
    (491.0, 171.0), (494.8, 185.1), (498.1, 199.4), (501.4, 215.6), (503.3, 226.4), (504.6, 237.3), (505.6, 250.1),
    (506.0, 261.1), (505.3, 272.0), (504.5, 277.4), (503.2, 282.7), (501.5, 287.9), (499.3, 292.9), (496.7, 297.7),
    (493.7, 302.2), (487.7, 309.0), (483.5, 312.4), (479.0, 315.5), (472.7, 319.0), (469.4, 320.4), (464.4, 321.5),
    (461.3, 321.6), (458.2, 321.1), (455.3, 320.0), (451.3, 317.2), (447.6, 313.3), (438.2, 302.0), (431.0, 293.8),
    (420.9, 283.1), (411.8, 274.1), (406.4, 269.2), (400.6, 264.7), (394.5, 260.8), (389.6, 258.5), (381.0, 255.9),
    (375.6, 255.0), (368.3, 254.4), (351.8, 253.9), (322.5, 253.8), (289.5, 253.1), (256.5, 253.8), (227.2, 253.9),
    (210.7, 254.4), (203.4, 255.0), (198.0, 255.9), (189.4, 258.5), (184.5, 260.8), (178.4, 264.7), (172.6, 269.2),
    (167.2, 274.1), (158.1, 283.1), (148.0, 293.8), (140.8, 302.0), (131.4, 313.3), (127.7, 317.2), (123.7, 320.0),
    (120.8, 321.1), (117.7, 321.6), (114.6, 321.5), (109.6, 320.4), (106.3, 319.0), (100.0, 315.5), (95.5, 312.4),
    (91.3, 309.0), (85.3, 302.2), (82.3, 297.7), (79.7, 292.9), (77.5, 287.9), (75.8, 282.7), (74.5, 277.4),
    (73.7, 272.0), (73.0, 261.1), (73.4, 250.1), (74.4, 237.3), (75.7, 226.4), (77.6, 215.6), (80.9, 199.4),
    (84.2, 185.1), (88.0, 171.0), (92.7, 155.1), (97.7, 139.4), (103.2, 123.9), (107.8, 111.9), (113.5, 98.4),
    (121.8, 80.0), (126.7, 70.2), (131.5, 62.4), (136.0, 56.7), (139.8, 53.0), (144.1, 49.8), (148.8, 47.0),
    (153.7, 44.7), (160.6, 42.1), (169.3, 39.4), (178.2, 37.2), (185.4, 35.8), (199.9, 34.0), (232.8, 31.5),
    (251.1, 30.9),
]
XBOX_BUMPER = [
    (362.5, 30.6), (368.9, 27.6), (373.2, 25.9), (377.6, 24.6), (379.9, 24.1), (384.5, 23.5), (389.3, 23.4),
    (391.7, 23.4), (396.4, 23.8), (401.2, 24.5), (403.6, 25.0), (408.2, 26.2), (412.7, 27.7), (414.9, 28.6),
    (419.1, 30.7), (423.1, 33.3), (426.8, 36.2), (430.2, 39.5), (433.3, 43.1), (437.5, 48.9), (441.3, 55.1),
    (433.2, 66.5), (362.5, 45.3),
]

DUALSENSE_OUTLINE = [
    (290, 11.1), (300.5, 11.3), (331.9, 12.5), (370.1, 16.1), (378.7, 17.5), (395.8, 21), (433.7, 26.9),
    (442.4, 28.1), (445.7, 28.8), (447.2, 29.4), (449.9, 31.1), (452.2, 33.4), (454.9, 37.8), (465.5, 61.7),
    (473, 81.2), (476.7, 92.9), (479.6, 102.9), (483.9, 121.6), (485.4, 130.2), (486.7, 138.9), (487.6, 147.5),
    (488.5, 159.7), (489.2, 184.1), (488.7, 199.8), (488.1, 206.8), (487, 215.4), (485.8, 222.3), (484.1, 229.1),
    (482.1, 235.7), (480.2, 240.6), (477.2, 246.9), (474.5, 251.4), (471.4, 255.6), (468, 259.5), (464, 262.8),
    (461.1, 264.4), (458, 265.4), (454.7, 265.6), (451.3, 265.4), (439.4, 264), (436.3, 263), (434.9, 262.3),
    (432.5, 260.3), (431.5, 259.1), (429.9, 256.3), (424.7, 243.3), (416.9, 225.8), (412.2, 216.4), (408, 208.8),
    (403.3, 201.5), (398.8, 196.2), (394.9, 192.8), (390.5, 190.3), (387.2, 189.2), (382.2, 188.6), (377, 189),
    (363.2, 191), (356.3, 191.4), (349.3, 191.4), (324.9, 190.4), (290, 190.5), (255.1, 190.4), (230.7, 191.4),
    (223.7, 191.4), (216.8, 191), (203, 189), (197.8, 188.6), (192.8, 189.2), (189.5, 190.3), (185.1, 192.8),
    (181.2, 196.2), (176.7, 201.5), (172, 208.8), (167.8, 216.4), (163.1, 225.8), (155.3, 243.3), (150.1, 256.3),
    (148.5, 259.1), (147.5, 260.3), (145.1, 262.3), (143.7, 263), (140.6, 264), (128.7, 265.4), (125.3, 265.6),
    (122, 265.4), (118.9, 264.4), (116, 262.8), (112, 259.5), (108.6, 255.6), (105.5, 251.4), (102.8, 246.9),
    (99.8, 240.6), (97.9, 235.7), (95.9, 229.1), (94.2, 222.3), (93, 215.4), (91.9, 206.8), (91.3, 199.8),
    (90.8, 184.1), (91.5, 159.7), (92.4, 147.5), (93.3, 138.9), (94.6, 130.2), (96.1, 121.6), (100.4, 102.9),
    (103.3, 92.9), (107, 81.2), (114.5, 61.7), (125.1, 37.8), (127.8, 33.4), (130.1, 31.1), (132.8, 29.4),
    (134.3, 28.8), (137.6, 28.1), (146.3, 26.9), (184.2, 21), (201.3, 17.5), (209.9, 16.1), (248.1, 12.5),
    (279.5, 11.3),
]
# its black middle, its touchpad and the right bumper
DUALSENSE_PANEL = [
    (375.4, 23.5), (369.6, 72.3), (368.3, 85.6), (368.1, 90), (368.2, 94.4), (368.6, 98.8), (369.4, 103.1),
    (370.5, 107.2), (372.1, 111.2), (374.1, 115), (376.5, 118.6), (379.2, 122.1), (390.6, 135.7), (393.3, 139.3),
    (398.4, 146.5), (410.1, 165.5), (416.5, 177.3), (420.3, 185.3), (423.9, 193.5), (430.7, 210), (435.5, 222.5),
    (442.9, 243.6), (449.7, 264.8), (449.6, 265.2), (441.1, 264.2), (437.8, 263.6), (434.9, 262.3), (433.6, 261.4),
    (431.5, 259.1), (430.6, 257.7), (429.2, 254.7), (424.7, 243.3), (417.6, 227.4), (412.2, 216.4), (408, 208.8),
    (403.3, 201.5), (401.2, 198.8), (398.8, 196.2), (394.9, 192.8), (392, 191), (390.5, 190.3), (387.2, 189.2),
    (385.6, 188.9), (382.2, 188.6), (377, 189), (363.2, 191), (356.3, 191.4), (349.3, 191.4), (333.6, 190.6),
    (324.9, 190.4), (290, 190.5), (255.1, 190.4), (246.4, 190.6), (230.7, 191.4), (223.7, 191.4), (216.8, 191),
    (203, 189), (197.8, 188.6), (194.4, 188.9), (192.8, 189.2), (189.5, 190.3), (188, 191), (185.1, 192.8),
    (181.2, 196.2), (178.8, 198.8), (176.7, 201.5), (172, 208.8), (167.8, 216.4), (162.4, 227.4), (155.3, 243.3),
    (150.8, 254.7), (149.4, 257.7), (148.5, 259.1), (146.4, 261.4), (145.1, 262.3), (142.2, 263.6), (138.9, 264.2),
    (130.4, 265.2), (130.3, 264.8), (137.1, 243.6), (144.5, 222.5), (149.3, 210), (156.1, 193.5), (159.7, 185.3),
    (163.5, 177.3), (169.9, 165.5), (181.6, 146.5), (186.7, 139.3), (189.4, 135.7), (200.8, 122.1), (203.5, 118.6),
    (205.9, 115), (207.9, 111.2), (209.5, 107.2), (210.6, 103.1), (211.4, 98.8), (211.8, 94.4), (211.9, 90),
    (211.7, 85.6), (210.4, 72.3), (204.6, 23.5),
]
DUALSENSE_TOUCHPAD = [
    (372.2, 24.3), (367.9, 62.7), (364.2, 88.2), (363, 93.1), (362.1, 95.5), (359.7, 100), (358.4, 102.2),
    (356.9, 104.2), (355.2, 105.9), (353.3, 107.4), (351.1, 108.6), (346.4, 110.4), (343.9, 111.1), (341.4, 111.6),
    (338.9, 111.9), (333.8, 112.1), (290, 112.6), (246.2, 112.1), (241.1, 111.9), (238.6, 111.6), (236.1, 111.1),
    (233.6, 110.4), (228.9, 108.6), (226.7, 107.4), (224.8, 105.9), (223.1, 104.2), (221.6, 102.2), (220.3, 100),
    (217.9, 95.5), (217, 93.1), (215.8, 88.2), (212.1, 62.7), (207.8, 24.3),
]
DUALSENSE_BUMPER = [
    (443.9, 26.6), (439.8, 23.3), (435.5, 20.1), (431, 17.3), (427.9, 15.6), (423.1, 13.5), (419.8, 12.3),
    (416.4, 11.4), (411.2, 10.4), (406, 10), (402.6, 10.1), (399.2, 10.4), (395.9, 11.1), (392.9, 12.3),
    (390.1, 13.8), (387.5, 15.7), (383.9, 19), (391.5, 36.1), (442.1, 41.8),
]


def xbox(p):
    """An Xbox Series controller: the left stick above the d-pad on the left, the face buttons above the right stick;
    the Xbox button (without its logo) at the top centre, View and Menu below it, Share between them."""
    for poly in (XBOX_BUMPER, [(579 - x, y) for x, y in XBOX_BUMPER]):
        fill_polys(p, [poly], OUTLINE), fill_polys(p, [_inset(poly, 2.5)], 72)
    traced_body(p, XBOX_OUTLINE)
    pro_stick(p, 166, 108, 33)
    p.paint(p.circle(228, 188, 39.3), OUTLINE), p.paint(p.circle(228, 188, 36.8), 33)   # the d-pad's dish
    pro_dpad(p, 228, 188)
    pro_stick(p, 358, 182, 33)
    for x, y, t in ((412, 78, 'Y'), (382, 109, 'X'), (444, 111, 'B'), (415, 142, 'A')):
        pro_face(p, x, y, t, r=14.9)
    small_button(p, 290, 61, 16)   # the Xbox button
    small_button(p, 255, 108, 10), small_button(p, 325, 108, 10)   # View, Menu
    pill_button(p, 290, 135, 12, 6)   # Share


XBOX = (xbox, FIT, {
    'ZL': (161, 28), 'ZR': (418, 28), 'L': (185, 30), 'R': (394, 30),
    'Minus': (255, 108), 'Plus': (325, 108), 'LStick': (166, 108), 'RStick': (358, 182),
    'CrossKey': (228, 188), 'ABXY': (413, 110)},
    {'CrossKey': 79, 'ABXY': 96})


def ps5(p):
    """A DualSense: the d-pad's four buttons and the face buttons high on the outside, the sticks low and inboard; the
    touchpad across the top between Create and Options, the PS button (without its logo) between the sticks, the mute
    button under it; the middle in a darker grey, as the device's is black."""
    for poly in (DUALSENSE_BUMPER, [(580 - x, y) for x, y in DUALSENSE_BUMPER]):
        fill_polys(p, [poly], OUTLINE), fill_polys(p, [_inset(poly, 2.5)], 72)
    traced_body(p, DUALSENSE_OUTLINE)
    fill_polys(p, [DUALSENSE_PANEL], 33)
    stroke(p, DUALSENSE_PANEL)
    stroke(p, _inset(DUALSENSE_OUTLINE, 1.5), 1.5)                  # the outline again over the panel's edge
    fill_polys(p, [DUALSENSE_TOUCHPAD], 62)
    stroke(p, DUALSENSE_TOUCHPAD, 1.3)
    for dx, dy, across in ((0, -22, 0), (0, 22, 0), (-22, 0, 1), (22, 0, 1)):   # the d-pad's four buttons
        w2, h2 = (14, 11) if across else (11, 14)
        p.paint(p.box(158 + dx, 97 + dy, w2 + 2, h2 + 2, 4.5), OUTLINE)
        p.paint(p.box(158 + dx, 97 + dy, w2, h2, 3.5), BUTTON)
    pro_stick(p, 222, 159, 27), pro_stick(p, 358, 159, 27)
    for i, (x, y) in enumerate(((422, 65), (390, 97), (454, 97), (422, 129))):   # triangle, square, circle, cross
        pro_face(p, x, y, symbol=i, r=11.6)
    for x in (193, 387):                                           # Create, Options
        p.paint(p.box(x, 48, 5.5, 10.5, 5.5), OUTLINE), p.paint(p.box(x, 48, 3.5, 8.5, 3.5), BUTTON)
    small_button(p, 290, 154, 8)                                         # PS
    pill_button(p, 290, 177, 9, 2.5)                                     # mute
    for dx in (-12, -4, 4, 12):                                          # the speaker
        for dy in (-3, 3):
            p.paint(p.circle(290 + dx, 127 + dy, 1.4), 72)


PS5 = (ps5, FIT, {
    'ZL': (156, 14), 'ZR': (424, 14), 'L': (176, 16), 'R': (404, 16),
    'Minus': (193, 53), 'Plus': (387, 53), 'LStick': (222, 159), 'RStick': (358, 159),
    'CrossKey': (158, 97), 'ABXY': (422, 97)},
    {'CrossKey': 72, 'ABXY': 91})


# The Steam Controller (2026), traced off a straight-down photo of one (levelled; its left and right halves averaged,
# the inner edges of the grips from the right one, as the left lies in a shadow) in the picture's coordinates, as the
# other devices are: the controller and its bumpers fill the box's height (73 % of TotK's box in its width: it is
# 1.37 times as wide as tall, the box 1.44), centred on x = 289.5. Its controls are measured off the same photo and
# drawn with the same parts as the Pro Controller's.
def _chaikin(poly, rounds):
    """Chaikin's corner cutting on a closed polygon: each pass replaces every corner by two points a quarter and three
    quarters along its edges, so the grips' straight runs become smooth curves without moving the outline much."""
    for _ in range(rounds):
        out = []
        n = len(poly)
        for i in range(n):
            (ax, ay), (bx, by) = poly[i], poly[(i + 1) % n]
            out.append((0.75 * ax + 0.25 * bx, 0.75 * ay + 0.25 * by))
            out.append((0.25 * ax + 0.75 * bx, 0.25 * ay + 0.75 * by))
        poly = out
    return poly


# The flat top, its rounded corners under the bumpers, the sides widening to the grips (widest 406.6 across, at
# y 232-244), the grips' round ends (lowest at y 321.3) and the flat-floored notch between them (y 262.7)
STEAM_OUTLINE_CORNERS = [
    (289.5, 25.3), (249.8, 25.6), (218.0, 26.4), (182.3, 28.1), (171.8, 29.1), (162.1, 30.4), (153.3, 32.3),
    (145.6, 34.9), (139.6, 38.1), (135.1, 41.6), (128.1, 49.1), (123.1, 57.0), (121.4, 61.0), (113.4, 84.8),
    (102.7, 124.5), (97.2, 148.4), (92.3, 172.2), (88.1, 203.9), (86.4, 223.8), (86.2, 231.7), (86.4, 251.6),
    (87.6, 267.5), (90.2, 279.4), (92.7, 287.3), (96.1, 295.2), (100.8, 303.2), (104.3, 307.1), (110.7, 312.8),
    (116.7, 316.5), (125.9, 319.6), (130.7, 320.5), (140.2, 321.3), (145.0, 320.9), (149.7, 319.6), (154.3, 317.3),
    (162.7, 311.2), (166.1, 308.0), (168.7, 304.8), (170.6, 301.6), (177.6, 285.7), (184.3, 273.0), (186.9, 269.8),
    (190.5, 266.8), (195.2, 264.4), (205.3, 263.1), (289.5, 262.7), (373.7, 263.1), (383.8, 264.4), (388.5, 266.8),
    (392.1, 269.8), (394.7, 273.0), (401.4, 285.7), (408.4, 301.6), (410.3, 304.8), (412.9, 308.0), (416.3, 311.2),
    (424.7, 317.3), (429.3, 319.6), (434.0, 320.9), (438.8, 321.3), (448.3, 320.5), (453.1, 319.6), (462.3, 316.5),
    (468.3, 312.8), (474.7, 307.1), (478.2, 303.2), (482.9, 295.2), (486.3, 287.3), (488.8, 279.4), (491.4, 267.5),
    (492.6, 251.6), (492.8, 231.7), (492.6, 223.8), (490.9, 203.9), (486.7, 172.2), (481.8, 148.4), (476.3, 124.5),
    (465.6, 84.8), (457.6, 61.0), (455.9, 57.0), (450.9, 49.1), (443.9, 41.6), (439.4, 38.1), (433.4, 34.9),
    (425.7, 32.3), (416.9, 30.4), (407.2, 29.1), (396.7, 28.1), (361.0, 26.4), (329.2, 25.6),
]
STEAM_OUTLINE = _chaikin(STEAM_OUTLINE_CORNERS, 2)
# The left bumper: a low crescent over the top corner, rising about 5 texels above the body (its lower edge lies under
# the body); the right one is its mirror image
STEAM_BUMPER = _chaikin([
    (194.2, 27.1), (190.2, 24.9), (182.3, 23.5), (176.4, 23.3), (170.4, 23.7), (162.5, 24.7), (152.5, 26.9),
    (147.8, 29.3), (142.6, 32.4), (137.4, 38.4), (135.5, 41.2), (140.6, 43.5), (158.5, 36.8), (186.3, 31.6),
], 2)
STEAM_BUMPER_R = [(579 - x, y) for x, y in STEAM_BUMPER]
STEAM_PAD_TILT = 8.7   # degrees each trackpad is turned, the left clockwise, the right the other way (as measured)


def rounded_poly(cx, cy, hw, hh, r, deg):
    """A rounded rectangle centred on (cx, cy), half sizes hw x hh, corner radius r, turned by deg (clockwise on
    screen)."""
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    pts = []
    for ex, ey, a0 in ((hw - r, hh - r, 0), (-(hw - r), hh - r, 90), (-(hw - r), -(hh - r), 180),
                       (hw - r, -(hh - r), 270)):
        for k in range(7):
            a = math.radians(a0 + 90 * k / 6)
            x, y = ex + r * math.cos(a), ey + r * math.sin(a)
            pts.append((cx + x * c - y * s, cy + x * s + y * c))
    return pts


def steam(p):
    """The Steam Controller (2026): the d-pad and the face buttons high on the outside, the sticks above two square
    trackpads, the Steam button at the top centre between the sticks, View and Menu either side of it, and the ...
    button between the trackpads; the bumpers over the top corners."""
    for poly in (STEAM_BUMPER, STEAM_BUMPER_R):
        fill_polys(p, [poly], OUTLINE), fill_polys(p, [_inset(poly, 2.5)], 72)
    traced_body(p, STEAM_OUTLINE)
    # the trackpads are square, turned in opposite directions, as on the controller
    for x, deg in ((207.0, STEAM_PAD_TILT), (372.0, -STEAM_PAD_TILT)):
        fill_polys(p, [rounded_poly(x, 193.4, 46.0, 47.3, 8, deg)], OUTLINE)
        fill_polys(p, [rounded_poly(x, 193.4, 44.0, 45.3, 6, deg)], PAD)
    pro_stick(p, 226.8, 109.8, 29), pro_stick(p, 352.2, 109.8, 29)
    steam_dpad(p, 158.7, 81.9)
    for x, y, t in ((422.3, 56.6, 'Y'), (397.5, 80.6, 'X'), (447.1, 80.6, 'B'), (422.3, 104.6, 'A')):
        pro_face(p, x, y, t, r=11.2)
    small_button(p, 289.5, 80.1, 12.7)   # the Steam button
    pill_button(p, 213.3, 51.5, 11.9, 3.4), pill_button(p, 365.7, 51.5, 11.9, 3.4)   # View, Menu
    pill_button(p, 289.5, 193.6, 16.3, 5.5)   # ...
    for dx in (-5, 0, 5):
        p.paint(p.circle(289.5 + dx, 193.6, 1.2), MARK)


def steam_dpad(p, x, y):
    """The d-pad: a plus of broad, round-ended arms."""
    p.paint(p.box(x, y, 32.6, 11.9, 4.5), OUTLINE), p.paint(p.box(x, y, 11.9, 32.6, 4.5), OUTLINE)
    p.paint(p.box(x, y, 30.6, 9.9, 3.5), BUTTON), p.paint(p.box(x, y, 9.9, 30.6, 3.5), BUTTON)
    for dx, dy in ((0, -21), (0, 21), (-21, 0), (21, 0)):
        p.paint(p.circle(x + dx, y + dy, 2.2), 72)


STEAM = (steam, FIT, {
    'ZL': (152.5, 29.7), 'ZR': (426.5, 29.7),
    'L': (176.4, 25.8), 'R': (402.6, 25.8),
    'Minus': (213.3, 51.5), 'Plus': (365.7, 51.5),
    'LStick': (226.8, 109.8), 'RStick': (352.2, 109.8), 'CrossKey': (158.7, 81.9), 'ABXY': (422.3, 80.6)},
    {'CrossKey': 65, 'ABXY': 76})


DEVICES = {'deck': DECK, 'xbox': XBOX, 'ps5': PS5, 'steam': STEAM}

# Each control on its own, in the drawing's coordinates (as the places above), for the Special Controls tips' circles
# (tools/action_guide.py): North / West / East / South are the face buttons by place, Home and Capture the device's
# buttons in their places (the Steam / Xbox / PS button; the ... / Share / touchpad).
def _dpad_arms(x, y, d):
    return {'DUp': (x, y - d), 'DDown': (x, y + d), 'DLeft': (x - d, y), 'DRight': (x + d, y)}


DETAIL = {
    'deck': {**_dpad_arms(48, 68, 10.5), 'North': (528, 51.2), 'West': (511.2, 68), 'East': (544.8, 68),
             'South': (528, 84.8), 'Home': (111, 185), 'Capture': (465, 185)},
    'xbox': {**_dpad_arms(228, 188, 22), 'North': (412, 78), 'West': (382, 109), 'East': (444, 111),
             'South': (415, 142), 'Home': (290, 61), 'Capture': (290, 135)},
    'ps5': {**_dpad_arms(158, 97, 22), 'North': (422, 65), 'West': (390, 97), 'East': (454, 97),
            'South': (422, 129), 'Home': (290, 154), 'Capture': (290, 97)},
    'steam': {**_dpad_arms(158.7, 81.9, 21), 'North': (422.3, 56.6), 'West': (397.5, 80.6), 'East': (447.1, 80.6),
              'South': (422.3, 104.6), 'Home': (289.5, 80.1), 'Capture': (289.5, 193.6)},
}


def controls(device):
    """{control: (x, y) in texels of the picture} of device: every control the Switch pictures have (see
    tools/action_guide.py SWITCH), placed as draw() places the drawing."""
    fn, (bx0, by0, bx1, by1), places, _ = DEVICES[device]
    fx0, fy0, fx1, fy1 = FIT
    s = min((fx1 - fx0) / (bx1 - bx0), (fy1 - fy0) / (by1 - by0))
    ox = (fx0 + fx1) / 2 - (bx0 + bx1) / 2 * s
    oy = (fy0 + fy1) / 2 - (by0 + by1) / 2 * s
    named = {k: places[k] for k in ('LStick', 'RStick', 'Minus', 'Plus', 'L', 'R', 'ZL', 'ZR')}
    named.update(DETAIL[device])
    return {k: (ox + x * s, oy + y * s) for k, (x, y) in named.items()}

   # runtime/romfs.c dev_names, ov_controls.c sets


DIAMOND = 0.95   # the Pro Controller's diamonds are about this much of its controls' extent across




def draw(device):
    """(RGBA bytes of the 580 x 340 picture, {control: (x, y) in its texels}, {'CrossKey', 'ABXY': the diamond's size
    in texels}) of device ('deck', 'xbox', 'ps5'): the drawing scaled to fill TotK's box (FIT) as its Pro Controller
    does, centred in it."""
    fn, (bx0, by0, bx1, by1), places, extents = DEVICES[device]
    fx0, fy0, fx1, fy1 = FIT
    s = min((fx1 - fx0) / (bx1 - bx0), (fy1 - fy0) / (by1 - by0))
    ox = (fx0 + fx1) / 2 - (bx0 + bx1) / 2 * s
    oy = (fy0 + fy1) / 2 - (by0 + by1) / 2 * s
    p = Paint(s, ox, oy)
    fn(p)
    return (p.rgba(), {name: p.at(*xy) for name, xy in places.items()},
            {name: e * s * DIAMOND for name, e in extents.items()})


# ---- the keyboard and mouse: the page for the keyboard prompts. Its picture is drawn here once with every key; the
# game (runtime/ov_controls.c) marks the keys bound to the page's buttons and draws the lines to them as the bindings
# change, so this also gives each key's place (KEY_NAMES ids, tools/button_icons.py).
from fontTools.pens.basePen import BasePen
from fontTools.pens.transformPen import TransformPen

KEY_U, KEY_GAP = 22.0, 2.0   # a key unit and the gap between keys, in texels
# A tenkeyless keyboard: (name or None for an unlabelled key, width in units; a gap is ('', units)), each row
KEY_ROWS = [
    [('', 0)] + [('esc', 1), ('', 1)] + [(f'f{i}', 1) for i in range(1, 5)] + [('', 0.5)] +
    [(f'f{i}', 1) for i in range(5, 9)] + [('', 0.5)] + [(f'f{i}', 1) for i in range(9, 13)],
    [('grave', 1)] + [(c, 1) for c in '1234567890'] + [('minus', 1), ('equals', 1), ('backspace', 2), ('', 0.25),
                                                       ('insert', 1), ('home', 1), ('pageup', 1)],
    [('tab', 1.5)] + [(c, 1) for c in 'qwertyuiop'] + [('lbracket', 1), ('rbracket', 1), ('backslash', 1.5),
                                                       ('', 0.25), ('delete', 1), ('end', 1), ('pagedown', 1)],
    [('capslock', 1.75)] + [(c, 1) for c in 'asdfghjkl'] + [('semicolon', 1), ('apostrophe', 1), ('enter', 2.25)],
    [('lshift', 2.25)] + [(c, 1) for c in 'zxcvbnm'] + [('comma', 1), ('period', 1), ('slash', 1), ('rshift', 2.75),
                                                       ('', 1.25), ('up', 1)],
    [('lctrl', 1.25), (None, 1.25), ('lalt', 1.25), ('space', 6.25), (None, 1.25), (None, 1.25), (None, 1.25),
     ('rctrl', 1.25), ('', 0.25), ('left', 1), ('down', 1), ('right', 1)],
]
KEY_LABELS = {'esc': 'ESC', 'grave': '`', 'backspace': 'BKSP', 'tab': 'TAB', 'capslock': 'CAPS', 'enter': 'ENTER',
              'lshift': 'SHIFT', 'rshift': 'SHIFT', 'lctrl': 'CTRL', 'rctrl': 'CTRL', 'lalt': 'ALT', 'space': '',
              'insert': 'INS', 'home': 'HOME', 'pageup': 'PGUP', 'delete': 'DEL', 'end': 'END', 'pagedown': 'PGDN',
              'up': '↑', 'down': '↓', 'left': '←', 'right': '→', 'minus': '-', 'equals': '=', 'lbracket': '[',
              'rbracket': ']', 'backslash': '\\', 'semicolon': ';', 'apostrophe': "'", 'comma': ',', 'period': '.',
              'slash': '/'}
KEYBOARD_AT = (16.0, 92.0)        # the keyboard's top left corner, texels
MOUSE_AT, MOUSE_SIZE = (512.0, 176.0), (62.0, 104.0)   # the mouse's centre and size


class _Flatten(BasePen):
    """Outlines flattened to closed polygons (curves in 8 steps)."""
    def __init__(self):
        super().__init__(None)
        self.polys = []

    def _moveTo(self, pt):
        self.polys.append([pt])

    def _lineTo(self, pt):
        self.polys[-1].append(pt)

    def _curveToOne(self, a, b, c):
        p0 = self.polys[-1][-1]
        for i in range(1, 9):
            t = i / 8; u = 1 - t
            self.polys[-1].append(tuple(u ** 3 * p0[k] + 3 * u * u * t * a[k] + 3 * u * t * t * b[k] + t ** 3 * c[k]
                                        for k in (0, 1)))

    def _qCurveToOne(self, a, b):
        p0 = self.polys[-1][-1]
        for i in range(1, 9):
            t = i / 8; u = 1 - t
            self.polys[-1].append(tuple(u * u * p0[k] + 2 * u * t * a[k] + t * t * b[k] for k in (0, 1)))


def fill_polys(p, polys, lum):
    """Polygons (texels, y down) filled in grey lum, nonzero winding, 4 sub-rows a texel and the spans' coverage."""
    edges = [(a, b) for poly in polys for a, b in zip(poly, poly[1:] + poly[:1]) if a[1] != b[1]]
    if not edges:
        return
    y0 = max(int(min(min(a[1], b[1]) for a, b in edges)), 0)
    y1 = min(int(max(max(a[1], b[1]) for a, b in edges)) + 1, p.h)
    for y in range(y0, y1):
        cover = {}
        for sub in range(4):
            sy = y + (sub + 0.5) / 4
            xs = sorted((a[0] + (sy - a[1]) * (b[0] - a[0]) / (b[1] - a[1]), 1 if b[1] > a[1] else -1)
                        for a, b in edges if min(a[1], b[1]) <= sy < max(a[1], b[1]))
            winding, start = 0, None
            for x, d in xs:
                if winding == 0:
                    start = x
                winding += d
                if winding == 0:
                    for px in range(max(int(start), 0), min(int(x) + 1, p.w)):
                        c = min(x, px + 1) - max(start, px)
                        if c > 0:
                            cover[px] = cover.get(px, 0) + c / 4
        for px, c in cover.items():
            p._over(y * p.w + px, min(c, 1.0), lum)


def text(p, glyphs, s, cx, cy, cap, max_w, lum):
    """s in the game's text font (glyphs: button_icons.Glyphs), centred on (cx, cy) in texels, at most cap high and
    max_w wide."""
    parts, x, ink = [], 0.0, [1e9, 1e9, -1e9, -1e9]
    for ch in s:
        rec, b, upm, advance = glyphs.outline(ch)
        k = 1000 / upm
        parts.append((rec, k, x))
        ink = [min(ink[0], x + b[0] * k), min(ink[1], b[1] * k), max(ink[2], x + b[2] * k), max(ink[3], b[3] * k)]
        x += advance * k * 0.96
    w, h = ink[2] - ink[0], ink[3] - ink[1]
    if w <= 0 or h <= 0:
        return
    # sized by the font's capitals, not the ink, so punctuation stays punctuation-sized; centred as a capital would be
    rec, b, upm, _ = glyphs.outline('H')
    capital = (b[3] - b[1]) * 1000 / upm
    k = min(cap / capital, max_w / w)
    ox, oy = cx - (ink[0] + w / 2) * k, cy + capital / 2 * k   # font y up, texels y down; the baseline under the centre
    flat = _Flatten()
    for rec, kk, xx in parts:
        rec.replay(TransformPen(flat, (k * kk, 0, 0, -k * kk, ox + xx * k, oy)))
    fill_polys(p, flat.polys, lum)


def keyboard(glyphs):
    """(RGBA of the keyboard and mouse picture, {key name: (x0, y0, x1, y1) in texels}, the mouse's (x0, y0, x1, y1))."""
    p = Paint()
    kx, ky = KEYBOARD_AT
    width = max(sum(w for _, w in row) for row in KEY_ROWS) * KEY_U
    height = (len(KEY_ROWS) + 0.5) * KEY_U
    p.paint(('box', (kx + width / 2, ky + height / 2, width / 2 + 7, height / 2 + 7), 8.0), OUTLINE)
    p.paint(('box', (kx + width / 2, ky + height / 2, width / 2 + 4, height / 2 + 4), 6.0), BODY)
    keys = {}
    for r, row in enumerate(KEY_ROWS):
        x, y = kx, ky + r * KEY_U + (0.5 * KEY_U if r else 0)
        for name, units in row:
            w = units * KEY_U
            if name != '':
                x0, y0, x1, y1 = x + KEY_GAP / 2, y + KEY_GAP / 2, x + w - KEY_GAP / 2, y + KEY_U - KEY_GAP / 2
                cx, cy, hw, hh = (x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2
                p.paint(('box', (cx, cy, hw, hh), 3.0), DARK)
                p.paint(('box', (cx, cy - 1, hw - 1.5, hh - 2), 2.5), BUTTON)
                if name:
                    keys[name] = (x0, y0, x1, y1)
                    label = KEY_LABELS.get(name, name.upper())
                    if label:
                        try:
                            text(p, glyphs, label, cx, cy - 1, (8.5 if len(label) == 1 else 6.0), w - 7, DARK)
                        except (KeyError, ZeroDivisionError):
                            pass
            x += w
    # the mouse: its body, the left and right buttons split by the wheel, two side buttons on its left
    mx, my = MOUSE_AT
    mw, mh = MOUSE_SIZE
    p.paint(('box', (mx, my, mw / 2 + 3, mh / 2 + 3), mw / 2 + 3), OUTLINE)
    p.paint(('box', (mx, my, mw / 2, mh / 2), mw / 2), BODY)
    split = my - mh * 0.08
    keys['mouse_l'] = (mx - mw / 2 + 4, my - mh / 2 + 4, mx - 2, split)
    keys['mouse_r'] = (mx + 2, my - mh / 2 + 4, mx + mw / 2 - 4, split)
    keys['mouse_m'] = (mx - 4, my - mh / 2 + 18, mx + 4, my - mh / 2 + 40)
    keys['mouse_x1'] = (mx - mw / 2 - 2, my + 4, mx - mw / 2 + 4, my + 18)
    keys['mouse_x2'] = (mx - mw / 2 - 2, my - 14, mx - mw / 2 + 4, my)
    for name in ('mouse_l', 'mouse_r'):
        x0, y0, x1, y1 = keys[name]
        p.paint(('box', ((x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2), 6.0), BUTTON)
    for name in ('mouse_m', 'mouse_x1', 'mouse_x2'):
        x0, y0, x1, y1 = keys[name]
        p.paint(('box', ((x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2, (y1 - y0) / 2), 2.5), DARK)
        p.paint(('box', ((x0 + x1) / 2, (y0 + y1) / 2, (x1 - x0) / 2 - 1.2, (y1 - y0) / 2 - 1.2), 2.0), BUTTON)
    return p.rgba(), keys, (mx - mw / 2, my - mh / 2, mx + mw / 2, my + mh / 2)
