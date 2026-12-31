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

    def link_script(self, link, script):
        """The output lines of a script with $link, the shell's object for a link in a folder with any letters."""
        script = """
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$folder = (New-Object -ComObject Shell.Application).NameSpace([IO.Path]::GetDirectoryName($env:TOTK_LINK))
$link = $folder.ParseName([IO.Path]::GetFileName($env:TOTK_LINK)).GetLink
""" + script
        output = subprocess.check_output(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', script],
                                         env=dict(os.environ, TOTK_LINK=str(link)), encoding='utf-8')
        return output.splitlines()

    def test_real_link(self):
        # No code page but UTF-8 holds Cyrillic, Japanese and Thai letters together, so the second pair fails where a
        # path goes through the system's.
        for game_name, folder_name in (("user's & game", 'links'), ('Игры ゲーム เกม', 'Стол デスク โต๊ะ')):
            with self.subTest(game=game_name), tempfile.TemporaryDirectory() as temp:
                root = Path(temp).resolve()
                game, folder = root / game_name, root / folder_name
                game.mkdir(), folder.mkdir()
                exe = game / 'totk.exe'
                exe.touch()
                with mock.patch.object(shortcuts, '_folder', return_value=folder):
                    self.assertEqual(shortcuts.create_shortcuts(game, start_menu=True, desktop=False), [])
                self.assertEqual([p.name for p in folder.iterdir()], ['TotK Recomp.lnk'])
                self.assertEqual(self.link_script(folder / 'TotK Recomp.lnk', '$link.Path; $link.WorkingDirectory'),
                                 [str(exe), str(game)])

    def test_an_existing_link_keeps_what_the_player_set(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            link, old, new = root / 'TotK Recomp.lnk', root / 'old.exe', root / 'totk.exe'
            old.touch(), new.touch()
            shortcuts._save(link, old)
            # Ctrl+Alt+Z, maximized, a comment
            self.link_script(link, "$link.Hotkey = 1626; $link.ShowCommand = 3; $link.Description = 'mine'; "
                                   "$link.Arguments = '--old'; $link.Save()")
            shortcuts._save(link, new)
            self.assertEqual(self.link_script(link, '$link.Path; $link.Hotkey; $link.ShowCommand; $link.Description; '
                                                    '"[$($link.Arguments)]"'), [str(new), '1626', '3', 'mine', '[]'])

    def test_a_damaged_link_is_replaced(self):
        for before in (b'', b'not a link'):
            with self.subTest(before=before), tempfile.TemporaryDirectory() as temp:
                link, exe = Path(temp).resolve() / 'TotK Recomp.lnk', Path(temp).resolve() / 'totk.exe'
                link.write_bytes(before)
                exe.touch()
                shortcuts._save(link, exe)
                self.assertEqual(self.link_script(link, '$link.Path'), [str(exe)])

    def test_a_failed_run_leaves_no_empty_link(self):
        with tempfile.TemporaryDirectory() as temp:
            link = Path(temp) / 'TotK Recomp.lnk'

            def run(*args, **kwargs):   # the script made the file and failed before it saved the link
                link.touch()
                return subprocess.CompletedProcess([], 1, '', 'denied')

            with mock.patch.object(shortcuts.subprocess, 'run', side_effect=run), self.assertRaises(OSError):
                shortcuts._save(link, Path(temp) / 'totk.exe')
            self.assertFalse(link.exists())


if __name__ == '__main__':
    unittest.main()
