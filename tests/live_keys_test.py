"""tools/button_icons.py KEY_NAMES lists the keys in runtime/input_map.c's id order (key_names): the keycap of key id i
is at LIVE_KEY_BASE + i, and tools/controller_art.py names each key of the keyboard picture by the same names.
Run with .venv-py314 (button_icons needs fontTools)."""
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import button_icons  # noqa: E402


def runtime_key_names():
    """The names of runtime/input_map.c's key_names by id: each [KEY_x] = starts a group of consecutive ids."""
    src = (ROOT / 'runtime' / 'input_map.c').read_text(encoding='utf-8')
    table = src[src.index('static const char *const key_names[KEY_COUNT]'):]
    table = table[table.index('{') + 1:table.index('};')]
    enum = (ROOT / 'runtime' / 'input_map.h').read_text(encoding='utf-8')
    enum = enum[enum.index('KEY_NONE = 0,'):enum.index('KEY_COUNT')]
    ids = {name: i for i, name in enumerate(re.findall(r'\b(KEY_\w+)', enum))}
    names, at = {}, None
    for token in re.findall(r'\[(KEY_\w+)\]\s*=|"([^"]*)"', table):
        if token[0]:
            at = ids[token[0]]
        else:
            names[at] = token[1]
            at += 1
    return [names.get(i) for i in range(len(ids))]


class LiveKeysTest(unittest.TestCase):
    def test_key_names_follow_the_runtime_ids(self):
        self.assertEqual(list(button_icons.KEY_NAMES), runtime_key_names())

    def test_keycaps_fit_below_the_style_blocks(self):
        top = button_icons.LIVE_KEY_BASE + len(button_icons.KEY_NAMES)
        self.assertGreaterEqual(button_icons.LIVE_KEY_BASE, button_icons.BUTTON_LAST + 1)
        self.assertLessEqual(top, button_icons.LIVE_BASE)


if __name__ == '__main__':
    unittest.main()
