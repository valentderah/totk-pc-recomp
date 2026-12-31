"""RecompLauncher support: recomplauncher.json against the setup it drives, and installer/recomplauncher.py's translation
of the setup's events into the launcher's lines. No game files, no tools; stdlib only.

Run: python tests/recomplauncher_test.py
"""
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer import recomplauncher as rl, steps  # noqa: E402
from installer.events import load_catalog  # noqa: E402

MANIFEST = json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))


class ManifestTest(unittest.TestCase):
    def test_paths_name_the_game_folder_the_setup_installs_to(self):
        text = json.dumps(MANIFEST)
        for path in re.findall(r'\{install\}/([^"/]+)', text):
            self.assertEqual(path, rl.GAME_DIR)
        self.assertEqual(MANIFEST['folders']['game'], [{'path': '{install}/' + rl.GAME_DIR}])

    def test_start_and_prepare_run_the_shipped_programs(self):
        # The launcher's guide: start.program is the program the release ships (TotK-Setup.exe --play, AppRun --play),
        # never the built game; the AppImage entry stands for its AppRun.
        launcher = (ROOT / 'installer' / 'launcher' / 'launcher.c').read_text(encoding='utf-8')
        apprun = (ROOT / 'tools' / 'make_release_linux.py').read_text(encoding='utf-8')
        release = (ROOT / 'tools' / 'make_release.py').read_text(encoding='utf-8')
        self.assertEqual(MANIFEST['start'], {'program': ['TotK-Setup.exe', 'TotK-Setup-x86_64.AppImage'],
                                             'args': ['--play'],
                                             'opens': 'game'})
        self.assertIn('L"--play"', launcher)
        self.assertIn(f'"$HERE/{rl.GAME_DIR}/totk"', apprun)
        self.assertIn('if [ "$1" = "--play" ]', apprun)
        # RecompLauncher runs the first name its install folder holds. The AppImage goes first, and the AppImage ships
        # no recomplauncher.cmd: one in the unpacked AppImage made the launcher run the setup step under Proton.
        self.assertEqual(MANIFEST['prepare']['program'], ['TotK-Setup-x86_64.AppImage', 'recomplauncher.cmd'])
        self.assertIn("'recomplauncher.cmd'", release)
        start = release.index('def build_sources(')
        self.assertNotIn('write_recomplauncher', release[start:release.index('\ndef ', start)])
        self.assertNotIn('recomplauncher.cmd', apprun)
        self.assertIn('if [ "$1" = "--launcher-prepare" ]', apprun)

    def test_input_ids_are_the_ones_errors_name(self):
        ids = {i['id'] for i in MANIFEST['inputs']}
        self.assertLessEqual(set(rl.INPUT_IDS.values()) | set(rl.ERROR_INPUTS.values()), ids)

    def test_prepare_arguments_parse(self):
        args = []
        for a in MANIFEST['prepare']['args']:
            args.append(a.replace('{input:', 'X').replace('}', ''))
        for option in MANIFEST['prepare']['options']:
            args += option['args']
        with mock.patch.object(rl, 'prepare', side_effect=lambda a: a) as run:
            parsed = rl.main(args)
        run.assert_called_once()
        self.assertEqual((parsed.base, parsed.update, parsed.keys, parsed.firmware), ('Xgame', 'Xupdate', 'Xkeys',
                                                                                     'Xfirmware'))
        self.assertTrue(parsed.dlss and parsed.fsr)

    def test_settings_write_keys_the_game_reads(self):
        example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
        sections = set(re.findall(r'^\[(.+)\]$', example, re.MULTILINE))
        for setting in MANIFEST['settings']:
            for choice in setting['choices']:
                for key in choice['set']:
                    section, name = key.split('/')
                    with self.subTest(key=key):
                        self.assertIn(section, sections)
                        self.assertRegex(example, rf'(?m)^# {re.escape(name)} = ')

    def test_languages_are_the_setups(self):
        setting = next(s for s in MANIFEST['settings'] if s['id'] == 'language')
        codes = [c['set']['language/lang'] for c in setting['choices']]
        self.assertEqual(sorted(codes), sorted(steps.ini.LANGUAGES))

    def test_game_and_update_inputs_check_title_ids(self):
        expected = json.loads((ROOT / 'tools' / 'data' / 'expected-v1.0.0.json').read_text(encoding='utf-8'))
        game = next(i for i in MANIFEST['inputs'] if i['id'] == 'game')
        update = next(i for i in MANIFEST['inputs'] if i['id'] == 'update')
        self.assertEqual(game['check']['ids'], [expected['title_id']])
        self.assertEqual(update['check']['ids'], [steps.UPDATE_TITLE_ID])


