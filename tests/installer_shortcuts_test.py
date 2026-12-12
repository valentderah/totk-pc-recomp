"""Exercise Windows shortcut creation without touching the actual Start menu or desktop."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from installer import shortcuts  # noqa: E402


@unittest.skipUnless(os.name == 'nt', 'Windows shortcuts')
class Shortcuts(unittest.TestCase):
    def test_choices(self):
        for start_menu in (False, True):
            for desktop in (False, True):
                with self.subTest(start_menu=start_menu, desktop=desktop), \
                        mock.patch.object(shortcuts, '_folder', side_effect=lambda n: Path(str(n))), \
                        mock.patch.object(shortcuts, '_save') as save:
                    errors = shortcuts.create_shortcuts(Path.cwd(), start_menu=start_menu, desktop=desktop)
                    self.assertEqual(errors, [])
                    self.assertEqual([call.args[0].parent for call in save.call_args_list],
                                     [Path(str(n)) for n, on in [(2, start_menu), (16, desktop)] if on])

    def test_partial_failure(self):
        with mock.patch.object(shortcuts, '_folder', side_effect=[OSError('denied'), Path.cwd()]), \
                mock.patch.object(shortcuts, '_save') as save:
            errors = shortcuts.create_shortcuts(Path.cwd(), start_menu=True, desktop=True)
            self.assertEqual(errors, ['Programs: denied'])
            save.assert_called_once()

    def test_real_link(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            game = root / "user's & game"
            game.mkdir()
            exe = game / 'totk.exe'
            exe.touch()
            with mock.patch.object(shortcuts, '_folder', return_value=root):
                self.assertEqual(shortcuts.create_shortcuts(game, start_menu=True, desktop=False), [])
            link, = root.glob('*.lnk')
            script = """
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$link = (New-Object -ComObject WScript.Shell).CreateShortcut($env:TOTK_LINK)
$link.TargetPath
$link.WorkingDirectory
"""
            output = subprocess.check_output(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
                                             env=dict(os.environ, TOTK_LINK=str(link)), encoding='utf-8')
            self.assertEqual(list(map(Path, output.splitlines())), [exe, game])


if __name__ == '__main__':
    unittest.main()
