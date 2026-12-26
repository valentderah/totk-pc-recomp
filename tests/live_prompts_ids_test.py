"""The live prompts' code points agree between the font tools/make_romfs_patches.py --prompts live writes and the
runtime that picks glyphs from it (runtime/prompts_live.c): tools/button_icons.py KEY_NAMES lists the keys in
runtime/input_map.c's id order (the keycap of key id i is at LIVE_KEY_BASE + i), the block constants are the same on
both sides, the PL_VAR_* blocks follow LIVE_STYLES, and every range fits the private use area without overlapping.

    python tests/live_prompts_ids_test.py

Reads the sources only (button_icons.py's constants without importing it, so no fontTools); no game files, no build.
"""
import ast
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CONSTANTS = ('LIVE_STYLES', 'BUTTON_FIRST', 'BUTTON_LAST', 'LIVE_BASE', 'LIVE_BLOCK', 'LIVE_KEY_BASE', 'DIAMOND_GLYPHS', 'KEY_NAMES')
# PL_VAR_* suffix (runtime/prompts_live.h) -> its LIVE_STYLES name
VARIANTS = {'NINTENDO': 'nintendo', 'XBOX': 'xbox', 'XBOX_LABEL': 'xbox-label', 'PS': 'playstation',
            'PS_XBOX': 'playstation-xbox', 'PC': 'pc', 'DECK': 'deck', 'DECK_LABEL': 'deck-label', 'STEAM': 'steam',
            'STEAM_LABEL': 'steam-label'}


def tool_constants():
    """CONSTANTS as tools/button_icons.py assigns them at module level (literals only, run without its imports)."""
    tree = ast.parse((ROOT / 'tools' / 'button_icons.py').read_text(encoding='utf-8'))
    keep = [node for node in tree.body if isinstance(node, ast.Assign)
            and all(isinstance(t, (ast.Name, ast.Tuple)) for t in node.targets)
            and {n.id for t in node.targets for n in ast.walk(t) if isinstance(n, ast.Name)} & set(CONSTANTS)]
    space = {}
    exec(compile(ast.Module(body=keep, type_ignores=[]), 'button_icons.py', 'exec'), {'__builtins__': {'range': range}},
         space)
    return space


def runtime_defines():
    """The #define NAME 0x...u of runtime/prompts_live.c."""
    src = (ROOT / 'runtime' / 'prompts_live.c').read_text(encoding='utf-8')
    return {name: int(value, 16) for name, value in re.findall(r'#define (\w+) (0x[0-9A-Fa-f]+)u?\b', src)}


def runtime_variants():
    """{PL_VAR_ suffix: value} of runtime/prompts_live.h."""
    src = (ROOT / 'runtime' / 'prompts_live.h').read_text(encoding='utf-8')
    return {name: int(value) for name, value in re.findall(r'PL_VAR_(\w+)\s*=\s*(\d+)', src)}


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


class LivePromptsIdsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tool = tool_constants()
        cls.runtime = runtime_defines()

    def test_key_names_follow_the_runtime_ids(self):
        self.assertEqual(list(self.tool['KEY_NAMES']), runtime_key_names())

    def test_block_constants_match(self):
        for name in ('BUTTON_FIRST', 'BUTTON_LAST', 'LIVE_BASE', 'LIVE_BLOCK', 'LIVE_KEY_BASE'):
            with self.subTest(name=name):
                self.assertEqual(self.tool[name], self.runtime[name])

    def test_diamond_symbols_are_the_text_fonts_own_glyphs(self):
        # runtime/prompts_diamond.c shows the PlayStation face buttons as button_icons.DIAMOND_GLYPHS (× ○ □ △ order)
        g = self.tool['DIAMOND_GLYPHS']
        self.assertEqual(len(set(g.values())), 4)
        src = (ROOT / 'runtime' / 'prompts_diamond.c').read_text(encoding='utf-8')
        want = ', '.join('0x%04X' % g[s] for s in '×○□△')
        self.assertIn('ps[4] = {%s}' % want, src)

    def test_release_and_setup_carry_the_tools_the_live_folder_loads(self):
        # make_romfs_patches.py --prompts live loads these by name from its own folder: a packaged setup without them
        # stops, the old live folder is removed first, and the key must change when the art does
        src = (ROOT / 'tools' / 'make_romfs_patches.py').read_text(encoding='utf-8')
        loaded = re.search(r"for name in \(([^)]*)\):\s*spec = importlib\.util\.spec_from_file_location\(name, "
                           r"Path\(__file__\)\.with_name\(name \+ '\.py'\)\)", src)
        self.assertIsNotNone(loaded, 'the live tools are no longer loaded by name')
        names = re.findall(r"'(\w+)'", loaded.group(1))
        self.assertEqual(len(names), 4)
        release = (ROOT / 'tools' / 'make_release.py').read_text(encoding='utf-8')
        steps = (ROOT / 'installer' / 'steps.py').read_text(encoding='utf-8')
        for name in names:
            with self.subTest(tool=name):
                self.assertIn("'%s.py'" % name, release.split('TOOLS_FILES = ')[1].split(']')[0])
                self.assertIn("'%s.py'" % name, steps.split('LIVE_PROMPT_TOOLS = ')[1].split(')')[0])

    def test_variants_follow_live_styles(self):
        variants = runtime_variants()
        count = variants.pop('COUNT')
        self.assertEqual(count, len(self.tool['LIVE_STYLES']))
        self.assertEqual({VARIANTS[name]: value for name, value in variants.items()},
                         {style: i for i, style in enumerate(self.tool['LIVE_STYLES'])})

    def test_tool_variant_blocks_follow_live_styles(self):
        # make_romfs_patches.py --prompts live writes one block per LIVE_STYLES entry in this order: the drawing set of
        # each, and KEY_GLYPHS (the face letters swapped) for the by-position ones
        src = (ROOT / 'tools' / 'make_romfs_patches.py').read_text(encoding='utf-8')
        block = src[src.index('        variants = [', src.index('if live:')):]
        block = block[:block.index('        ]')]
        rows = [line.strip() for line in block.splitlines()[1:] if line.strip()]
        want = {'nintendo': ('({}, ())', None), 'xbox': ('xbox_icons', True), 'xbox-label': ('xbox_icons', False),
                'playstation': ("playstation_icons(glyphs, advances, 'nintendo')", False),
                'playstation-xbox': ("playstation_icons(glyphs, advances, 'xbox')", False),
                'pc': ('pc_icons', False), 'deck': ('deck_icons', True), 'deck-label': ('deck_icons', False),
                'steam': ('steam_controller_icons', True), 'steam-label': ('steam_controller_icons', False)}
        self.assertEqual(len(rows), len(self.tool['LIVE_STYLES']))
        for style, row in zip(self.tool['LIVE_STYLES'], rows):
            with self.subTest(style=style):
                drawing, swapped = want[style]
                self.assertIn(drawing, row)
                if swapped is not None:
                    self.assertEqual('KEY_GLYPHS' in row, swapped)

    def test_ranges_fit_the_private_use_area(self):
        t = self.tool
        self.assertLess(t['BUTTON_LAST'] - t['BUTTON_FIRST'], t['LIVE_BLOCK'])   # a block holds every button
        self.assertGreater(t['LIVE_KEY_BASE'], t['BUTTON_LAST'])
        self.assertLessEqual(t['LIVE_KEY_BASE'] + len(t['KEY_NAMES']), t['LIVE_BASE'])
        self.assertLessEqual(t['LIVE_BASE'] + t['LIVE_BLOCK'] * len(t['LIVE_STYLES']), 0xF900)


if __name__ == '__main__':
    unittest.main()