class TranslatorTest(unittest.TestCase):
    def run_events(self, events):
        lines, now = [], [0.0]
        t = rl.Translator(lines.append, catalog=load_catalog(), clock=lambda: now[0])
        for e in events:
            now[0] += 10
            t.event(e)
        return lines

    def test_progress_counts_only_the_steps_the_plan_runs(self):
        lines = self.run_events([
            {'type': 'start', 'steps': ['check', 'extract', 'compile', 'cleanup']},
            {'type': 'plan', 'run': ['check', 'compile', 'cleanup']},
            {'type': 'step', 'step': 'check', 'state': 'started'},
            {'type': 'step', 'step': 'check', 'state': 'done'},
            {'type': 'step', 'step': 'extract', 'state': 'skipped'},
            {'type': 'step', 'step': 'compile', 'state': 'started'},
            {'type': 'progress', 'step': 'compile', 'phase': 'objects', 'done': 50, 'total': 100},
            {'type': 'step', 'step': 'compile', 'state': 'done'},
            {'type': 'step', 'step': 'cleanup', 'state': 'started'},
            {'type': 'step', 'step': 'cleanup', 'state': 'done'},
            {'type': 'end', 'result': 'ok'},
        ])
        shares = [float(line.split()[1]) for line in lines]
        self.assertTrue(all(line.startswith('progress ') for line in lines), lines)
        self.assertEqual(shares, sorted(shares))
        total = rl.WEIGHTS['check'] + rl.WEIGHTS['compile'] + rl.WEIGHTS['cleanup']
        self.assertAlmostEqual(shares[2], (rl.WEIGHTS['check'] + rl.WEIGHTS['compile'] / 2) / total, places=3)
        self.assertEqual(lines[-1], 'progress 1.000 ' + load_catalog()['ui.result_ok'])

    def test_refused_input_gives_wrong_input(self):
        cases = [({'id': 'check.keys_wrong', 'params': {'input': 'update'}}, 'update'),
                 ({'id': 'check.not_game_file', 'params': {'input': 'base'}}, 'game'),
                 ({'id': 'check.keys_unreadable', 'params': {}}, 'keys'),
                 ({'id': 'check.firmware_empty', 'params': {'path': 'x'}}, 'firmware'),
                 ({'id': 'check.disk_space', 'params': {'path': 'x', 'need_gb': 1, 'free_gb': 0}}, None)]
        for error, which in cases:
            with self.subTest(id=error['id']):
                lines = self.run_events([{'type': 'error', **error}, {'type': 'end', 'result': 'failed'}])
                wrong = [line for line in lines if line.startswith('wrong-input ')]
                self.assertEqual([w.split()[1] for w in wrong], [which] if which else [])
                self.assertNotIn('{', lines[0])


class LanguageTest(unittest.TestCase):
    def test_ini_choice_then_recorded_then_system(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            with mock.patch.object(rl, 'windows_ui_language', return_value='de'):
                self.assertEqual(rl.game_language(dest), 'de')
                (dest / 'totk-install.json').write_text('{}')
                self.assertIsNone(rl.game_language(dest))
                (dest / 'totk.ini').write_text('[language]\nlang = zh-CN\n')
                self.assertEqual(rl.game_language(dest), 'zh-Hans')

    def test_automatic_ini_is_preserved_for_a_first_install(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'totk.ini').write_text('[language]\nlocale = zh-TW\n')
            with mock.patch.object(rl, 'windows_ui_language', return_value='de'):
                self.assertEqual(rl.game_language(dest), 'auto')

    def test_update_uses_recorded_language_for_unknown_ini_code(self):
        args = SimpleNamespace(base=None, update=None, keys=None, firmware=None, dlss=False, fsr=False)
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            state = {'lang': 'fr'}
            (dest / 'totk-install.json').write_text(json.dumps(state))
            path = dest / 'totk.ini'
            path.write_text('lang = pt_BR\n')
            command = rl.setup_command(args, dest.parent, dest)
            self.assertNotIn('--lang', command)
            ctx = SimpleNamespace(mode='update', dest=dest, state=state, options=SimpleNamespace(lang=None))
            self.assertEqual(steps.requested_lang(ctx), 'fr')
            path.write_text('locale = fr-CA\n')
            self.assertEqual(rl.game_language(dest), 'auto')

    def test_unpicked_files_stay_off_the_command(self):
        args = SimpleNamespace(base=None, update=None, keys='k', firmware=None, dlss=False, fsr=True)
        with tempfile.TemporaryDirectory() as d, mock.patch.object(rl, 'game_language', return_value=None):
            command = rl.setup_command(args, Path(d), Path(d) / 'game')
        self.assertNotIn('--base', command)
        self.assertNotIn('--lang', command)
        self.assertEqual(command[command.index('--keys') + 1], 'k')
        self.assertIn('--fsr', command)
        self.assertNotIn('--dlss', command)


class CheckDestTest(unittest.TestCase):
    """A first install takes a folder that holds only totk.ini (the launcher's settings) and refuses any other file."""

    def check(self, dest):
        ctx = SimpleNamespace(layout=SimpleNamespace(missing=lambda cpu: []), reporter=None, dest=dest,
                              temp=dest / 'build-cache' / 'work', mode='install', state={},
                              options=SimpleNamespace(lang='xx', firmware=None))
        with self.assertRaises(steps.InstallError) as e:
            steps.Check().run(ctx)
        return e.exception.id

    def test_totk_ini_alone_is_accepted(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'totk.ini').write_text('[display]\nfullscreen = 1\n')
            self.assertEqual(self.check(dest), 'check.lang_unknown')   # past the empty-folder check
            (dest / 'other.txt').write_text('x')
            self.assertEqual(self.check(dest), 'check.dest_not_empty')


if __name__ == '__main__':
    unittest.main()
