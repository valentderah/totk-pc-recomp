"""Exercise Linux desktop entries in temporary user directories."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from installer import shortcuts  # noqa: E402


class LinuxShortcuts(unittest.TestCase):
    def setUp(self):
        root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.game = root / "player's game 100%"
        self.game.mkdir()
        (self.game / 'totk').touch()
        self.desktop = root / 'User Desktop'
        self.desktop.mkdir()
        self.menu = root / 'data' / 'applications'
        self.enterContext(mock.patch.dict(os.environ, XDG_DATA_HOME=str(self.menu.parent)))
        self.enterContext(mock.patch.object(sys, 'platform', 'linux'))
        self.enterContext(mock.patch.object(shortcuts, '_folder', side_effect=AssertionError('Windows shell')))
        result = subprocess.CompletedProcess(['xdg-user-dir', 'DESKTOP'], 0, stdout=str(self.desktop) + '\n')
        self.run_command = self.enterContext(mock.patch.object(subprocess, 'run', return_value=result))

    def test_both_entries_launch_the_installed_game(self):
        self.assertEqual(shortcuts.create_shortcuts(self.game, start_menu=True, desktop=True), [])
        menu, = self.menu.glob('*.desktop')
        desktop, = self.desktop.glob('*.desktop')
        entry = menu.read_text(encoding='utf-8')
        self.assertEqual(desktop.read_text(encoding='utf-8'), entry)
        self.assertIn('[Desktop Entry]', entry.splitlines())
        self.assertIn('Type=Application', entry.splitlines())
        exe = str(self.game / 'totk').replace('\\', '\\\\\\\\').replace('%', '%%')
        self.assertIn(f'Exec=/usr/bin/env -- "{exe}"', entry.splitlines())
        if os.name == 'posix':
            self.assertTrue(os.access(desktop, os.X_OK))

    def test_menu_only(self):
        self.assertEqual(shortcuts.create_shortcuts(self.game, start_menu=True, desktop=False), [])
        self.assertEqual(len(list(self.menu.glob('*.desktop'))), 1)
        self.assertEqual(list(self.desktop.iterdir()), [])
        self.run_command.assert_not_called()

    def test_menu_failure_still_creates_desktop_entry(self):
        self.menu.parent.mkdir()
        self.menu.touch()
        errors = shortcuts.create_shortcuts(self.game, start_menu=True, desktop=True)
        self.assertEqual(len(errors), 1)
        self.assertEqual(len(list(self.desktop.glob('*.desktop'))), 1)


if __name__ == '__main__':
    unittest.main()
