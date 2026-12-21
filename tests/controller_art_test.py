"""tools/controller_art.py: each device's picture has the size the page expects, every control the Controls page's lines
point at lies inside it and the keyboard picture has a key for every name the live prompts can bind. The text is drawn
with a stand-in font here (no game files). Run with .venv-py314 (the keyboard picture's text uses fontTools pens)."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import controller_art  # noqa: E402


class SquareGlyph:
    """A glyph that is a filled square of the advance's width and the capital's height, replayed into any pen."""
    def replay(self, pen):
        for i, pt in enumerate(((0, 0), (500, 0), (500, 700), (0, 700))):
            (pen.moveTo if i == 0 else pen.lineTo)(pt)
        pen.closePath()


class SquareFont:
    def outline(self, ch):
        return SquareGlyph(), (0, 0, 500, 700), 1000, 600


class ControllerArtTest(unittest.TestCase):
    def test_pictures_are_the_pages_size_and_have_a_place_for_every_line(self):
        for device in controller_art.DEVICES:
            with self.subTest(device=device):
                rgba, places, extents = controller_art.draw(device)
                self.assertEqual(len(rgba), controller_art.W * controller_art.H * 4)
                self.assertTrue(any(rgba[3::4]), 'nothing drawn')
                for name in controller_art.BUTTONS:
                    self.assertIn(name, places)
                for name, (x, y) in places.items():
                    self.assertTrue(0 <= x < controller_art.W and 0 <= y < controller_art.H, f'{name} at {x},{y}')
                self.assertEqual(set(extents), {'CrossKey', 'ABXY'})

    def test_controls_agree_with_where_draw_puts_them(self):
        for device in controller_art.DEVICES:
            with self.subTest(device=device):
                _, places, _ = controller_art.draw(device)
                controls = controller_art.controls(device)
                for name in ('LStick', 'RStick', 'Minus', 'Plus', 'L', 'R', 'ZL', 'ZR'):
                    self.assertAlmostEqual(controls[name][0], places[name][0], places=6)
                    self.assertAlmostEqual(controls[name][1], places[name][1], places=6)

    def test_the_keyboard_has_a_key_for_each_bindable_name(self):
        import button_icons
        rgba, keys, mouse = controller_art.keyboard(SquareFont())
        self.assertEqual(len(rgba), controller_art.W * controller_art.H * 4)
        # the picture is a tenkeyless keyboard: only the number pad has no place in it
        missing = {n for n in button_icons.KEY_NAMES if n and n not in keys}
        self.assertTrue(all(n.startswith('num') for n in missing), sorted(missing))
        for name, (x0, y0, x1, y1) in keys.items():
            self.assertTrue(0 <= x0 < x1 <= controller_art.W and 0 <= y0 < y1 <= controller_art.H, name)
        self.assertEqual(len(mouse), 4)


if __name__ == '__main__':
    unittest.main()
