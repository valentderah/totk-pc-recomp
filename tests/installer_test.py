"""installer/ bookkeeping with fake steps: fresh install, resume after a failure or cancel, transient steps, update
with a newer release, totk.ini and the event stream. No game files, no tools; stdlib only.

Run: python tests/installer_test.py
"""
import hashlib
import http.client
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path, PurePosixPath, PureWindowsPath
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer import ini, runner, screens, state, steps  # noqa: E402
from installer.events import Reporter  # noqa: E402
from installer import layout as layouts  # noqa: E402
from installer.layout import Layout  # noqa: E402


class Fake(runner.Step):
    """A step whose output is <dir>/<id>.out holding its key; dir is the temp folder for a transient step."""

    def __init__(self, id, transient=False, always=False, previous=None):
        self.id, self.transient, self.always, self.previous = id, transient, always, previous

    def out(self, ctx):
        return (ctx.temp if self.transient else ctx.dest) / f'{self.id}.out'

    def key(self, ctx):
        upstream = ctx.keys[self.previous] if self.previous else ''
        return f'{self.id}:{ctx.options.inputs.get(self.id, "v1")}:{upstream}'

    def current(self, ctx, record):
        p = self.out(ctx)
        return p.is_file() and p.read_text() == ctx.keys[self.id]

    def unconfirmed(self, ctx, record):
        return self.id in ctx.options.unconfirmed

    def verify(self, ctx, record):
        ctx.options.verified.append(self.id)
        return ctx.options.verify_ok.get(self.id, True)

    def run(self, ctx):
        o = ctx.options
        o.ran.append(self.id)
        if self.id in ctx.forced:
            o.forced.append(self.id)
        if self.id == 'check':
            ctx.verify_kept(self.id)
        failure = o.fail.pop(self.id, None)
        if failure == 'error':
            raise runner.InstallError('fake.failed', step=self.id)
        if failure == 'cancel':
            raise KeyboardInterrupt
        if self.id == 'cleanup':
            for p in ctx.temp.glob('*.out'):
                p.unlink()
            return {}
        p = self.out(ctx)
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(ctx.keys[self.id])
        return {'note': self.id}


def fake_steps():
    return [Fake('check', always=True), Fake('extract'), Fake('lift', transient=True, previous='extract'),
            Fake('compile', previous='lift'), Fake('prepare', previous='compile'), Fake('cleanup', always=True)]


class Bed:
    """A dest and temp folder plus one run of the fake steps per call."""

    def __init__(self, base):
        self.dest, self.temp = base / 'dest', base / 'temp'
        self.temp.mkdir()

    def run(self, release='1.0', inputs=None, fail=None, verify_ok=None, verify=False, unconfirmed=()):
        layout = Layout(root=Path('.'), dev=True, release=release, python=Path('python'), tools=Path('tools'),
                        recomp=Path('recomp'), llvm=Path('llvm'),
                        deps=Path('deps'), runtime=Path('rt'), runtime_lib=Path('lib'), ninja=Path('ninja'),
                        hactool=Path('hactool'), xlate=Path('xlate'))
        options = SimpleNamespace(inputs=inputs or {}, fail=dict(fail or {}), verify_ok=verify_ok or {}, ran=[],
                                  verified=[], forced=[], unconfirmed=set(unconfirmed))
        out = io.StringIO()
        ctx = runner.Context(layout, self.dest, self.temp, Reporter(out=out), options, state=state.load(self.dest),
                             verify=verify)
        mode = ctx.mode
        result = runner.run_steps(fake_steps(), ctx)
        events = [json.loads(line) for line in out.getvalue().splitlines()]
        return SimpleNamespace(result=result, ran=options.ran, verified=options.verified, forced=options.forced,
                               events=events, mode=mode,
                               state=state.load(self.dest))

    @staticmethod
    def skipped(r):
        return {e['step']: e['reason'] for e in r.events if e['type'] == 'step' and e['state'] == 'skipped'}


ALL = ['check', 'extract', 'lift', 'compile', 'prepare', 'cleanup']


class RunnerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.bed = Bed(Path(self.tmp.name))

    def tearDown(self):
        self.tmp.cleanup()

    def test_fresh_install_runs_everything_and_records_it(self):
        r = self.bed.run()
        self.assertEqual((r.result, r.mode, r.ran), ('ok', 'install', ALL))
        self.assertEqual(set(r.state['steps']), {'extract', 'lift', 'compile', 'prepare'})
        self.assertEqual(r.state['steps']['compile']['note'], 'compile')
        self.assertEqual(r.state['release'], '1.0')
        started = [e['step'] for e in r.events if e['type'] == 'step' and e['state'] == 'started']
        done = [e['step'] for e in r.events if e['type'] == 'step' and e['state'] == 'done']
        self.assertEqual((started, done), (ALL, ALL))

    def test_rerun_skips_finished_steps_and_unneeded_transient(self):
        self.bed.run()
        r = self.bed.run()
        self.assertEqual((r.result, r.mode, r.ran), ('ok', 'resume', ['check', 'cleanup']))
        self.assertEqual(self.bed.skipped(r), {'extract': 'current', 'lift': 'not_needed', 'compile': 'current',
                                               'prepare': 'current'})
        self.assertEqual(r.verified, [])   # same release: no full checks

    def test_resume_after_failure(self):
        r = self.bed.run(fail={'compile': 'error'})
        self.assertEqual((r.result, r.ran), ('failed', ['check', 'extract', 'lift', 'compile']))
        error = [e for e in r.events if e['type'] == 'error'][0]
        self.assertEqual((error['id'], error['step'], error['params']), ('fake.failed', 'compile', {'step': 'compile'}))
        self.assertEqual(set(r.state['steps']), {'extract', 'lift'})
        r = self.bed.run()
        # lift's output is still in the temp folder (no cleanup ran), so only compile and later run.
        self.assertEqual((r.result, r.mode, r.ran), ('ok', 'resume', ['check', 'compile', 'prepare', 'cleanup']))

    def test_resume_after_cancel_with_transient_output_gone(self):
        r = self.bed.run(fail={'prepare': 'cancel'})
        self.assertEqual(r.result, 'cancelled')
        self.assertNotIn('prepare', r.state['steps'])
        for p in self.bed.temp.glob('*.out'):
            p.unlink()
        r = self.bed.run()
        self.assertEqual(r.ran, ['check', 'prepare', 'cleanup'])
        self.assertEqual(self.bed.skipped(r)['lift'], 'not_needed')

    def test_failed_check_writes_nothing(self):
        r = self.bed.run(fail={'check': 'error'})
        self.assertEqual(r.result, 'failed')
        self.assertFalse(self.bed.dest.exists())

    def test_removed_output_runs_again(self):
        self.bed.run()
        (self.bed.dest / 'compile.out').unlink()
        r = self.bed.run()
        self.assertEqual(r.ran, ['check', 'lift', 'compile', 'cleanup'])

    def test_update_with_new_lifter_keeps_extraction(self):
        self.bed.run(release='1.0')
        r = self.bed.run(release='1.1', inputs={'lift': 'v2'})
        self.assertEqual((r.result, r.mode), ('ok', 'update'))
        self.assertEqual(r.ran, ['check', 'lift', 'compile', 'prepare', 'cleanup'])
        self.assertEqual(r.verified, ['extract'])   # kept from another release: full check
        self.assertEqual(r.state['steps']['extract']['release'], '1.0')
        self.assertEqual(r.state['steps']['compile']['release'], '1.1')
        self.assertEqual(r.state['release'], '1.1')

    def test_update_that_changes_nothing_skips_the_rebuild(self):
        self.bed.run(release='1.0')
        r = self.bed.run(release='1.1')
        self.assertEqual(r.ran, ['check', 'cleanup'])
        self.assertEqual(r.verified, ['extract', 'compile', 'prepare'])

    def test_update_with_changed_kept_files_extracts_again(self):
        self.bed.run(release='1.0')
        r = self.bed.run(release='1.1', verify_ok={'extract': False})
        self.assertEqual(r.ran, ['check', 'extract', 'cleanup'])
        self.assertEqual(r.forced, ['extract'])   # the step knows not to trust what it left behind
        warnings = [e for e in r.events if e['type'] == 'warning']
        self.assertEqual([(w['id'], w['params']) for w in warnings], [('state.output_changed', {'step': 'extract'})])

    def test_verify_option_checks_same_release(self):
        self.bed.run()
        r = self.bed.run(verify=True)
        self.assertEqual(r.verified, ['extract', 'compile', 'prepare'])

    def test_unconfirmed_output_gets_the_full_check_in_the_same_release(self):
        self.bed.run()
        r = self.bed.run(unconfirmed={'extract'})
        self.assertEqual((r.ran, r.verified), (['check', 'cleanup'], ['extract']))

    def test_unconfirmed_output_that_fails_the_full_check_runs_again(self):
        self.bed.run()
        r = self.bed.run(unconfirmed={'extract'}, verify_ok={'extract': False})
        self.assertEqual(r.ran, ['check', 'extract', 'cleanup'])
        self.assertEqual(r.forced, ['extract'])

    def test_state_errors(self):
        self.bed.dest.mkdir()
        (self.bed.dest / state.NAME).write_text('{not json')
        with self.assertRaises(state.StateError) as e:
            state.load(self.bed.dest)
        self.assertEqual(e.exception.id, 'state.unreadable')
        (self.bed.dest / state.NAME).write_text(json.dumps({'format': 99, 'steps': {}}))
        with self.assertRaises(state.StateError) as e:
            state.load(self.bed.dest)
        self.assertEqual(e.exception.id, 'state.newer_format')

    def test_invalid_state_format_is_reported_as_unreadable(self):
        self.bed.dest.mkdir()
        path = self.bed.dest / state.NAME
        for value in ('1', None, [], {}, True, 1.5, -1):
            with self.subTest(value=value):
                data = state.empty('r0') | {'format': value}
                path.write_text(json.dumps(data))
                before = path.read_bytes()
                with self.assertRaises(state.StateError) as error:
                    state.load(self.bed.dest)
                self.assertEqual(error.exception.id, 'state.unreadable')
                self.assertEqual(path.read_bytes(), before)

    def test_invalid_state_records_are_reported_as_unreadable(self):
        self.bed.dest.mkdir()
        for field in ('inputs', 'steps'):
            for value in (None, [], 'bad', {'entry': None}, {'entry': 'bad'}):
                with self.subTest(field=field, value=value):
                    path = self.bed.dest / state.NAME
                    path.write_text(json.dumps(state.empty('r0') | {field: value}))
                    with self.assertRaises(state.StateError) as error:
                        state.load(self.bed.dest)
                    self.assertEqual(error.exception.id, 'state.unreadable')

    def test_invalid_state_text_fields_are_reported_as_unreadable(self):
        self.bed.dest.mkdir()
        for field in ('release', 'lang', 'version'):
            for value in (None, [], {}, 1):
                with self.subTest(field=field, value=value):
                    (self.bed.dest / state.NAME).write_text(json.dumps(state.empty('r0') | {field: value}))
                    with self.assertRaises(state.StateError) as error:
                        state.load(self.bed.dest)
                    self.assertEqual(error.exception.id, 'state.unreadable')

    def test_legacy_state_without_inputs_can_be_resumed(self):
        self.bed.run()
        path = self.bed.dest / state.NAME
        data = json.loads(path.read_text())
        del data['format'], data['inputs']
        path.write_text(json.dumps(data))
        self.assertEqual(state.load(self.bed.dest)['inputs'], {})
        result = self.bed.run()
        self.assertEqual((result.result, result.ran), ('ok', ['check', 'cleanup']))

    def test_newer_state_format_is_not_validated_as_the_current_schema(self):
        self.bed.dest.mkdir()
        data = {'format': state.FORMAT + 1, 'steps': {}, 'inputs': [], 'lang': {}}
        (self.bed.dest / state.NAME).write_text(json.dumps(data))
        with self.assertRaises(state.StateError) as error:
            state.load(self.bed.dest)
        self.assertEqual(error.exception.id, 'state.newer_format')


class TempFolderTest(unittest.TestCase):
    def test_posix_parent_case_keeps_install_workspaces_separate(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(layouts, 'WIN', False):
            layout = SimpleNamespace(temp=Path(d))
            upper = layouts.temp_for(layout, PurePosixPath('/games/Library/TotK'))
            lower = layouts.temp_for(layout, PurePosixPath('/games/library/TotK'))
            (upper / 'gen').mkdir(parents=True)
            (upper / 'gen' / 'marker').write_text('first install')
            self.assertNotEqual(upper, lower)
            self.assertFalse((lower / 'gen' / 'marker').exists())

    def test_explicit_shared_temp_respects_posix_parent_case(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(layouts, 'WIN', False):
            layout = SimpleNamespace(temp=Path(d) / 'default')
            override = Path(d) / 'shared'
            first = layouts.temp_for(layout, PurePosixPath('/games/Library/TotK'), override)
            second = layouts.temp_for(layout, PurePosixPath('/games/library/TotK'), override)
            self.assertNotEqual(first, second)
            self.assertEqual(first.parent, override.resolve())
            self.assertEqual(second.parent, override.resolve())

    def test_windows_case_aliases_keep_the_same_workspace(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(layouts, 'WIN', True):
            layout = SimpleNamespace(temp=Path(d))
            first = layouts.temp_for(layout, PureWindowsPath('C:/Games/Library/TotK'))
            second = layouts.temp_for(layout, PureWindowsPath('c:/games/library/TotK'))
            self.assertEqual(first, second)

    def test_release_default_stays_inside_its_destination(self):
        layout = SimpleNamespace(temp=None)
        dest = Path('Games') / 'TotK'
        self.assertEqual(layouts.temp_for(layout, dest), dest / layouts.TEMP_IN_DEST)


class ReleaseFilesTest(unittest.TestCase):
    def test_release_ships_every_tool_the_steps_run(self):
        sys.path.insert(0, str(ROOT / 'tools'))
        import make_release
        text = (ROOT / 'installer' / 'steps.py').read_text(encoding='utf-8')
        used = set(re.findall(r"layout\.tools / '(\w+\.py)'", text))
        for names in re.findall(r"layout\.tools / n for n in \((.*?)\)", text, re.S):
            used |= set(re.findall(r"'(\w+\.py)'", names))
        self.assertIn('cheats.py', used)
        self.assertEqual(used - set(make_release.TOOLS_FILES), set())


class RenamedVersionTest(unittest.TestCase):
    """An install the setup before 0.3.1 recorded as 1.1.1 is the 1.1.0 update (#332)."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(__file__).resolve().parents[1]
        layout = Layout(root=root, dev=True, release='9.9', python=Path('python'), tools=root / 'tools',
                        recomp=root / 'recomp', llvm=Path('llvm'), deps=Path('deps'), runtime=Path('rt'),
                        runtime_lib=Path('lib'), ninja=Path('ninja'), hactool=Path('hactool'), xlate=Path('xlate'))
        state = {'format': 1, 'release': '0.2.8', 'version': '1.1.1', 'inputs': {},
                 'steps': {'extract': {'key': 'recorded by 0.2.8', 'release': '0.2.8'}}}
        out = io.StringIO()
        self.ctx = runner.Context(layout, Path(tmp.name), Path(tmp.name), Reporter(out=out), SimpleNamespace(),
                                  state=state)

    def test_old_name_is_read_as_1_1_0(self):
        steps.migrate_state(self.ctx)
        self.assertEqual(steps.game_version(self.ctx), '1.1.0')
        self.assertEqual(steps.version_tag(steps.game_version(self.ctx)), 'v110')
        self.assertEqual(steps.expected_update(self.ctx)['display_version'], '1.1.0')
        self.assertTrue(self.ctx.layout.patches(steps.game_version(self.ctx)).is_file())

    def test_extraction_is_kept_under_the_new_name(self):
        steps.migrate_state(self.ctx)
        self.assertEqual(self.ctx.state['steps']['extract']['key'], steps.Extract().key(self.ctx))
        self.assertEqual(self.ctx.state['steps']['extract']['release'], '0.2.8')   # full check of kept output runs

    def test_other_versions_are_untouched(self):
        self.ctx.state['version'] = '1.4.3'
        steps.migrate_state(self.ctx)
        self.assertEqual(self.ctx.state['version'], '1.4.3')
        self.assertEqual(self.ctx.state['steps']['extract']['key'], 'recorded by 0.2.8')

    def test_real_1_1_1_keeps_its_name(self):
        """An install whose main is not the 1.1.0 one is the real 1.1.1 update (0x30000)."""
        (self.ctx.dest / 'exefs').mkdir()
        (self.ctx.dest / 'exefs' / 'main').write_bytes(b'not the 1.1.0 main')
        steps.migrate_state(self.ctx)
        self.assertEqual(steps.game_version(self.ctx), '1.1.1')
        self.assertEqual(steps.version_tag(steps.game_version(self.ctx)), 'v111')
        self.assertEqual(steps.expected_update(self.ctx)['version'], 0x30000)
        self.assertTrue(self.ctx.layout.patches(steps.game_version(self.ctx)).is_file())
        self.assertEqual(self.ctx.state['steps']['extract']['key'], 'recorded by 0.2.8')


class ExtractCacheTest(unittest.TestCase):
    """An extraction copied to another OS stays (#1625): the key ignores CRLF in the expected file, and a RomFS whose
    timestamp changed in the copy is kept after the full hash instead of extracted again."""

    EXPECTED = b'{\n  "1.4.3": {\n    "romfs": {}\n  }\n}\n'
    IMAGE = b'synthetic romfs image'

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        tools, self.dest = base / 'tools', base / 'dest'
        (tools / 'data').mkdir(parents=True)
        self.expected_file = tools / 'data' / 'expected-v1.4.3.json'
        self.expected_file.write_bytes(self.EXPECTED)
        layout = Layout(root=base, dev=True, release='9.9', python=Path('python'), tools=tools, recomp=Path('recomp'),
                        llvm=Path('llvm'), deps=Path('deps'), runtime=Path('rt'), runtime_lib=Path('lib'),
                        ninja=Path('ninja'), hactool=Path('hactool'), xlate=Path('xlate'))
        self.image = self.dest / 'romfs' / 'romfs.bin'
        self.image.parent.mkdir(parents=True)
        self.image.write_bytes(self.IMAGE)
        st = self.image.stat()
        self.record = {'key': 'k', 'release': '9.9', 'romfs_size': st.st_size, 'romfs_mtime_ns': st.st_mtime_ns}
        state = {'format': 1, 'release': '9.9', 'version': '1.4.3', 'inputs': {}, 'steps': {'extract': self.record}}
        self.ctx = runner.Context(layout, self.dest, base, Reporter(out=io.StringIO()), SimpleNamespace(), state=state)
        expected = {'romfs': {'size': len(self.IMAGE), 'sha256': hashlib.sha256(self.IMAGE).hexdigest()}}
        self.enterContext(mock.patch.object(steps, 'expected_update', return_value=expected))
        self.enterContext(mock.patch.object(steps.extract, 'exefs_problems', return_value=[]))
        self.enterContext(mock.patch.object(steps.extract, 'romfs_verified', return_value=True))

    def write_crlf(self):
        self.expected_file.write_bytes(self.EXPECTED.replace(b'\n', b'\r\n'))

    def test_lf_key_is_the_key_before_the_fix(self):
        self.assertEqual(steps.Extract().key(self.ctx), steps.fingerprint('extract-1', self.expected_file))

    def test_crlf_expected_file_gives_the_lf_key(self):
        lf = steps.Extract().key(self.ctx)
        self.write_crlf()
        self.assertEqual(steps.Extract().key(self.ctx), lf)
        self.assertNotEqual(steps.Extract().legacy_key(self.ctx), lf)

    def test_key_recorded_from_a_crlf_copy_is_migrated(self):
        self.write_crlf()
        self.record['key'] = steps.Extract().legacy_key(self.ctx)
        steps.migrate_state(self.ctx)
        self.assertEqual(self.record['key'], steps.Extract().key(self.ctx))

    def test_other_recorded_keys_are_untouched(self):
        self.write_crlf()
        steps.migrate_state(self.ctx)
        self.assertEqual(self.record['key'], 'k')

    def test_key_of_an_install_without_a_recorded_version_is_migrated(self):
        # installs made before 1.4.3 record no version and are 1.2.1
        (self.expected_file.parent / 'expected-v1.2.1.json').write_bytes(self.EXPECTED.replace(b'\n', b'\r\n'))
        del self.ctx.state['version']
        self.record['key'] = steps.Extract().legacy_key(self.ctx)
        steps.migrate_state(self.ctx)
        self.assertEqual(self.record['key'], steps.Extract().key(self.ctx))
        self.assertNotEqual(self.record['key'], steps.Extract().legacy_key(self.ctx))

    def test_missing_romfs_image_is_unconfirmed_and_fails_the_full_hash(self):
        self.image.unlink()
        step = steps.Extract()
        self.assertTrue(step.unconfirmed(self.ctx, self.record))
        with self.assertRaises(OSError):
            step.verify(self.ctx, self.record)

    def set_mtime(self, mtime_ns):        os.utime(self.image, ns=(mtime_ns, mtime_ns))

    def test_copied_romfs_with_another_timestamp_is_kept_after_the_full_hash(self):
        moved = self.record['romfs_mtime_ns'] - 3_899_545   # #1625: the copy lost the sub-10 ms part
        self.set_mtime(moved)
        step = steps.Extract()
        self.assertTrue(step.current(self.ctx, self.record))
        self.assertTrue(step.unconfirmed(self.ctx, self.record))
        self.assertTrue(step.verify(self.ctx, self.record))
        self.assertEqual(self.record['romfs_mtime_ns'], self.image.stat().st_mtime_ns)
        self.assertFalse(step.unconfirmed(self.ctx, self.record))   # the next run takes the cheap check

    def test_changed_romfs_of_the_same_size_fails_the_full_hash(self):
        old = self.record['romfs_mtime_ns']
        self.image.write_bytes(self.IMAGE[::-1])
        self.set_mtime(old + 1_000_000_000)
        step = steps.Extract()
        self.assertTrue(step.unconfirmed(self.ctx, self.record))
        self.assertFalse(step.verify(self.ctx, self.record))
        self.assertEqual(self.record['romfs_mtime_ns'], old)

    def test_romfs_of_another_size_runs_again(self):
        self.image.write_bytes(self.IMAGE + b'!')
        self.assertFalse(steps.Extract().current(self.ctx, self.record))


class LiftKeyTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dest = Path(tmp.name)
        layout = SimpleNamespace(recomp=self.dest / 'no-recomp', tools=self.dest / 'no-tools',
                                 patches=lambda version: self.dest / 'no-patches')
        self.ctx = SimpleNamespace(dest=self.dest, layout=layout, keys={'extract': 'x'}, state={'version': '1.4.3'})

    def key(self):
        return steps.Lift().key(self.ctx)

    def add_cheats(self, name, text, mod='Cheats', where='cheats'):
        folder = self.dest / 'mods' / mod / where
        folder.mkdir(parents=True, exist_ok=True)
        (folder / name).write_text(text)

    def test_extracting_main_keeps_the_key(self):
        before = self.key()
        (self.dest / 'exefs').mkdir()
        (self.dest / 'exefs' / 'main').write_bytes(bytes(0x48))
        self.assertEqual(self.key(), before)

    def test_cheat_files_change_the_key(self):
        before = self.key()
        self.add_cheats('277178B7DBA1B6D4.txt', '[a]')
        added = self.key()
        self.assertNotEqual(added, before)
        self.add_cheats('277178B7DBA1B6D4.txt', '[b]')
        edited = self.key()
        self.assertNotEqual(edited, added)
        self.add_cheats('277178B7DBA1B6D4.txt', '[c]', mod='Other', where='atmosphere/contents/0100F2C0115B6000/cheats')
        self.assertNotEqual(self.key(), edited)

    def test_exefs_patch_files_change_the_key(self):
        before = self.key()
        self.add_cheats('dynamic-fps.pchtxt', '@nsobid-277178B7DBA1B6D4', mod='Fps', where='exefs')
        added = self.key()
        self.assertNotEqual(added, before)
        self.add_cheats('277178B7DBA1B6D4.ips', 'PATCHEOF', mod='Ips', where='atmosphere/exefs_patches/x')
        both = self.key()
        self.assertNotEqual(both, added)
        self.add_cheats('main.npdm', 'not a patch', mod='Fps', where='exefs')
        self.assertEqual(self.key(), both)

    def test_renaming_a_mod_folder_changes_the_key(self):
        # tools/cheats.py and tools/exefs_patches.py name a patch set after "<mod folder>/<cheat or file>": a renamed
        # folder needs a lift even though its files are the same
        self.add_cheats('277178B7DBA1B6D4.txt', '[a]', mod='MyNXCheats')
        self.add_cheats('dynamic-fps.pchtxt', '@nsobid-277178B7DBA1B6D4', mod='Fps', where='exefs')
        before = self.key()
        mods = self.dest / 'mods'
        (mods / 'MyNXCheats').rename(mods / 'MyNXCheats 1.4.3')
        cheats_renamed = self.key()
        self.assertNotEqual(cheats_renamed, before)
        (mods / 'Fps').rename(mods / 'Fps 2')
        self.assertNotEqual(self.key(), cheats_renamed)

    def test_status_and_other_files_keep_the_key(self):
        self.add_cheats('277178B7DBA1B6D4.txt', '[a]')
        before = self.key()
        (self.dest / 'build-cache').mkdir()
        (self.dest / 'build-cache' / 'cheats.status').write_text('written by lift')
        self.add_cheats('readme.md', 'not a cheat file')
        (self.dest / 'mods' / 'Cheats' / 'romfs').mkdir()
        (self.dest / 'mods' / 'Cheats' / 'romfs' / 'a.txt').write_text('a RomFS file')
        self.assertEqual(self.key(), before)


class PluginsStaleTest(unittest.TestCase):
    """A plugin the game found stale (build-cache/plugins.stale, runtime/mods.c mods_plugin_off) plans the lift and the
    compile of the game's rebuild: the plugin's service run is in the lift, and only Lift.run clears the file."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        dest, temp = base / 'install', base / 'temp'
        (temp / 'gen').mkdir(parents=True)
        (temp / 'gen' / 'layout.json').write_text('[]')
        (temp / 'gen' / steps.STAMP).write_text('L\n')
        (dest / 'build-cache').mkdir(parents=True)
        (dest / ('totk' + steps.EXE)).write_bytes(b'MZ')
        (dest / 'romfs-index.bin').write_bytes(b'')
        layout = SimpleNamespace(release='1.0', dlls=[])
        records = {'lift': {'key': 'L'}, 'compile': {'key': 'C', 'exe_sha256': steps.file_sha256(dest / ('totk' + steps.EXE))}}
        self.ctx = runner.Context(layout, dest, temp, Reporter(out=io.StringIO()), SimpleNamespace(),
                                  state={'release': '1.0', 'steps': records})
        self.addCleanup(self.ctx.reporter.close)
        self.ctx.steps = [steps.Lift(), steps.Compile()]
        self.ctx.keys = {'lift': 'L', 'compile': 'C'}
        self.stale = dest / 'build-cache' / 'plugins.stale'

    def planned(self):
        self.ctx.plan()
        return [s.id for s in self.ctx.steps if self.ctx.will_run(s.id)]

    def test_stale_plugin_runs_the_lift_and_the_compile(self):
        self.assertEqual(self.planned(), [])
        self.stale.write_text('A89F6A7C\t74492AD5\tits init wrote 1 words the build did not record '
                              '(first main+0x3ad6eb8 87a00000 -> 823c0000)\n')
        self.assertEqual(self.planned(), ['lift', 'compile'])

    def test_empty_stale_file_keeps_the_build(self):
        self.stale.write_text('')
        self.assertEqual(self.planned(), [])


class LiftRunTest(unittest.TestCase):
    """Lift.run with fake tools: the ExeFS patch stage writes the status and data files, the lift lists the bytes it
    read, and the data writes are checked against that list after it; a failed lift or check drops both files."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        self.dest, temp = base / 'install', base / 'temp'
        self.dest.mkdir()
        temp.mkdir()
        layout = SimpleNamespace(dev=True, recomp=ROOT / 'recomp', tools=ROOT / 'tools',
                                 patches=lambda version: base / 'patches-v143.txt')
        self.ctx = SimpleNamespace(dest=self.dest, temp=temp, layout=layout, keys={'lift': 'k'},
                                   state={'version': '1.4.3'}, reporter=Reporter(out=io.StringIO()))
        self.addCleanup(self.ctx.reporter.close)
        mod = self.dest / 'mods' / 'SQ' / 'exefs'
        mod.mkdir(parents=True)
        (mod / '277178B7DBA1B6D4.ips').write_bytes(b'IPS32EEOF')
        self.calls, self.fail = [], set()
        saved = steps.run_tool
        self.addCleanup(lambda: setattr(steps, 'run_tool', saved))
        steps.run_tool = self.run_tool

    def run_tool(self, ctx, step, script, args, parse=None, cwd=None):
        args = [str(a) for a in args]
        name = Path(script).name + (' --folded' if '--folded' in args else '')
        self.calls.append((name, args))
        log = ctx.temp / 'tool.log'
        log.write_text('')
        if name in self.fail:
            return 1, log
        if name == 'exefs_patches.py':
            for flag in ('--status', '--data', '--out'):
                p = Path(args[args.index(flag) + 1])
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_text(flag)
        elif name == 'gen.py':
            out = Path(args[args.index('--out') + 1]) / 'main'
            out.mkdir(parents=True, exist_ok=True)
            (out / 'folded.txt').write_text('# test\n')
        return 0, log

    def outputs(self):
        return [p.is_file() for p in (steps.exefs_status(self.ctx), steps.exefs_data(self.ctx))]

    def test_data_file_and_the_check_after_the_lift(self):
        steps.Lift().run(self.ctx)
        self.assertEqual([c[0] for c in self.calls], ['exefs_patches.py', 'gen.py', 'exefs_patches.py --folded'])
        build = self.calls[0][1]
        self.assertEqual(build[build.index('--data') + 1], str(steps.exefs_data(self.ctx)))
        check = self.calls[2][1]
        self.assertEqual(check[check.index('--folded') + 1], str(self.ctx.temp / 'gen' / 'main' / 'folded.txt'))
        self.assertEqual(check[check.index('--status') + 1], str(steps.exefs_status(self.ctx)))
        self.assertEqual(self.outputs(), [True, True])

    def test_failed_lift_drops_the_data_file(self):
        self.fail = {'gen.py'}
        with self.assertRaises(steps.InstallError):
            steps.Lift().run(self.ctx)
        self.assertEqual(self.outputs(), [False, False])

    def test_failed_check_drops_both_files(self):
        self.fail = {'exefs_patches.py --folded'}
        steps.Lift().run(self.ctx)
        self.assertEqual(self.outputs(), [False, False])
        self.assertIn('warn.exefs_skipped', self.ctx.reporter.out.getvalue())

    def plugin_setup(self, kind, more=()):
        """A mod with an exlaunch plugin (SQ), and one more mod per (name, kind) of more; the fake service run writes
        each plugin's status line of its kind."""
        kinds = {'SQ': kind, **dict(more)}
        for name in kinds:
            (self.dest / 'mods' / name / 'exefs').mkdir(parents=True, exist_ok=True)
            (self.dest / 'mods' / name / 'exefs' / 'subsdk9').write_bytes(b'NSO0' + name.encode())
        plugin = self.dest / 'mods' / 'SQ' / 'exefs' / 'subsdk9'
        dll = self.dest.parent / 'release-bin' / 'SDL3.dll'
        dll.parent.mkdir(exist_ok=True)
        dll.write_bytes(b'MZ')
        (self.ctx.temp / 'build').mkdir(parents=True, exist_ok=True)
        self.ctx.layout = SimpleNamespace(**vars(self.ctx.layout), llvm='llvm', runtime='runtime', ninja='ninja', dlls=[dll],
                                          deps=None, sysroot=None, runtime_lib_for=lambda cpu: None,
                                          pgo=lambda version: None, expected=lambda version: 'expected.json')
        saved = self.run_tool

        def run_tool(ctx, step, script, args, parse=None, cwd=None):
            code, log = saved(ctx, step, script, args, parse, cwd)
            args = [str(a) for a in args]
            if Path(script).name == 'exefs_plugins.py':
                Path(args[args.index('--patches-out') + 1]).write_text('patches\n')
                status = Path(args[args.index('--status') + 1])
                status.parent.mkdir(parents=True, exist_ok=True)
                lines = []
                for name, k in kinds.items():
                    h = 0x811C9DC5   # FNV-1a 32 of "<mod>/exefs/subsdk9", as tools/exefs_plugins.py keys it
                    for b in f'{name}/exefs/subsdk9'.encode():
                        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
                    lines.append(f'{h:08X}\t00000000\t{k}\t-\tnote\n')
                status.write_text(''.join(lines))
                return (1 if 'unsupported' in kinds.values() else 0), log
            return code, log
        steps.run_tool = run_tool
        return plugin

    def test_plugin_stage(self):
        # the lift with the plugin, a totk.exe of it, the service run, then the lift with its hook sites
        plugin = self.plugin_setup('plugin')
        steps.Lift().run(self.ctx)
        self.assertEqual([c[0] for c in self.calls], ['exefs_patches.py', 'gen.py', 'build_game.py',
                                                      'exefs_plugins.py', 'gen.py', 'exefs_patches.py --folded'])
        first, last = self.calls[1][1], self.calls[4][1]
        self.assertEqual(first[first.index('--plugins') + 1], str(plugin))
        self.assertEqual(last[last.index('--plugins') + 1], str(plugin))
        self.assertEqual(last[last.index('--patches') + 1], str(self.ctx.temp / 'patches-plugins.txt'))
        self.assertTrue(steps.plugins_status(self.ctx).is_file())
        # the service run's totk.exe finds its DLLs beside it
        self.assertTrue((self.ctx.temp / 'build' / 'SDL3.dll').is_file())

    def test_refused_plugin_is_not_lifted(self):
        # a refused plugin: its status line stays (the Mods tab says why), the game is lifted without it
        self.plugin_setup('unsupported')
        steps.Lift().run(self.ctx)
        last = self.calls[4][1]
        self.assertNotIn('--plugins', last)
        self.assertTrue(steps.plugins_status(self.ctx).is_file())
        self.assertNotIn('warn.plugins_skipped', self.ctx.reporter.out.getvalue())

    def test_refused_plugin_stays_in_the_layout_of_a_built_one(self):
        # one plugin built, one refused: the lift with the hook sites keeps both in the layout (the records hold the
        # addresses of the service runs' layout); the refused one has no patch set, its status line says why
        self.plugin_setup('plugin', [('ZZ', 'unsupported')])
        steps.Lift().run(self.ctx)
        last = self.calls[4][1]
        mods = self.dest / 'mods'
        self.assertEqual(last[last.index('--plugins') + 1],
                         ','.join(str(mods / n / 'exefs' / 'subsdk9') for n in ('SQ', 'ZZ')))
        self.assertIn('unsupported', steps.plugins_status(self.ctx).read_text())
        self.assertNotIn('warn.plugins_skipped', self.ctx.reporter.out.getvalue())

    def plugin_crash(self, failures):
        self.plugin_setup('plugin')
        run = steps.run_tool
        attempts = []

        def crash(ctx, step, script, args, *rest):
            if script.name == 'build_game.py':
                attempts.append((step, args))
                if len(attempts) <= failures:
                    log = ctx.temp / f'{step}-build_game.log'
                    log.write_text('clang-23: error: clang frontend command failed due to signal (use -v to see invocation)\n')
                    return 1, log
            return run(ctx, step, script, args, *rest)

        with mock.patch.object(steps, 'run_tool', crash):
            steps.Lift().run(self.ctx)
        return attempts

    def test_plugin_compile_recovers_from_one_clang_crash(self):
        attempts = self.plugin_crash(1)
        self.assertEqual(len(attempts), 2)
        self.assertNotEqual(attempts[0][0], attempts[1][0])  # keep the first log
        self.assertEqual(attempts[0][1], attempts[1][1])
        self.assertIn('--plugins', self.calls[-2][1])
        self.assertTrue(steps.plugins_status(self.ctx).is_file())
        self.assertNotIn('warn.plugins_skipped', self.ctx.reporter.out.getvalue())

    def test_repeated_clang_crash_still_skips_plugins(self):
        self.assertEqual(len(self.plugin_crash(3)), 2)
        self.assertNotIn('--plugins', self.calls[-2][1])
        self.assertIn('warn.plugins_skipped', self.ctx.reporter.out.getvalue())

    def test_failed_plugin_build_warns(self):
        self.plugin_setup('plugin')
        self.fail = {'build_game.py'}
        steps.Lift().run(self.ctx)
        self.assertEqual([n for n, _ in self.calls].count('build_game.py'), 1)
        self.assertNotIn('--plugins', self.calls[-2][1])
        self.assertFalse(steps.plugins_status(self.ctx).is_file())
        self.assertIn('warn.plugins_skipped', self.ctx.reporter.out.getvalue())


class CompileKeyTest(unittest.TestCase):
    """The compile key follows the release string: the exe carries the port version of the release that built it."""

    def key(self, release):
        layout = SimpleNamespace(release=release, pgo=lambda version: None)
        ctx = SimpleNamespace(layout=layout, keys={'lift': 'L'}, state={'version': '1.4.3'})
        with mock.patch.object(steps, 'runtime_key', return_value='R'):
            return steps.Compile().key(ctx)

    def test_new_release_compiles_again(self):
        self.assertEqual(self.key('0.4.2+abc'), self.key('0.4.2+abc'))
        self.assertNotEqual(self.key('0.4.2+abc'), self.key('0.4.3+def'))


class CompileLockedTest(unittest.TestCase):
    """Compile.run when the linker cannot write its totk.exe: another program holds the file (a game started from the
    temp build folder, an antivirus that quarantined it), which gets its own message instead of the plain failure."""

    LLD = ("ld.lld: error: failed to write output 'temp/totk-1/build/totk.exe': Permission denied\n"
           "clang-23: error: unable to remove file: Permission denied\n")

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        base = Path(tmp.name)
        dest, temp = base / 'install', base / 'temp'
        dest.mkdir()
        temp.mkdir()
        layout = SimpleNamespace(dev=True, tools=ROOT / 'tools', llvm=base / 'llvm', deps=None, sysroot=None, runtime=base,
                                 ninja=base / 'ninja', dlls=[], runtime_lib_for=lambda cpu: None,
                                 pgo=lambda version: None, expected=lambda version: base / 'expected.json')
        self.ctx = SimpleNamespace(dest=dest, temp=temp, layout=layout, state={'version': '1.4.3'},
                                   reporter=Reporter(out=io.StringIO()))
        self.addCleanup(self.ctx.reporter.close)
        self.log_text = ''
        saved = steps.run_tool
        self.addCleanup(lambda: setattr(steps, 'run_tool', saved))
        steps.run_tool = self.run_tool

    def run_tool(self, ctx, step, script, args, parse=None, cwd=None):
        log = ctx.temp / 'compile.log'
        log.write_text(self.log_text, encoding='utf-8')
        return 1, log

    def test_locked_link_output(self):
        self.log_text = 'link: 0.8 s\n' + self.LLD
        with self.assertRaises(steps.InstallError) as e:
            steps.Compile().run(self.ctx)
        self.assertEqual(e.exception.id, 'compile.exe_locked')
        self.assertTrue(e.exception.params['path'].endswith('totk' + steps.EXE))

    def test_other_failure(self):
        self.log_text = 'runtime/x.c:1:1: error: expected expression\n'
        with self.assertRaises(steps.InstallError) as e:
            steps.Compile().run(self.ctx)
        self.assertEqual(e.exception.id, 'compile.failed')

    def test_message_in_every_language(self):
        for path in sorted((ROOT / 'installer' / 'text').glob('*.json')):
            text = json.loads(path.read_text(encoding='utf-8'))
            self.assertIn('compile.exe_locked', text, path.name)
            self.assertIn('{path}', text['compile.exe_locked'], path.name)
            self.assertIn('{log}', text['compile.exe_locked'], path.name)


class IniTest(unittest.TestCase):
    EXAMPLE = '[display]\n# vk_present = mailbox\n\n[language]\n# locale = en-US\n# lang = en-US\n# x = 1\n'

    def test_example_line_is_activated(self):
        out = ini.set_language(self.EXAMPLE, 'ru')
        self.assertIn('\nlang = ru\n', out)
        self.assertNotIn('# lang', out)
        self.assertIn('# locale = en-US', out)

    def test_active_line_is_rewritten_and_the_rest_kept(self):
        text = '[display]\nvk_present = fifo\n[language]\n  LANG =  ja  \nfps60 = 0\n'
        out = ini.set_language(text, 'de')
        self.assertEqual(out, '[display]\nvk_present = fifo\n[language]\n  lang =  de\nfps60 = 0\n')
        self.assertEqual(ini.get_language(out), 'de')

    def test_the_last_active_language_is_rewritten(self):
        text = 'lang = ru\n[language]\n# lang = fr\n  TOTK_LANG =  ja\nfps_limit = 60\n'
        out = ini.set_language(text, 'de')
        self.assertEqual(out, 'lang = ru\n[language]\n# lang = fr\n  lang =  de\nfps_limit = 60\n')
        self.assertEqual(screens.ini_value(out, 'lang'), 'de')
        self.assertEqual(ini.get_language(out), 'de')

    def test_language_reader_uses_runtime_order_quotes_and_empty_values(self):
        for text, expected in [('lang = ru\nTOTK_LANG = "ja"\n', 'ja'),
                               ('lang = ru\nlang = \nTOTK_LANG = ""\n', 'ru'),
                               ('lang = \nTOTK_LANG = ""\n', None),
                               ('lang = "   "\n', '   ')]:
            with self.subTest(text=text):
                self.assertEqual(ini.get_language(text), expected)

    def test_missing_section_is_added(self):
        self.assertEqual(ini.set_language('fps60 = 0\n', 'fr'), 'fps60 = 0\n\n[language]\nlang = fr\n')
        self.assertEqual(ini.set_language('[language]\nlocale = de-DE\n', 'fr'),
                         '[language]\nlang = fr\nlocale = de-DE\n')

    def test_old_chinese_codes_are_written_as_the_canonical_ones(self):
        self.assertEqual(ini.canonical_language('zh-CN'), 'zh-Hans')
        self.assertEqual(ini.canonical_language('zh-TW'), 'zh-Hant')
        self.assertEqual(ini.canonical_language('ja'), 'ja')
        self.assertNotIn('zh-CN', ini.LANGUAGES)
        self.assertNotIn('zh-TW', ini.LANGUAGES)
        out = ini.set_language(self.EXAMPLE, 'zh-CN')
        self.assertEqual(ini.get_language(out), 'zh-Hans')
        self.assertEqual(ini.get_language(ini.set_language(out, 'zh-TW')), 'zh-Hant')

    def test_language_edits_keep_line_endings_and_bom(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'totk.ini'
            for ending in (b'\n', b'\r\n', b'\r'):
                with self.subTest(ending=ending):
                    original = b'\xef\xbb\xbflang = ja' + ending + b'# keep\r\nvolume = 30\n; no newline'
                    path.write_bytes(original)
                    ini.write(folder, 'de')
                    self.assertEqual(path.read_bytes(), original.replace(b'ja', b'de'))
                    ini.write(folder, 'auto')
                    self.assertEqual(path.read_bytes(), original.replace(b'lang = ja' + ending, b''))

    def test_a_file_that_is_not_utf8_keeps_its_bytes(self):
        # An editor that saves as ANSI: cp1252 'ó' and 'ñ' are not valid UTF-8
        original = '; comentario con acentuación\r\nlang = es\r\nmods_dir = D:\\Juegos\\Añadidos\r\n'.encode('cp1252')
        with self.assertRaises(UnicodeDecodeError):
            original.decode('utf-8')
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'totk.ini'
            path.write_bytes(original)
            self.assertEqual(ini.read_language(folder, automatic=True), 'es')
            self.assertEqual(ini.installed_language(folder, {'lang': 'ja'}), 'es')
            ini.write(folder, 'es')
            self.assertEqual(path.read_bytes(), original)
            ini.write(folder, 'de')
            self.assertEqual(path.read_bytes(), original.replace(b'lang = es', b'lang = de'))
            ini.write(folder, 'auto')
            self.assertEqual(path.read_bytes(), original.replace(b'lang = es\r\n', b''))

    def test_a_utf16_file_becomes_utf8(self):
        text = '; Ключ\r\nlang = es\r\nvsync = 0\r\n'
        for encoding, lang in (('utf-16-le', 'es'), ('utf-16-le', 'de'), ('utf-16-be', 'de'), ('utf-16-le', 'auto')):
            with self.subTest(encoding=encoding, lang=lang), tempfile.TemporaryDirectory() as folder:
                path = Path(folder) / 'totk.ini'
                path.write_bytes(('\ufeff' + text).encode(encoding))
                self.assertEqual(ini.read_language(folder, automatic=True), 'es')
                ini.write(folder, lang)
                want = text.replace('lang = es\r\n', '' if lang == 'auto' else f'lang = {lang}\r\n')
                self.assertEqual(path.read_bytes(), want.encode('utf-8'))

    def test_language_insertions_and_unterminated_lines(self):
        self.assertEqual(ini.set_language('[language]\r\n# lang = ja\rvolume = 25', 'de'),
                         '[language]\r\nlang = de\rvolume = 25')
        self.assertEqual(ini.set_language('volume = 25\r\n[language]', 'de'),
                         'volume = 25\r\n[language]\r\nlang = de\r\n')
        self.assertEqual(ini.set_language('volume = 25\rmotion = 0', 'de'),
                         'volume = 25\rmotion = 0\r\r[language]\rlang = de\r')
        self.assertEqual(ini.set_language('lang = ja', 'de'), 'lang = de')
        self.assertEqual(ini.set_language('lang = ja\r\nTOTK_LANG = de\r# keep', 'auto'), '# keep')

    def test_unchanged_language_does_not_replace_the_file(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'totk.ini'
            original = b'\xef\xbb\xbf[language]\r\nTOTK_LANG = "ja"\r\n# keep'
            path.write_bytes(original)
            with mock.patch.object(ini.os, 'replace') as replace:
                ini.write(folder, 'ja')
                replace.assert_not_called()
            self.assertEqual(path.read_bytes(), original)

    @unittest.skipUnless(os.name == 'posix', 'POSIX file permissions')
    def test_language_write_keeps_existing_permissions(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'totk.ini'
            path.write_bytes(b'lang = ja\n')
            path.chmod(0o640)
            ini.write(folder, 'de')
            self.assertEqual(path.stat().st_mode & 0o777, 0o640)

    def test_language_update_preserves_unrelated_temp_and_cleans_up_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'totk.ini'
            other = path.with_name('totk.ini.tmp')
            path.write_bytes(b'lang = ja\n')
            other.write_bytes(b'other work')
            with mock.patch.object(ini.os, 'replace', side_effect=PermissionError):
                with self.assertRaises(PermissionError):
                    ini.write(folder, 'fr')
            self.assertEqual(path.read_bytes(), b'lang = ja\n')
            self.assertEqual(other.read_bytes(), b'other work')
            self.assertEqual(set(path.parent.iterdir()), {path, other})
            ini.write(folder, 'fr')
            self.assertEqual(other.read_bytes(), b'other work')
            self.assertEqual(path.read_bytes(), b'lang = fr\n')

    def test_write_keeps_user_lines(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            example = d / 'totk.ini.example'
            example.write_text(self.EXAMPLE)
            path = ini.write(d / '', 'en-GB', example)
            self.assertEqual(ini.get_language(path.read_text()), 'en-GB')
            path.write_text(path.read_text().replace('# vk_present = mailbox', 'vk_present = fifo'))
            ini.write(d, 'ja', example)
            text = path.read_text()
            self.assertIn('vk_present = fifo', text)
            self.assertEqual(ini.get_language(text), 'ja')


class ExtractMergeTest(unittest.TestCase):
    """The real merge wrapper with synthetic inputs and hactool output; no game files or keys."""

    LEVELS = '\n'.join(f'        Level {i} (GOOD):' for i in range(6))
    LOG = ('NCA:\nFixed-Key Signature (FAIL): omitted\nNPDM Signature (GOOD): omitted\n'
           'NPDM:\n    ACID:\n        Signature Key (GOOD): 0\n        Signature (FAIL): omitted\n'
           + LEVELS + '\nDone!\n')
    IMAGE = b'synthetic merged image'

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.output, self.logs = self.root / 'romfs', self.root / 'logs'
        self.logs.mkdir()
        self.base, self.update, self.keys = (self.root / name for name in ('base.nsp', 'update.nsp', 'prod.keys'))
        self.log, self.code, self.base_log = self.LOG, 0, self.LEVELS
        self.phases = []
        header = bytearray(0xc00)
        header[0x404] = 4   # one BKTR section
        inputs = [(source, {'size': 1, 'nca_offset': 0}, bytes(header)) for source in (self.base, self.update)]
        self.enterContext(mock.patch.object(steps.extract, 'program_ncas', return_value=({}, inputs)))
        self.enterContext(mock.patch.object(steps.extract, 'copy_range'))
        self.enterContext(mock.patch.object(steps.extract, 'hactool_prod_keys'))
        self.enterContext(mock.patch.object(steps.extract.shutil, 'disk_usage',
                                           return_value=SimpleNamespace(free=100 * steps.GiB)))
        self.enterContext(mock.patch.object(steps.extract, 'run_hactool', side_effect=self.hactool))
        self.index = self.enterContext(mock.patch.object(steps.extract, 'index_romfs', return_value=[]))

    def hactool(self, command, environment):
        if '-x' not in command:
            return 0, self.base_log   # the extra verification that identifies a damaged input
        image = Path(next(arg.split('=', 1)[1] for arg in command if arg.startswith('--section0=')))
        image.write_bytes(self.IMAGE)
        return self.code, self.log

    def merge(self):
        steps.extract.merge_update_romfs(self.base, self.update, self.keys, self.root / 'hactool', self.output,
                                         self.logs, phase=self.phases.append)

    def test_acid_signature_warning_keeps_a_verified_merge(self):
        self.merge()
        image = self.output / 'romfs.bin'
        self.assertEqual(image.read_bytes(), self.IMAGE)
        report = json.loads((self.output / 'index.json').read_text())
        self.assertEqual((report['status'], report['romfs_size'], report['romfs_sha256']),
                         ('pass', len(self.IMAGE), steps.extract.sha256(image)))
        self.assertEqual(self.phases, ['copy', 'merge', 'index'])
        self.assertEqual((self.logs / f'merge_romfs-{self.root.name}.log').read_text(), self.LOG)

    def test_existing_npdm_signature_warning_is_still_allowed(self):
        self.log = self.LOG.replace('NPDM Signature (GOOD)', 'NPDM Signature (FAIL)')
        self.merge()
        self.assertTrue((self.output / 'index.json').is_file())

    def test_data_hash_failures_still_identify_the_damaged_update(self):
        for label in [*(f'Level {i}' for i in range(6)), 'Superblock Hash', 'Hash Table']:
            with self.subTest(label=label):
                self.log = self.LOG + f'        {label} (FAIL): omitted\n'
                with self.assertRaises(steps.extract.DamagedFile) as error:
                    self.merge()
                self.assertEqual(error.exception.path, self.update)
                self.assertIn('diagnose', self.phases)
                self.index.assert_not_called()
                self.assertFalse(self.output.exists())

    def test_base_hash_failure_is_still_identified(self):
        self.log = self.LOG.replace('Level 5 (GOOD)', 'Level 5 (FAIL)')
        self.base_log = self.LEVELS.replace('Level 5 (GOOD)', 'Level 5 (FAIL)')
        with self.assertRaises(steps.extract.DamagedFile) as error:
            self.merge()
        self.assertEqual(error.exception.path, self.base)
        self.index.assert_not_called()

    def test_every_ivfc_level_is_still_required(self):
        for level in range(6):
            with self.subTest(level=level):
                self.log = self.LOG.replace(f'        Level {level} (GOOD):\n', '')
                with self.assertRaisesRegex(ValueError, 'did not verify all six IVFC levels'):
                    self.merge()
                self.index.assert_not_called()
                self.assertFalse(self.output.exists())

    def test_other_hactool_errors_are_still_rejected(self):
        for message in ('Signature Key (FAIL): 0', 'Fixed-Key Index (FAIL): 0', 'Other Signature (FAIL): omitted',
                        'Section (INVALID)', 'Failed to read section', 'Error: cannot save section'):
            with self.subTest(message=message):
                self.log = self.LOG + message + '\n'
                with self.assertRaisesRegex(ValueError, 'hactool merge failed'):
                    self.merge()
                self.index.assert_not_called()
                self.assertFalse(self.output.exists())

    def test_nonzero_exit_is_still_rejected(self):
        self.code = 1
        with self.assertRaisesRegex(ValueError, 'hactool merge failed'):
            self.merge()
        self.index.assert_not_called()
        self.assertFalse(self.output.exists())


class CleanupTest(unittest.TestCase):
    """The real Cleanup step on a finished install whose romfs/ is intact, emptied or gone (#107)."""

    def setUp(self):
        self.steps = steps
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.dest, temp = base / 'dest', base / 'temp'
        (self.dest / 'romfs').mkdir(parents=True)
        temp.mkdir()
        image = b'romfs image'
        (self.dest / 'romfs' / 'romfs.bin').write_bytes(image)
        digest = steps.extract.sha256(self.dest / 'romfs' / 'romfs.bin')
        (self.dest / 'romfs' / 'index.json').write_text(json.dumps({'romfs_size': len(image), 'romfs_sha256': digest}))
        self.expected = {'romfs': {'size': len(image), 'sha256': digest}}
        self.ctx = SimpleNamespace(reporter=Reporter(out=io.StringIO(), log_path=base / 'x.log'), dest=self.dest,
                                   temp=temp, lang='en-US', state={},
                                   layout=SimpleNamespace(ini_example=ROOT / 'totk.ini.example', dev=False,
                                                          python=base / 'python' / 'python.exe', root=base / 'release'))
        self.saved = steps.expected_update
        steps.expected_update = lambda ctx: self.expected

    def tearDown(self):
        self.steps.expected_update = self.saved
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def run_cleanup(self):
        try:
            self.steps.Cleanup().run(self.ctx)
            return 'ok'
        except self.steps.InstallError as e:
            return e.id

    def test_intact_romfs_passes(self):
        self.assertEqual(self.run_cleanup(), 'ok')

    def test_update_preserves_language_changed_after_install(self):
        path = self.dest / 'totk.ini'
        path.write_text('[language]\nlang = en-US\nTOTK_LANG = "de"\n', encoding='utf-8-sig')
        self.ctx.mode = 'update'
        self.ctx.options = SimpleNamespace(lang=None)
        self.ctx.state['lang'] = 'en-US'
        self.ctx.lang = steps.requested_lang(self.ctx)
        self.assertEqual(self.run_cleanup(), 'ok')
        self.assertEqual(ini.get_language(path.read_text(encoding='utf-8-sig')), 'de')
        self.assertEqual(self.ctx.state['lang'], 'de')

    def test_update_preserves_automatic_language(self):
        path = self.dest / 'totk.ini'
        path.write_text('[language]\n# lang = en-US\nlocale = fr-CA\n')
        self.ctx.mode = 'update'
        self.ctx.options = SimpleNamespace(lang=None)
        self.ctx.state['lang'] = 'de'
        self.ctx.lang = steps.requested_lang(self.ctx)
        self.assertEqual(self.ctx.lang, 'auto')
        self.assertEqual(self.run_cleanup(), 'ok')
        self.assertIsNone(ini.get_language(path.read_text()))
        self.assertIn('locale = fr-CA', path.read_text())
        self.assertEqual(self.ctx.state['lang'], 'auto')
        self.assertEqual(steps.requested_lang(self.ctx), 'auto')

    def test_explicit_automatic_removes_all_language_overrides(self):
        path = self.dest / 'totk.ini'
        path.write_text('lang = de\n[language]\nTOTK_LANG = "ja"\nlocale = fr-CA\n')
        self.ctx.mode = 'update'
        self.ctx.options = SimpleNamespace(lang='auto')
        self.ctx.state['lang'] = 'de'
        self.ctx.lang = steps.requested_lang(self.ctx)
        self.assertEqual(self.run_cleanup(), 'ok')
        self.assertIsNone(ini.get_language(path.read_text()))
        self.assertIn('locale = fr-CA', path.read_text())
        self.ctx.options.lang = 'ko'
        self.assertEqual(steps.requested_lang(self.ctx), 'ko')

    def test_update_language_precedence(self):
        self.ctx.mode = 'resume'
        self.ctx.state['lang'] = 'fr'
        self.ctx.options = SimpleNamespace(lang=None)
        path = self.dest / 'totk.ini'
        for content in (None, b'lang = unknown'):
            if content is not None:
                path.write_bytes(content)
            self.assertEqual(steps.requested_lang(self.ctx), 'fr')
        path.write_bytes(b'; \xff')   # saved as ANSI, without a language: the game reads it and picks its own
        self.assertEqual(steps.requested_lang(self.ctx), 'auto')
        path.write_text('lang = zh-TW')
        self.assertEqual(steps.requested_lang(self.ctx), 'zh-Hant')
        self.ctx.options.lang = 'ja'
        self.assertEqual(steps.requested_lang(self.ctx), 'ja')
        self.ctx.options.lang = None
        self.ctx.mode = 'install'
        self.assertIsNone(steps.requested_lang(self.ctx))

    def test_selected_language_overrides_the_last_duplicate(self):
        path = self.dest / 'totk.ini'
        path.write_text('lang = ru\n[language]\nTOTK_LANG = ja\n[display]\nfps_limit = 60\n')
        self.assertEqual(self.run_cleanup(), 'ok')
        text = path.read_text()
        self.assertEqual(screens.ini_value(text, 'lang'), self.ctx.lang)
        self.assertEqual(ini.get_language(text), self.ctx.state['lang'])
        self.assertIn('lang = ru\n', text)
        self.assertIn('fps_limit = 60\n', text)

    def test_keeps_build_and_writes_rebuild_command(self):
        for name in ('gen', 'build', 'check'):
            (self.ctx.temp / name).mkdir()
        self.assertEqual(self.run_cleanup(), 'ok')
        self.assertTrue((self.ctx.temp / 'gen').is_dir() and (self.ctx.temp / 'build').is_dir())
        self.assertFalse((self.ctx.temp / 'check').exists())
        lines = (self.dest / 'build-cache' / 'rebuild.txt').read_text(encoding='utf-8').splitlines()
        self.assertEqual(lines[1:], ['-c', steps.REBUILD_BOOT, str(self.ctx.layout.root), '--root',
                                     str(self.ctx.layout.root), '--rebuild', str(self.dest)])

    def test_appimage_rebuild_command_starts_the_appimage(self):
        # The AppImage's mount, where its Python lives, is gone once the setup exits (#560, #403)
        appimage = Path(self.tmp.name) / 'TotK-Setup-x86_64.AppImage'
        appimage.write_bytes(b'')
        with mock.patch.dict('os.environ', {'APPIMAGE': str(appimage)}):
            self.assertEqual(self.run_cleanup(), 'ok')
        lines = (self.dest / 'build-cache' / 'rebuild.txt').read_text(encoding='utf-8').splitlines()
        self.assertEqual(lines, [str(appimage.resolve()), '--rebuild', str(self.dest)])

    def test_appimage_variable_without_the_file_keeps_the_python_command(self):
        with mock.patch.dict('os.environ', {'APPIMAGE': str(Path(self.tmp.name) / 'gone.AppImage')}):
            self.assertEqual(self.run_cleanup(), 'ok')
        lines = (self.dest / 'build-cache' / 'rebuild.txt').read_text(encoding='utf-8').splitlines()
        self.assertEqual(lines[1:3], ['-c', steps.REBUILD_BOOT])

    def test_removes_only_stale_part_folders(self):
        # make_romfs_patches.py's unfinished folders: an hour-old one is a stopped run's, a fresh one a running one's
        old, fresh = self.dest / 'romfs-patches-2560x1080.part-41', self.dest / 'romfs-patches-pc.part-stale-42'
        for folder in (old, fresh):
            (folder / 'UI').mkdir(parents=True)
            (folder / 'UI' / 'a.zs').write_bytes(b'x')
        (self.dest / 'romfs-patches-2560x1080').mkdir()
        hour = steps.time.time() - steps.PART_STALE_S - 60
        for path in (old, old / 'UI', old / 'UI' / 'a.zs'):
            steps.os.utime(path, (hour, hour))
        self.assertEqual(self.run_cleanup(), 'ok')
        self.assertFalse(old.exists())
        self.assertTrue(fresh.is_dir() and (self.dest / 'romfs-patches-2560x1080').is_dir())
        self.assertIsNone(steps.SHAPED_FOLDER.match(old.name))   # the Shapes step's own clean-up leaves them

    def test_emptied_romfs_fails(self):
        for p in (self.dest / 'romfs').iterdir():
            p.unlink()
        self.assertEqual(self.run_cleanup(), 'cleanup.romfs_unreadable')

    def test_missing_romfs_fails(self):
        self.steps.remove(self.dest / 'romfs')
        self.assertEqual(self.run_cleanup(), 'cleanup.romfs_unreadable')

    def test_romfs_of_another_size_fails(self):
        (self.dest / 'romfs' / 'romfs.bin').write_bytes(b'short')
        self.assertEqual(self.run_cleanup(), 'cleanup.romfs_unreadable')


def fake_release(root, version='1.0+abc'):
    """A folder release_layout reads as a release: VERSION, the Python file and one file per other kit item."""
    for name in layouts.KIT_ITEMS:
        if '.' in name or name == 'VERSION':
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(version + '\n' if name == 'VERSION' else name)
        else:
            (root / name).mkdir(parents=True, exist_ok=True)
            (root / name / 'f.txt').write_text(name)
    layouts.release_python(root).parent.mkdir(parents=True, exist_ok=True)
    layouts.release_python(root).write_bytes(b'')
    (root / 'TotK-Setup.exe').write_bytes(b'launcher')
    (root / 'installer' / '__pycache__').mkdir()
    (root / 'installer' / '__pycache__' / 'x.pyc').write_bytes(b'')
    return layouts.release_layout(root)


class KitCancellationTest(unittest.TestCase):
    """Publication cancellation must not strand the installed tools under build-kit.old."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.setup, self.dest = root / 'setup', root / 'game'
        self.setup.mkdir()
        self.dest.mkdir()
        (self.setup / 'VERSION').write_text('new release')
        self.kit = self.dest / layouts.KIT
        self.kit.mkdir()
        (self.kit / 'VERSION').write_text('installed release')
        (self.kit / 'old-only.txt').write_text('installed tools')
        self.ctx = SimpleNamespace(layout=SimpleNamespace(root=self.setup), dest=self.dest,
                                   reporter=Reporter(out=io.StringIO()))
        uses = mock.patch.object(layouts, 'uses_kit', return_value=True)
        items = mock.patch.object(layouts, 'KIT_ITEMS', ('VERSION',))
        uses.start()
        items.start()
        self.addCleanup(uses.stop)
        self.addCleanup(items.stop)

    def test_interrupted_swap_restores_the_installed_kit_before_copying(self):
        old = self.kit.with_name(layouts.KIT + '.old')
        self.kit.rename(old)
        with mock.patch.object(steps.shutil, 'copy2', side_effect=OSError('disk full')):
            with self.assertRaises(steps.InstallError) as error:
                steps.Kit().run(self.ctx)
        self.assertEqual(error.exception.id, 'kit.copy_failed')
        self.assertEqual((self.kit / 'old-only.txt').read_text(), 'installed tools')
        self.assertFalse(old.exists())

    def test_blocked_recovery_keeps_the_backup_for_the_next_run(self):
        old = self.kit.with_name(layouts.KIT + '.old')
        self.kit.rename(old)
        with mock.patch.object(steps.os, 'replace', side_effect=PermissionError('kit in use')), \
             mock.patch.object(steps, 'KIT_RETRY_SECONDS', 0):
            with self.assertRaises(steps.InstallError) as error:
                steps.Kit().run(self.ctx)
        self.assertEqual(error.exception.id, 'kit.in_use')
        self.assertEqual((old / 'old-only.txt').read_text(), 'installed tools')
        steps.Kit().run(self.ctx)
        self.assertEqual((self.kit / 'VERSION').read_text(), 'new release')
        self.assertFalse(old.exists())

    def test_cancel_during_publication_restores_the_installed_kit(self):
        replace = os.replace
        new = self.kit.with_name(layouts.KIT + '.new')

        def cancel_new(src, dst):
            if Path(src) == new:
                raise KeyboardInterrupt
            return replace(src, dst)

        with mock.patch.object(steps.os, 'replace', side_effect=cancel_new):
            with self.assertRaises(KeyboardInterrupt):
                steps.Kit().run(self.ctx)
        self.assertEqual((self.kit / 'VERSION').read_text(), 'installed release')
        self.assertEqual((self.kit / 'old-only.txt').read_text(), 'installed tools')
        self.assertFalse(self.kit.with_name(layouts.KIT + '.old').exists())

    def test_failed_publication_restores_the_installed_kit(self):
        replace = os.replace
        new = self.kit.with_name(layouts.KIT + '.new')

        def reject_new(src, dst):
            if Path(src) == new:
                raise PermissionError('new kit is still being scanned')
            return replace(src, dst)

        with mock.patch.object(steps.os, 'replace', side_effect=reject_new), \
             mock.patch.object(steps, 'KIT_RETRY_SECONDS', 0):
            with self.assertRaises(steps.InstallError) as error:
                steps.Kit().run(self.ctx)
        self.assertEqual(error.exception.id, 'kit.in_use')
        self.assertEqual((self.kit / 'old-only.txt').read_text(), 'installed tools')


@unittest.skipUnless(steps.os.name == 'nt', 'the build kit is Windows-only')
class KitTest(unittest.TestCase):
    """The build kit: the setup's release folder copied into the install folder, the later steps and the rebuild
    command pointed at it, and an older setup's temp folder taken over."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.setup, self.dest = base / 'TotK-Setup', base / 'game'
        self.dest.mkdir()
        self.layout = fake_release(self.setup)
        self.missing = mock.patch.object(Layout, 'missing', lambda self, cpu='v3': [])
        self.missing.start()
        self.releases = []

    def tearDown(self):
        for release in self.releases:
            release()
        self.missing.stop()
        self.tmp.cleanup()

    def ctx(self, layout):
        return SimpleNamespace(layout=layout, dest=self.dest, reporter=Reporter(out=io.StringIO()))

    def install(self):
        ctx = self.ctx(self.layout)
        kit = steps.Kit()
        self.assertFalse(kit.current(ctx, {}))
        kit.run(ctx)
        kit.settle(ctx)
        return ctx, kit

    def test_copies_the_release_and_the_next_steps_run_from_it(self):
        ctx, kit = self.install()
        folder = self.dest / 'build-kit'
        self.assertEqual(ctx.layout.root, folder.resolve())
        self.assertEqual(ctx.layout.release, '1.0+abc')
        self.assertEqual(sorted(p.name for p in folder.iterdir()), sorted(layouts.KIT_ITEMS))
        self.assertFalse((folder / 'installer' / '__pycache__').exists())
        self.assertFalse((self.dest / 'build-kit.new').exists() or (self.dest / 'build-kit.old').exists())
        self.assertTrue(kit.current(self.ctx(self.layout), {}))

    def test_the_kits_own_rebuild_keeps_it(self):
        ctx, kit = self.install()
        (self.dest / 'build-kit' / 'tools' / 'mark').write_text('kept')
        self.assertTrue(kit.current(ctx, {}))
        kit.run(ctx)
        kit.settle(ctx)
        self.assertEqual((self.dest / 'build-kit' / 'tools' / 'mark').read_text(), 'kept')

    def test_a_newer_setup_replaces_the_kit(self):
        self.install()
        (self.dest / 'build-kit' / 'tools' / 'old-only').write_text('old')
        self.layout = fake_release(Path(self.tmp.name) / 'TotK-Setup-2', '1.1+def')
        ctx, _ = self.install()
        self.assertEqual(ctx.layout.release, '1.1+def')
        self.assertFalse((self.dest / 'build-kit' / 'tools' / 'old-only').exists())

    def hold_while_copying(self, release_after):
        """A scanner: every file the kit copy writes stays open without FILE_SHARE_DELETE until release_after seconds
        have passed (None: for the whole test)."""
        real, held = shutil.copy2, []

        def copy2(src, dst, **kw):
            out = real(src, dst, **kw)
            held.append(open(dst, 'rb'))
            return out

        def release():
            while held:
                held.pop().close()

        self.releases.append(release)
        if release_after is not None:
            threading.Timer(release_after, release).start()
        return mock.patch.object(steps.shutil, 'copy2', copy2)

    def run_kit(self, seconds, release_after):
        log_path = Path(self.tmp.name) / 'install.log'
        rep = Reporter(out=io.StringIO(), log_path=log_path)
        self.releases.append(rep.log_file.close)
        ctx = SimpleNamespace(layout=self.layout, dest=self.dest, reporter=rep)
        with self.hold_while_copying(release_after), mock.patch.object(steps, 'KIT_RETRY_SECONDS', seconds, create=True),                 mock.patch.object(steps, 'KIT_RETRY_PAUSE', 0.1, create=True):
            try:
                steps.Kit().run(ctx)
            except steps.InstallError as e:
                return e, log_path.read_text(encoding='utf-8')
        return None, log_path.read_text(encoding='utf-8')

    def test_a_scanner_holding_the_new_kit_for_a_few_seconds_only_delays_the_install(self):
        error, log = self.run_kit(4, 1.0)
        self.assertIsNone(error)
        self.assertTrue((self.dest / 'build-kit' / 'VERSION').is_file())
        self.assertFalse((self.dest / 'build-kit.new').exists())
        self.assertIn('retrying', log)

    def test_a_scanner_that_never_lets_go_fails_with_the_os_error_and_keeps_the_old_kit(self):
        self.install()
        (self.dest / 'build-kit' / 'tools' / 'old-only').write_text('old')
        self.layout = fake_release(Path(self.tmp.name) / 'TotK-Setup-2', '1.1+def')
        error, log = self.run_kit(1, None)
        self.assertEqual(error.id, 'kit.in_use')
        self.assertEqual((self.dest / 'build-kit' / 'tools' / 'old-only').read_text(), 'old')
        self.assertIn('WinError', log)

    def test_a_scanner_that_never_lets_go_with_no_old_kit_fails_cleanly(self):
        error, log = self.run_kit(1, None)
        self.assertEqual(error.id, 'kit.in_use')
        self.assertFalse((self.dest / 'build-kit').exists())
        self.assertIn('WinError', log)

    def test_rebuild_command_is_relative_to_the_install_folder(self):
        ctx, _ = self.install()
        cmd = steps.rebuild_command(ctx)
        self.assertEqual(cmd, [str(Path('build-kit', 'python', 'pythonw.exe' if (
            ctx.layout.python.with_name('pythonw.exe')).is_file() else 'python.exe')), '-c', steps.REBUILD_BOOT,
            'build-kit', '--root', 'build-kit', '--rebuild', '.'])
        self.assertFalse(any(str(self.dest) in a or str(self.setup) in a for a in cmd))

    def test_the_kits_builds_are_portable(self):
        ctx, _ = self.install()
        ctx.temp, ctx.state = self.dest / 'build-cache' / 'work', {'version': '1.4.3'}
        self.assertIn('--portable', steps.build_args(ctx, ctx.temp / 'gen'))
        ctx.layout = Layout(root=ROOT, dev=True, release='x', python=Path('python'), tools=Path('tools'),
                            recomp=Path('recomp'), llvm=Path('llvm'), deps=None, runtime=Path('rt'),
                            runtime_lib=Path('lib'), ninja=Path('ninja'), hactool=Path('hactool'), xlate=Path('xlate'))
        self.assertNotIn('--portable', steps.build_args(ctx, ctx.temp / 'gen'))

    def test_dev_mode_has_no_kit(self):
        ctx = self.ctx(SimpleNamespace(dev=True, release='x', root=ROOT))
        kit = steps.Kit()
        self.assertTrue(kit.current(ctx, {}))
        self.assertEqual(kit.run(ctx), {})
        kit.settle(ctx)
        self.assertFalse((self.dest / 'build-kit').exists())

    def test_temp_folder_of_an_older_setup_moves_in(self):
        old = layouts.temp_folder(self.setup / 'temp', self.dest)
        (old / 'gen').mkdir(parents=True)
        (old / 'gen' / '.install-key').write_text('k')
        (self.dest / 'build-cache').mkdir()
        (self.dest / 'build-cache' / 'rebuild.txt').write_text(
            '\n'.join(['py', '-c', 'boot', str(self.setup), '--root', str(self.setup), '--rebuild', str(self.dest)]))
        temp = layouts.temp_for(self.layout, self.dest)
        self.assertEqual(temp, self.dest / 'build-cache' / 'work')
        self.assertIn('moved', steps.adopt_old_temp(self.layout, self.dest, temp))
        self.assertEqual((temp / 'gen' / '.install-key').read_text(), 'k')
        self.assertFalse(old.exists())
        self.assertIsNone(steps.adopt_old_temp(self.layout, self.dest, temp))   # once: the new one exists now

    def test_no_temp_folder_to_take_over(self):
        temp = layouts.temp_for(self.layout, self.dest)
        self.assertIsNone(steps.adopt_old_temp(self.layout, self.dest, temp))
        (self.dest / 'build-cache').mkdir()
        (self.dest / 'build-cache' / 'rebuild.txt').write_text('build-kit\\python\\pythonw.exe\n-c\nboot\nbuild-kit\n')
        self.assertIsNone(steps.adopt_old_temp(self.layout, self.dest, temp))


class RuntimeKeyTest(unittest.TestCase):
    def test_clangs_folder_is_not_in_the_key(self):
        layout = SimpleNamespace(clang=Path('clang'), tools=Path('tools'), runtime=Path('rt'), deps=None, sysroot=None,
                                 dlls=(), runtime_lib_for=lambda cpu: None)
        keys = []
        for where in ('C:/setup/llvm/bin', 'D:/game/build-kit/llvm/bin'):
            out = f'clang version 23\nTarget: x86_64-w64-windows-gnu\nInstalledDir: {where}\nConfiguration file: {where}/x.cfg\n'
            with mock.patch.object(steps.subprocess, 'run', return_value=SimpleNamespace(stdout=out)):
                keys.append(steps.runtime_key(SimpleNamespace(layout=layout)))
        self.assertEqual(keys[0], keys[1])


class FreeSpaceTest(unittest.TestCase):
    def test_missing_folders_use_the_nearest_existing_parent(self):
        with tempfile.TemporaryDirectory() as d:
            parent = Path(d)
            path = parent / 'missing' / 'install'
            with mock.patch.object(steps.shutil, 'disk_usage', return_value=SimpleNamespace(free=1234)) as usage:
                self.assertEqual(steps.free_bytes(path), (1234, parent.stat().st_dev))
            usage.assert_called_once_with(parent)
            self.assertFalse(path.parent.exists())

    def test_missing_root_reports_the_filesystem_error(self):
        path = Path(ROOT.anchor) / 'missing' / 'install'
        root = Path(path.anchor)
        error = FileNotFoundError(2, 'No such file or directory', str(root))
        # Bound the failed existence checks so the old parent walk cannot hang the test suite.
        with mock.patch.object(Path, 'exists', side_effect=[False] * (len(path.parents) + 1)):
            with mock.patch.object(steps.shutil, 'disk_usage', side_effect=error) as usage:
                with self.assertRaises(FileNotFoundError) as raised:
                    steps.free_bytes(path)
        self.assertIs(raised.exception, error)
        usage.assert_called_once_with(root)


class MissingLibraryTest(unittest.TestCase):
    """#1428, #1315, #1419: a system library the release's libSDL3.so.0 links is missing; the setup names it (and the
    package that provides it) before the lift, and after a game start the loader stopped, instead of exit code 127."""

    LDD = ('\tlinux-vdso.so.1 (0x00007ffd)\n\tlibXss.so.1 => not found\n'
           '\tlibX11.so.6 => /usr/lib64/libX11.so.6 (0x00007f00)\n\tlibdecor-0.so.0 => not found\n')

    def test_packages_of_known_libraries(self):
        self.assertEqual(steps.library_packages(['libXss.so.1']),
                         ' (Fedora: libXScrnSaver, Debian/Ubuntu: libxss1, Arch: libxss)')
        self.assertEqual(steps.library_packages(['libXss.so.1', 'libfoo.so.9', 'libdecor-0.so.0']),
                         ' (Fedora: libXScrnSaver libdecor, Debian/Ubuntu: libxss1 libdecor-0-0, '
                         'Arch: libxss libdecor)')
        self.assertEqual(steps.library_packages(['libfoo.so.9']), '')

    def test_ldd_not_found_lines(self):
        runs = []

        def ldd(cmd, **kw):
            runs.append(cmd)
            return SimpleNamespace(returncode=1, stdout=self.LDD, stderr='')
        with mock.patch.object(steps.sys, 'platform', 'linux'), mock.patch.object(steps.subprocess, 'run', ldd):
            self.assertEqual(steps.missing_libraries([Path('a/libSDL3.so.0'), Path('b/libother.so')]),
                             ['libXss.so.1', 'libdecor-0.so.0'])
        self.assertEqual([c[0] for c in runs], ['ldd', 'ldd'])

    def test_no_ldd_or_not_linux(self):
        def missing(cmd, **kw):
            raise FileNotFoundError('ldd')
        with mock.patch.object(steps.sys, 'platform', 'linux'), mock.patch.object(steps.subprocess, 'run', missing):
            self.assertEqual(steps.missing_libraries([Path('libSDL3.so.0')]), [])
        with mock.patch.object(steps.sys, 'platform', 'win32'):
            self.assertEqual(steps.missing_libraries([Path('SDL3.dll')]), [])

    def test_loader_error_in_the_prepare_log(self):
        with tempfile.TemporaryDirectory() as d:
            log = Path(d) / 'prepare-prepare_shaders.log'
            log.write_text('/home/p/TotK/totk: error while loading shared libraries: libXss.so.1: cannot open shared '
                           'object file: No such file or directory\ntotk.exe --prepare-shaders: rc=127\n'
                           '/home/p/TotK/totk: error while loading shared libraries: libXss.so.1: cannot open shared '
                           'object file: No such file or directory\n', encoding='utf-8')
            self.assertEqual(steps.loader_missing(log), ['libXss.so.1'])
            self.assertEqual(steps.loader_missing(Path(d) / 'none.log'), [])

    def test_messages_take_the_parameters(self):
        for path in (ROOT / 'installer' / 'text').glob('*.json'):
            catalog = json.loads(path.read_text(encoding='utf-8'))
            for id in ('check.libraries_missing', 'prepare.libraries_missing'):
                text = catalog[id].format(libraries='libXss.so.1', packages=' (Fedora: libXScrnSaver)', log='x.log')
                self.assertIn('libXss.so.1', text, (path.name, id))
                self.assertIn('libXScrnSaver', text, (path.name, id))


class BaseGameCheckTest(unittest.TestCase):
    """Issue #261: an update NSP chosen as the base game was reported as "not Tears of the Kingdom"."""
    BASE, UPDATE = '0100F2C0115B6000', '0100F2C0115B6800'

    @staticmethod
    def nca(content_type, title_id):
        return ({'name': 'x.nca', 'nca_offset': 0, 'size': 0xc00, 'content_type': content_type, 'title_id': title_id}, b'')

    def test_update_package_names_the_update(self):
        # An update NSP keeps the base title id on its Program NCA; only its Meta NCA carries the update id.
        records = [self.nca(0, self.BASE), self.nca(1, self.UPDATE)]
        with self.assertRaises(ValueError):
            steps.program_nca(records)
        self.assertEqual(steps.base_misuse(records), 'check.base_is_update')

    def test_combined_package_is_named(self):
        records = [self.nca(0, self.BASE), self.nca(1, self.BASE), self.nca(1, self.UPDATE)]
        self.assertEqual(steps.base_misuse(records), 'check.base_combined')

    def test_plain_base_game_passes(self):
        records = [self.nca(0, self.BASE), self.nca(1, self.BASE), self.nca(3, self.BASE)]
        self.assertIsNone(steps.base_misuse(records))
        self.assertEqual(steps.program_nca(records)[0]['title_id'], self.BASE)


class ShapesTest(unittest.TestCase):
    """installer/screens.py and the shapes step: one folder per screen shape, only for the displays and the prompts
    style this player has (runtime/cfg.c cfg_shape_size maps the game resolution the same way)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dest = Path(self.tmp.name)
        self.ctx = SimpleNamespace(dest=self.dest, keys={'prepare': 'p'}, layout=SimpleNamespace(tools=ROOT / 'tools'),
                                   reporter=Reporter(out=io.StringIO()))
        self.saved = steps.run_tool, steps.game_version, screens.displays
        steps.game_version = lambda ctx: '1.4.3'
        self.calls = []

        def run(ctx, step, script, args, parse=None, cwd=None):
            self.calls.append([str(a) for a in args])
            out = Path(args[args.index('--out') + 1])
            out.mkdir(parents=True)
            (out / 'manifest.tsv').write_text('#\n')
            return 0, None
        steps.run_tool = run

    def tearDown(self):
        steps.run_tool, steps.game_version, screens.displays = self.saved
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def test_shape_rule(self):
        self.assertEqual([screens.shape_size(*s) for s in ((5120, 2160), (3440, 1440), (1920, 800), (2560, 1600),
                                                           (1920, 1080), (1024, 768), (3120, 1440), (2560, 1200),
                                                           (1280, 1024), (1080, 1920), (7680, 1440), (7680, 2160))],
                         ['2560x1080', '3440x1440', '3840x1600', '1280x800', None, '1440x1080', '2340x1080',
                          '2560x1200', None, None, None, '3840x1080'])
        self.assertIsNone(screens.shape_size(2560, 1200, listed=True))   # a display of an unlisted shape
        self.assertEqual(screens.default_size(3440, 1440), '2560x1080')   # runtime/cfg.c screen_default
        self.assertEqual(screens.default_size(1280, 800), '1280x800')

    def test_prompts_style_as_the_game_picks_it(self):
        self.assertEqual([screens.prompts_style(t) for t in ('', 'prompts = pc', 'prompts = xbox',
                                                             'pad_layout = nintendo\nprompts = xbox',
                                                             'pad_layout = xbox_prompts', 'prompts = nintendo')],
                         ['live', 'pc', 'xbox-label', 'xbox', 'xbox', None])
        self.assertEqual([screens.prompts_style(t) for t in ('prompts = playstation', 'prompts = PS',
                                                             'pad_layout = nintendo\nprompts = playstation',
                                                             'pad_layout = xbox\nprompts = playstation')],
                         ['playstation-xbox', 'playstation-xbox', 'playstation', 'playstation-xbox'])

    def test_playstation_shapes_replace_every_older_shaped_folder(self):
        screens.displays = lambda: [(2560, 1080)]
        (self.dest / 'totk.ini').write_text('pad_layout = auto\nprompts = playstation\n')
        for old in ('romfs-patches-playstation-1280x800', 'romfs-patches-playstation-xbox-3440x1440-hud21x9',
                    'romfs-patches-xbox-label-2560x1080', 'romfs-patches-playstation-xbox'):
            (self.dest / old).mkdir()
        (self.dest / 'romfs-patches-playstation-xbox' / 'manifest.tsv').write_text('#\n')
        record = steps.Shapes().run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080', 'romfs-patches-playstation-xbox-2560x1080'])
        self.assertEqual(sorted(p.name for p in self.dest.iterdir() if p.is_dir()),
                         ['romfs-patches-2560x1080', 'romfs-patches-playstation-xbox',
                          'romfs-patches-playstation-xbox-2560x1080'])
        self.assertEqual(self.calls[-1][self.calls[-1].index('--prompts') + 1], 'playstation-xbox')

    def test_wanted_from_displays_and_ini(self):
        (self.dest / 'totk.ini').write_text('[display]\noutput_res = 3000x2000\n[input]\nprompts = pc\n')
        self.assertEqual(screens.wanted(self.dest, [(3440, 1440), (1920, 1080), (800, 1280)]),
                         (['2560x1080', '3440x1440', '1280x800', '1920x1280'], 'pc'))
        self.assertEqual(screens.wanted(self.dest / 'none', [(2560, 1440)]), ([], 'live'))

    def test_wanted_unlisted_output_res_gets_its_own_size(self):
        (self.dest / 'totk.ini').write_text('output_res = 2560x1200\n')
        self.assertEqual(screens.wanted(self.dest, [(2560, 1200), (1600, 1200)]), (['1440x1080', '2560x1200'], 'live'))

    def test_layout_settings_keep_the_last_nonempty_value(self):
        for empty in ('', '   ', '""'):
            with self.subTest(empty=empty):
                text = f'prompts = xbox\nTOTK_PROMPTS = "pc"\nprompts = {empty}\n'
                self.assertEqual(screens.ini_value(text, 'prompts'), 'pc')
                self.assertEqual(screens.prompts_style(text), 'pc')
        self.assertEqual(screens.ini_value('prompts = pc\n# prompts = xbox\n; prompts = xbox', 'prompts'), 'pc')
        # cfg.c trims the whole value and removes matching quotes; it does not strip inline comments.
        self.assertEqual(screens.ini_value('prompts = pc # comment', 'prompts'), 'pc # comment')

    def test_quoted_pad_layout_selects_the_matching_prompts(self):
        self.assertEqual(screens.prompts_style('TOTK_PAD_LAYOUT = "nintendo"\nprompts = "PS"'), 'playstation')
        self.assertEqual(screens.prompts_style('pad_layout = "xbox_prompts"'), 'xbox')

    def test_shapes_generate_the_layouts_selected_by_quoted_or_repeated_settings(self):
        screens.displays = lambda: []
        (self.dest / 'romfs-patches-pc').mkdir()
        (self.dest / 'romfs-patches-pc' / 'manifest.tsv').write_text('#\n')
        for trailing in ('', '\noutput_res =\nTOTK_PROMPTS = ""\nhud_width =   \n'):
            with self.subTest(trailing=trailing):
                (self.dest / 'totk.ini').write_text('[display]\nTOTK_OUTPUT_RES = "3840x1080"\n'
                                                  'hud_width = "16:9"\n[input]\nprompts = "pc"\n' + trailing)
                ctx = SimpleNamespace(**vars(self.ctx))
                record = steps.Shapes().run(ctx)
                self.assertEqual(record['folders'], ['romfs-patches-3840x1080', 'romfs-patches-pc-3840x1080',
                                                     'romfs-patches-3840x1080-hud16x9',
                                                     'romfs-patches-pc-3840x1080-hud16x9'])
                self.assertTrue(steps.Shapes().current(ctx, record))

    def test_run_writes_only_the_wanted_folders(self):
        screens.displays = lambda: [(2560, 1080)]
        (self.dest / 'totk.ini').write_text('pad_layout = nintendo\nprompts = xbox\n')
        for old in ('romfs-patches-3440x1440', 'romfs-patches-pc-1280x800', 'romfs-patches-xbox'):
            (self.dest / old).mkdir()
        (self.dest / 'romfs-patches-xbox' / 'manifest.tsv').write_text('#\n')
        step = steps.Shapes()
        step.key(self.ctx)
        record = step.run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080', 'romfs-patches-xbox-2560x1080'])
        self.assertEqual(sorted(p.name for p in self.dest.iterdir() if p.is_dir()),
                         ['romfs-patches-2560x1080', 'romfs-patches-xbox', 'romfs-patches-xbox-2560x1080'])
        self.assertEqual(self.calls[0][-2:], ['--aspect', '2560x1080'])
        self.assertTrue(step.current(self.ctx, record))

    def test_pc_prompts_shapes_follow_the_bindings(self):
        screens.displays = lambda: [(3440, 1440)]
        (self.dest / 'totk.ini').write_text('[input]\nprompts = pc\nbind_attack = key:f\n')
        (self.dest / 'romfs-patches-pc').mkdir()
        (self.dest / 'romfs-patches-pc' / 'manifest.tsv').write_text('#\n')
        step = steps.Shapes()
        self.ctx.keys['pc_prompts'] = 'a'
        key = step.key(self.ctx)
        self.ctx.keys['pc_prompts'] = 'b'
        self.assertNotEqual(step.key(self.ctx), key)
        record = step.run(self.ctx)
        # the display's own shape and that of the 2560x1080 the game defaults to on it (runtime/cfg.c screen_default)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080', 'romfs-patches-pc-2560x1080',
                                             'romfs-patches-3440x1440', 'romfs-patches-pc-3440x1440'])
        self.assertEqual(self.calls[1][-4:], ['--reuse', str(self.dest / 'romfs-patches-pc'), '--binds',
                                              str(self.dest / 'totk.ini')])
        self.assertNotIn('--binds', self.calls[0])

    def test_selected_hud_only_for_needed_canonical_shapes(self):
        screens.displays = lambda: [(5120, 1440), (3840, 1080), (2560, 1600)]
        (self.dest / 'totk.ini').write_text('output_res = 5120x2160\nhud_width = 21:9\n')
        step = steps.Shapes()
        record = step.run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080', 'romfs-patches-2560x1080-hud21x9',
                                             'romfs-patches-3840x1080', 'romfs-patches-3840x1080-hud21x9',
                                             'romfs-patches-1280x800'])
        caps = [c for c in self.calls if '--hud' in c]
        self.assertEqual(len(caps), 2)
        self.assertEqual(caps[0][-4:], ['--aspect', '2560x1080', '--hud', '21:9'])
        self.assertEqual(caps[1][-4:], ['--aspect', '3840x1080', '--hud', '21:9'])
        self.assertTrue(step.current(self.ctx, record))
        (self.dest / record['folders'][3] / 'manifest.tsv').unlink()
        self.assertFalse(step.current(self.ctx, record))

    def test_hud_key_and_cleanup_follow_selection(self):
        screens.displays = lambda: [(2560, 1080)]
        ini = self.dest / 'totk.ini'
        ini.write_text('hud_width = full\n')
        step = steps.Shapes()
        full_key = step.key(self.ctx)
        for name in ('romfs-patches-3840x1080-hud21x9', 'romfs-patches-pc-2560x1080-hud16x9',
                     'romfs-patches-player-custom'):
            (self.dest / name).mkdir()
        ini.write_text('TOTK_HUD_WIDTH = 16:9\n')
        self.assertNotEqual(step.key(self.ctx), full_key)
        record = step.run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080', 'romfs-patches-2560x1080-hud16x9'])
        self.assertFalse((self.dest / 'romfs-patches-3840x1080-hud21x9').exists())
        self.assertFalse((self.dest / 'romfs-patches-pc-2560x1080-hud16x9').exists())
        self.assertTrue((self.dest / 'romfs-patches-player-custom').is_dir())
        self.calls.clear()
        ini.write_text('hud_width = full\n')
        record = step.run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-2560x1080'])
        self.assertTrue(all('--hud' not in c for c in self.calls))
        self.assertFalse((self.dest / 'romfs-patches-2560x1080-hud16x9').exists())

    def test_full_hud_keeps_the_key_of_a_setup_before_hud_width(self):
        # An install that writes no capped folder keeps the Shapes key it had, so its next setup run prepares nothing
        screens.displays = lambda: [(2560, 1080), (2560, 1600)]
        step = steps.Shapes()
        sizes, style = step.wanted(self.ctx)
        old = steps.fingerprint('shapes-2', 'p', '', style or 'nintendo', *sizes)
        self.assertEqual(step.key(self.ctx), old)
        (self.dest / 'totk.ini').write_text('hud_width = full\n')
        self.assertEqual(step.key(self.ctx), old)
        # a cap no shape here is wider than writes nothing either
        screens.displays = lambda: [(2560, 1600)]
        del self.ctx.shapes_wanted
        (self.dest / 'totk.ini').write_text('hud_width = 16:9\n')
        sizes, style = step.wanted(self.ctx)
        self.assertEqual(step.key(self.ctx), steps.fingerprint('shapes-2', 'p', '', style or 'nintendo', *sizes))

    def test_capped_pc_prompts_reuse_bindings(self):
        screens.displays = lambda: [(3840, 1080)]
        (self.dest / 'totk.ini').write_text('prompts = pc\nhud_width = 16:9\nbind_attack = key:f\n')
        (self.dest / 'romfs-patches-pc').mkdir()
        (self.dest / 'romfs-patches-pc' / 'manifest.tsv').write_text('#\n')
        record = steps.Shapes().run(self.ctx)
        self.assertEqual(record['folders'], ['romfs-patches-3840x1080', 'romfs-patches-pc-3840x1080',
                                             'romfs-patches-3840x1080-hud16x9',
                                             'romfs-patches-pc-3840x1080-hud16x9'])
        self.assertEqual(self.calls[-1][-6:], ['--hud', '16:9', '--reuse', str(self.dest / 'romfs-patches-pc'),
                                               '--binds', str(self.dest / 'totk.ini')])
        self.assertNotIn('--binds', self.calls[-2])

    def test_hud_caps_ignore_equal_narrow_and_invalid_choices(self):
        # Common '21:9' modes are wider than exact 21/9: a manually selected cap is meaningful.
        self.assertEqual(steps.shape_hud('2560x1080', '21:9'), '21:9')
        self.assertEqual(steps.shape_hud('3440x1440', '21:9'), '21:9')
        self.assertIsNone(steps.shape_hud('2520x1080', '21:9'))
        self.assertIsNone(steps.shape_hud('1280x800', '16:9'))
        self.assertIsNone(steps.shape_hud('3840x1080', 'full'))
        self.assertEqual(steps.shape_hud('3440x1440', '16:9'), '16:9')
        (self.dest / 'totk.ini').write_text('hud_width = invalid\n')
        self.assertEqual(steps.hud_width(self.dest), 'full')

    def test_failed_capped_prompts_are_retried(self):
        screens.displays = lambda: [(3840, 1080)]
        (self.dest / 'totk.ini').write_text('prompts = pc\nhud_width = 16:9\n')
        (self.dest / 'romfs-patches-pc').mkdir()
        (self.dest / 'romfs-patches-pc/manifest.tsv').write_text('#\n')
        successful = steps.run_tool

        def fail_cap(ctx, step, script, args, **kwargs):
            if '--prompts' in args and '--hud' in args:
                return 7, self.dest / 'failed.log'
            return successful(ctx, step, script, args, **kwargs)

        steps.run_tool = fail_cap
        step = steps.Shapes()
        record = step.run(self.ctx)
        self.assertTrue(record['failed'])
        self.assertFalse(step.current(self.ctx, record))
        steps.run_tool = successful
        record = step.run(self.ctx)
        self.assertFalse(record['failed'])
        self.assertTrue(step.current(self.ctx, record))
        self.assertIn('romfs-patches-pc-3840x1080-hud16x9', record['folders'])

    def test_pc_prompts_writes_only_the_16_9_folder(self):
        (self.dest / 'totk.ini').write_text('[input]\nbind_attack = key:f\n')
        self.assertEqual(steps.PcPrompts().run(self.ctx), {})
        self.assertEqual(sorted(p.name for p in self.dest.iterdir() if p.is_dir()),
                         ['romfs-patches-live', 'romfs-patches-pc'])
        self.assertEqual(len(self.calls), 2)
        self.assertEqual(self.calls[0][-2:], ['--binds', str(self.dest / 'totk.ini')])
        self.assertEqual(self.calls[1][-2:], ['--prompts', 'live'])

    def test_pc_prompts_pass_prefixed_and_bom_bindings_and_track_changes(self):
        self.ctx.keys['extract'] = 'e'
        path = self.dest / 'totk.ini'
        step = steps.PcPrompts()
        path.write_text('\ufeffTOTK_BIND_A = "key:f"\n', encoding='utf-8')
        before = step.key(self.ctx)
        self.assertEqual(steps.pc_binds(self.dest), ['--binds', path])
        path.write_text('\ufeffTOTK_BIND_A = "key:g"\n', encoding='utf-8')
        self.assertNotEqual(step.key(self.ctx), before)
        self.assertEqual(step.run(self.ctx), {})
        self.assertEqual(self.calls[0][-2:], ['--binds', str(path)])


class FontsTest(unittest.TestCase):
    """The fonts step: keyed by language and firmware, a no-op without firmware, writes dest/shared-fonts."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.dest, temp, self.firmware = base / 'dest', base / 'temp', base / 'firmware'
        temp.mkdir()
        self.firmware.mkdir()
        (self.firmware / 'a.nca').write_bytes(b'nca')
        self.keys = base / 'prod.keys'
        self.keys.write_text('header_key = 00\n')
        self.ctx = SimpleNamespace(dest=self.dest, temp=temp, lang='zh-Hans', state={},
                                   layout=SimpleNamespace(tools=ROOT / 'tools', root=ROOT),
                                   reporter=Reporter(out=io.StringIO()),
                                   options=SimpleNamespace(lang='zh-Hans', firmware=self.firmware, keys=str(self.keys)))
        self.saved_run_tool = steps.run_tool

    def tearDown(self):
        steps.run_tool = self.saved_run_tool
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def fake_tool(self, files=None, code=0, data=b'bfttf'):
        """Stand-in for extract_shared_fonts.py: writes the requested files where --output points."""
        def run(ctx, step, script, args):
            out = Path(args[args.index('--output') + 1])
            out.mkdir(parents=True)
            for name in steps.SHARED_FONT_FILES if files is None else files:
                (out / name).write_bytes(data)
            (out / 'manifest.json').write_text('{}')
            log = ctx.temp / 'fonts.log'
            log.write_text('error line\n')
            return code, log
        steps.run_tool = run

    def test_all_steps_order(self):
        self.assertEqual([s.id for s in steps.all_steps()],
                         ['check', 'kit', 'fonts', 'extract', 'lift', 'compile', 'prepare', 'pc_prompts', 'shapes', 'dlss',
                          'fsr', 'renhdrum', 'cleanup'])

    def test_extracts_into_the_install_folder(self):
        self.fake_tool()
        self.assertEqual(steps.Fonts().run(self.ctx), {'files': 6})
        self.assertTrue(steps.shared_fonts_ready(self.dest))
        self.assertEqual(sorted(p.name for p in (self.dest / 'shared-fonts').iterdir()),
                         sorted((*steps.SHARED_FONT_FILES, 'manifest.json')))

    def test_noop_without_firmware(self):
        self.ctx.options.firmware = None
        self.fake_tool()
        self.assertEqual(steps.Fonts().run(self.ctx), {})
        self.assertFalse((self.dest / 'shared-fonts').exists())

    def test_automatic_extracts_supplied_firmware_fonts(self):
        self.ctx.lang = self.ctx.options.lang = 'auto'
        self.fake_tool()
        step = steps.Fonts()
        self.assertFalse(step.current(self.ctx, {}))
        self.assertEqual(step.run(self.ctx), {'files': 6})
        self.assertTrue(step.current(self.ctx, {}))
        self.assertTrue(step.verify(self.ctx, {}))
        (self.dest / steps.SHARED_FONTS / steps.SHARED_FONT_FILES[3]).unlink()
        self.assertFalse(step.verify(self.ctx, {}))

    def test_automatic_without_firmware_preserves_existing_fonts(self):
        original = self.old_fonts()
        self.ctx.lang = self.ctx.options.lang = 'auto'
        self.ctx.options.firmware = None
        self.assertEqual(steps.Fonts().run(self.ctx), {})
        self.assertEqual(self.font_snapshot(), original)

    def test_noop_for_other_languages(self):
        self.ctx.lang, self.ctx.options.lang = 'en-US', 'en-US'
        self.fake_tool()
        self.assertEqual(steps.Fonts().run(self.ctx), {})
        self.assertFalse((self.dest / 'shared-fonts').exists())

    def test_failed_extraction_keeps_the_old_folder(self):
        self.fake_tool()
        steps.Fonts().run(self.ctx)
        self.fake_tool(code=1)
        with self.assertRaises(steps.InstallError) as e:
            steps.Fonts().run(self.ctx)
        self.assertEqual(e.exception.id, 'fonts.failed')
        self.assertTrue(steps.shared_fonts_ready(self.dest))

    def font_snapshot(self, folder=None):
        folder = folder or self.dest / steps.SHARED_FONTS
        return {p.name: p.read_bytes() for p in folder.iterdir() if p.is_file()}

    def old_fonts(self):
        self.fake_tool(data=b'old-font')
        steps.Fonts().run(self.ctx)
        snapshot = self.font_snapshot()
        self.fake_tool(data=b'new-font')
        return snapshot

    def publication_failure(self, error=PermissionError, rollback=False):
        target = self.dest / steps.SHARED_FONTS
        old = target.with_name(steps.SHARED_FONTS + '.old')
        original_replace, original_move = steps.os.replace, steps.shutil.move
        def replace(src, dst):
            if Path(dst) == target and (rollback or Path(src) != old):
                raise error('fixture publication failure')
            return original_replace(src, dst)
        def move(src, dst, *args, **kwargs):
            if Path(dst) == target:
                raise error('fixture publication failure')
            return original_move(src, dst, *args, **kwargs)
        return mock.patch.object(steps.os, 'replace', side_effect=replace), \
            mock.patch.object(steps.shutil, 'move', side_effect=move)

    def test_failed_publication_keeps_every_old_file(self):
        old = self.old_fonts()
        rename, move = self.publication_failure()
        with rename, move:
            with self.assertRaises(steps.InstallError) as error:
                steps.Fonts().run(self.ctx)
        self.assertEqual(error.exception.id, 'fonts.copy_failed')
        self.assertTrue(steps.shared_fonts_ready(self.dest))
        self.assertEqual(self.font_snapshot(), old)
        self.assertEqual(steps.Fonts().run(self.ctx), {'files': 6})
        self.assertEqual((self.dest / steps.SHARED_FONTS / steps.SHARED_FONT_FILES[0]).read_bytes(), b'new-font')

    def test_cancelled_publication_restores_every_old_file(self):
        old = self.old_fonts()
        rename, move = self.publication_failure(KeyboardInterrupt)
        with rename, move:
            with self.assertRaises(KeyboardInterrupt):
                steps.Fonts().run(self.ctx)
        self.assertEqual(self.font_snapshot(), old)

    def test_failed_staging_keeps_every_old_file(self):
        old = self.old_fonts()
        with mock.patch.object(steps.shutil, 'copytree', side_effect=OSError('fixture disk full')):
            with self.assertRaises(steps.InstallError) as error:
                steps.Fonts().run(self.ctx)
        self.assertEqual(error.exception.id, 'fonts.copy_failed')
        self.assertEqual(self.font_snapshot(), old)

    def test_failed_backup_rename_keeps_every_old_file(self):
        old = self.old_fonts()
        target = self.dest / steps.SHARED_FONTS
        original = steps.os.replace
        def replace(src, dst):
            if Path(src) == target:
                raise PermissionError('fixture backup rename failure')
            return original(src, dst)
        with mock.patch.object(steps.os, 'replace', side_effect=replace):
            with self.assertRaises(steps.InstallError):
                steps.Fonts().run(self.ctx)
        self.assertEqual(self.font_snapshot(), old)

    def test_failed_rollback_retains_recoverable_backup_without_firmware(self):
        old = self.old_fonts()
        rename, move = self.publication_failure(rollback=True)
        with rename, move:
            with self.assertRaises(steps.InstallError):
                steps.Fonts().run(self.ctx)
        backup = self.dest / (steps.SHARED_FONTS + '.old')
        self.assertEqual(self.font_snapshot(backup), old)
        self.ctx.options.firmware = None
        self.assertFalse(steps.Fonts().current(self.ctx, {'files': 6}))
        self.assertEqual(steps.Fonts().run(self.ctx), {})
        self.assertEqual(self.font_snapshot(), old)
        self.assertFalse(backup.exists())

    def test_interrupted_rename_is_recovered_for_other_languages(self):
        old = self.old_fonts()
        target = self.dest / steps.SHARED_FONTS
        target.rename(target.with_name(steps.SHARED_FONTS + '.old'))
        self.ctx.lang = self.ctx.options.lang = 'en-US'
        self.ctx.options.firmware = None
        self.assertFalse(steps.Fonts().current(self.ctx, {'files': 6}))
        self.assertEqual(steps.Fonts().run(self.ctx), {})
        self.assertEqual(self.font_snapshot(), old)

    def test_old_cleanup_failure_keeps_the_new_complete_set(self):
        self.old_fonts()
        original = steps.remove
        backup = self.dest / (steps.SHARED_FONTS + '.old')
        def remove(path):
            if path == backup and path.exists():
                raise PermissionError('fixture cleanup failure')
            original(path)
        with mock.patch.object(steps, 'remove', side_effect=remove):
            self.assertEqual(steps.Fonts().run(self.ctx), {'files': 6})
        self.assertTrue(steps.shared_fonts_ready(self.dest))
        self.assertEqual((self.dest / steps.SHARED_FONTS / steps.SHARED_FONT_FILES[0]).read_bytes(), b'new-font')
        self.assertTrue(steps.Fonts().current(self.ctx, {'files': 6}))

    def test_incomplete_output_is_an_error(self):
        self.fake_tool(files=steps.SHARED_FONT_FILES[:1])
        with self.assertRaises(steps.InstallError) as e:
            steps.Fonts().run(self.ctx)
        self.assertEqual(e.exception.id, 'fonts.incomplete')

    def test_current_tracks_language_and_output(self):
        fonts = steps.Fonts()
        self.assertFalse(fonts.current(self.ctx, {}))
        self.fake_tool()
        fonts.run(self.ctx)
        self.assertTrue(fonts.current(self.ctx, {}))
        self.ctx.options.lang = 'en-US'
        self.assertTrue(fonts.current(self.ctx, {}))
        self.ctx.options.lang = 'zh-Hans'
        (self.dest / 'shared-fonts' / '0-standard.bfttf').unlink()
        self.assertFalse(fonts.current(self.ctx, {}))

    def test_key_changes_with_language_and_firmware(self):
        fonts = steps.Fonts()
        zh = fonts.key(self.ctx)
        self.ctx.options.lang = 'en-US'
        self.assertNotEqual(zh, fonts.key(self.ctx))
        self.ctx.options.lang = 'zh-Hans'
        (self.firmware / 'b.nca').write_bytes(b'other')
        self.assertNotEqual(zh, fonts.key(self.ctx))

    def test_registered_child_is_used(self):
        nested = self.firmware / 'registered'
        nested.mkdir()
        (nested / 'c.nca').write_bytes(b'nca')
        self.assertEqual(steps.firmware_dir(self.firmware), nested)


class EventsTest(unittest.TestCase):
    def test_locked_temporary_file_keeps_original_error(self):
        with tempfile.TemporaryDirectory() as d:
            src = Path(d) / 'source'
            src.write_text('fixture')
            with mock.patch('os.replace', side_effect=OSError('replace failed')), \
                    mock.patch.object(Path, 'unlink', side_effect=PermissionError('locked')), \
                    self.assertRaisesRegex(OSError, 'replace failed'):
                steps.replace_file(src, Path(d) / 'target')

    def test_replace_failure_preserves_existing_files(self):
        with tempfile.TemporaryDirectory() as d:
            src, dst, other = (Path(d) / name for name in ('source', 'target', 'target.tmp'))
            for p in (src, dst, other):
                p.write_text(p.name)
            for op in ('shutil.copy2', 'os.replace'):
                with mock.patch(op, side_effect=OSError('fixture')), self.assertRaises(OSError):
                    steps.replace_file(src, dst)
                self.assertEqual(set(Path(d).iterdir()), {src, dst, other})
                self.assertEqual(dst.read_text(), dst.name)
                self.assertEqual(other.read_text(), other.name)

    def test_lines_are_json_and_the_log_is_english(self):
        with tempfile.TemporaryDirectory() as d:
            out = io.StringIO()
            rep = Reporter(out=out, log_path=Path(d) / 'x.log')
            rep.step('check', 'started')
            rep.progress('extract', 'copy', 0, 10, 'bytes')
            rep.progress('extract', 'copy', 5, 10, 'bytes')    # throttled
            rep.progress('extract', 'copy', 10, 10, 'bytes')   # last one always goes out
            rep.error('check.disk_space', {'path': 'D:\\x', 'need_gb': 40, 'free_gb': 3}, step='check')
            rep.close()
            events = [json.loads(line) for line in out.getvalue().splitlines()]
            self.assertEqual([e['type'] for e in events], ['step', 'progress', 'progress', 'error'])
            self.assertEqual([e.get('done') for e in events[1:3]], [0, 10])
            self.assertTrue(all('t' in e for e in events))
            log = (Path(d) / 'x.log').read_text(encoding='utf-8')
            self.assertIn('40 GB needed, 3 GB free', log)
            self.assertIn('[check.disk_space]', log)

    def test_catalog_has_every_id_the_code_uses(self):
        catalog = json.loads((ROOT / 'installer' / 'text' / 'en.json').read_text(encoding='utf-8'))
        used = set()
        for path in (ROOT / 'installer').glob('*.py'):
            text = path.read_text(encoding='utf-8')
            used |= set(re.findall(r"InstallError\('([a-z_.]+)'", text))
            used |= set(re.findall(r"warning\('([a-z_.]+)'", text))
            used |= {f'phase.{s}.{p}' for s, p in re.findall(r"progress\('(\w+)', '(\w+)'[,)]", text)}
        self.assertEqual(sorted(i for i in used if i not in catalog), [])


@unittest.skipUnless(steps.os.name == 'nt', 'DLSS is Windows-only')
class DlssTest(unittest.TestCase):
    """The DLSS step: off without --dlss, needs an RTX GPU, keeps a player's library, verifies the download."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.dest, temp = base / 'dest', base / 'temp'
        self.dest.mkdir()
        temp.mkdir()
        self.src = base / 'nvngx_dlss.dll'
        self.src.write_bytes(b'dlss' * 1000)
        self.saved = steps.DLSS_URL, steps.DLSS_SIZE, steps.DLSS_SHA256
        steps.DLSS_URL = self.src.as_uri()   # urllib reads file: URLs as it reads https: ones
        steps.DLSS_SIZE, steps.DLSS_SHA256 = 4000, steps.file_sha256(self.src)
        rtx = {'devices': [{'name': 'NVIDIA GeForce RTX 4080 SUPER', 'api': [1, 4, 0], 'type': 2}]}
        self.ctx = SimpleNamespace(dest=self.dest, temp=temp, host=rtx, reporter=Reporter(out=io.StringIO()),
                                   options=SimpleNamespace(dlss=True))

    def tearDown(self):
        steps.DLSS_URL, steps.DLSS_SIZE, steps.DLSS_SHA256 = self.saved
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def warnings(self):
        return [json.loads(line)['id'] for line in self.ctx.reporter.out.getvalue().splitlines()
                if json.loads(line)['type'] == 'warning']

    def test_off_without_the_option(self):
        self.ctx.options.dlss = False
        self.assertEqual(steps.Dlss().run(self.ctx), {})
        self.assertFalse((self.dest / 'nvngx_dlss.dll').exists())
        self.assertNotEqual(steps.Dlss().key(self.ctx), steps.Dlss().key(SimpleNamespace(options=SimpleNamespace(dlss=True))))

    def test_downloads_and_checks_the_library(self):
        rec = steps.Dlss().run(self.ctx)
        self.assertEqual(rec, {'installed': steps.DLSS_VERSION})
        self.assertEqual((self.dest / 'nvngx_dlss.dll').read_bytes(), self.src.read_bytes())
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertTrue(steps.Dlss().current(self.ctx, rec))
        (self.dest / 'nvngx_dlss.dll').unlink()
        self.assertFalse(steps.Dlss().current(self.ctx, rec))

    def test_a_wrong_file_is_not_installed_and_tried_again(self):
        steps.DLSS_SHA256 = '0' * 64
        rec = steps.Dlss().run(self.ctx)
        self.assertEqual(rec, {'failed': True})
        self.assertFalse((self.dest / 'nvngx_dlss.dll').exists())
        self.assertEqual(self.warnings(), ['warn.dlss_download_failed'])
        self.assertFalse(steps.Dlss().current(self.ctx, rec))

    def test_a_cut_connection_warns(self):
        class Cut(io.BytesIO):   # a response whose connection drops mid-file
            def read(self, n=-1):
                raise http.client.IncompleteRead(b'dl', 3998)

        with mock.patch.object(steps.urllib.request, 'urlopen', return_value=Cut()):
            self.assertEqual(steps.Dlss().run(self.ctx), {'failed': True})
        self.assertFalse((self.dest / 'nvngx_dlss.dll').exists())
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertEqual(self.warnings(), ['warn.dlss_download_failed'])

    def test_keeps_the_players_library(self):
        (self.dest / 'nvngx_dlss.dll').write_bytes(b'newer')
        self.assertEqual(steps.Dlss().run(self.ctx), {'kept': True})
        self.assertEqual((self.dest / 'nvngx_dlss.dll').read_bytes(), b'newer')
        self.assertEqual(self.warnings(), ['warn.dlss_kept'])

    def plan_record(self, record, host):
        state = {'format': 1, 'release': 'same', 'inputs': {}, 'steps': {
            'dlss': {'key': steps.Dlss().key(self.ctx), 'release': 'same', **record}}}
        ctx = runner.Context(SimpleNamespace(release='same'), self.dest, self.ctx.temp,
                             self.ctx.reporter, self.ctx.options, state=state)
        ctx.steps = [steps.Check(), steps.Dlss()]
        # Exercise Check.key's early host probe before Dlss.current participates in planning.
        with mock.patch.object(steps.Check, 'check_host', side_effect=lambda c: setattr(c, 'host', host)):
            ctx.plan()
        return ctx

    def test_no_rtx_record_retried_after_gpu_change(self):
        rtx = self.ctx.host
        amd = {'devices': [{'name': 'AMD Radeon RX 7800 XT'}]}
        self.ctx.host = amd
        record = steps.Dlss().run(self.ctx)
        self.assertEqual(record, {'skipped': 'no_rtx'})
        self.assertFalse(self.plan_record(record, amd).runs['dlss'])
        ctx = self.plan_record(record, rtx)
        self.assertTrue(ctx.runs['dlss'])
        self.assertEqual(steps.Dlss().run(ctx), {'installed': steps.DLSS_VERSION})
        self.assertEqual((self.dest / steps.DLSS_DLL).read_bytes(), self.src.read_bytes())

    def test_non_windows_record_retried_on_windows(self):
        ctx = self.plan_record({'skipped': 'not_windows'}, self.ctx.host)
        self.assertTrue(ctx.runs['dlss'])
        self.assertEqual(steps.Dlss().run(ctx), {'installed': steps.DLSS_VERSION})

    def test_removed_custom_library_is_downloaded_on_resume(self):
        target = self.dest / steps.DLSS_DLL
        target.write_bytes(b'custom')
        record = steps.Dlss().run(self.ctx)
        self.assertEqual(record, {'kept': True})
        self.assertFalse(self.plan_record(record, self.ctx.host).runs['dlss'])
        target.unlink()
        ctx = self.plan_record(record, self.ctx.host)
        self.assertTrue(ctx.runs['dlss'])
        self.assertEqual(steps.Dlss().run(ctx), {'installed': steps.DLSS_VERSION})
        self.assertEqual(target.read_bytes(), self.src.read_bytes())

    def test_disabled_step_stays_current_without_a_library(self):
        self.ctx.options.dlss = False
        ctx = self.plan_record({}, self.ctx.host)
        self.assertFalse(ctx.runs['dlss'])

    def test_skipped_without_an_rtx_gpu(self):
        self.ctx.host = {'devices': [{'name': 'AMD Radeon RX 7800 XT', 'api': [1, 3, 0], 'type': 2}]}
        self.assertEqual(steps.Dlss().run(self.ctx), {'skipped': 'no_rtx'})
        self.assertEqual(self.warnings(), [])


class HostProbeTest(unittest.TestCase):
    """Check.probe_host: the host check's crashes and refusals (issues #875, #1345)."""
    GOOD = '{"x86_64_v2": true, "x86_64_v3": true, "loader": true, "instance": 0, "devices": [' \
           '{"name": "Intel(R) UHD Graphics", "api": [1, 3, 215], "type": 1}]}\n'
    CRASHED_IN_VULKAN = '{"x86_64_v2": true, "x86_64_v3": true, "loader": true, '
    ACCESS_VIOLATION = 0xC0000005
    LAYERS = [('VK_LAYER_VALVE_steam_overlay_64', Path('C:/Steam/SteamOverlayVulkanLayer64.json')),
              ('VK_LAYER_BAD_overlay', Path('C:/Bad/BadOverlay64.json'))]

    def setUp(self):
        self.ctx = SimpleNamespace(reporter=Reporter(out=io.StringIO()))
        self.calls = []

    def tearDown(self):
        self.ctx.reporter.close()

    def probe(self, *results, layers=()):
        """Runs probe_host with subprocess.run answering each call with the next of results (an exception is raised,
        a callable gets the run's VK_LOADER_LAYERS_DISABLE)."""
        answers = iter(results)

        def run(command, **kwargs):
            env = kwargs.get('env')
            self.calls.append(env)
            r = next(answers)
            if callable(r):
                r = r((env or {}).get('VK_LOADER_LAYERS_DISABLE'))
            if isinstance(r, BaseException):
                raise r
            return subprocess.CompletedProcess(command, r[0], r[1], '')

        with mock.patch.object(steps.subprocess, 'run', run), \
                mock.patch.object(steps, 'implicit_vulkan_layers', lambda: list(layers)):
            return steps.Check().probe_host(self.ctx, Path('hostcheck.exe'))

    def bad_layer(self, disabled):
        """The probe on a PC whose VK_LAYER_BAD_overlay is broken, with the layers in disabled turned off."""
        if disabled in ('~implicit~', 'VK_LAYER_BAD_overlay'):
            return 0, self.GOOD
        return self.ACCESS_VIOLATION, self.CRASHED_IN_VULKAN

    def only_all_off(self, disabled):
        """The probe on a PC whose broken layer is not in the list (a driver's, under its adapter key)."""
        if disabled == '~implicit~':
            return 0, self.GOOD
        return self.ACCESS_VIOLATION, self.CRASHED_IN_VULKAN

    def events(self, kind):
        return [e for e in map(json.loads, self.ctx.reporter.out.getvalue().splitlines()) if e['type'] == kind]

    def test_a_good_probe_runs_once(self):
        host = self.probe((0, self.GOOD))
        self.assertEqual(host['devices'][0]['api'], [1, 3, 215])
        self.assertEqual(self.calls, [None])
        self.assertEqual(self.events('warning'), [])

    def test_a_crashing_layer_is_named_and_stops_the_install(self):
        # totk.exe --prepare-shaders and the game load the same layer, so going on would fail after lift and compile
        with self.assertRaises(steps.InstallError) as e:
            self.probe(*[self.bad_layer] * 4, layers=self.LAYERS)
        self.assertEqual(e.exception.id, 'check.vulkan_layer_crash')
        self.assertEqual(e.exception.params['disable'], 'VK_LAYER_BAD_overlay')
        self.assertIn('VK_LAYER_BAD_overlay (', e.exception.params['layers'])
        self.assertNotIn('steam', e.exception.params['layers'])
        self.assertEqual([c and c['VK_LOADER_LAYERS_DISABLE'] for c in self.calls],
                         [None, '~implicit~', 'VK_LAYER_VALVE_steam_overlay_64', 'VK_LAYER_BAD_overlay'])
        if os.name == 'nt':
            self.assertEqual(e.exception.params['code'], '0xC0000005')

    def test_a_crashing_layer_that_cannot_be_singled_out_lists_the_installed_ones(self):
        with self.assertRaises(steps.InstallError) as e:
            self.probe(*[self.only_all_off] * 4, layers=self.LAYERS)
        self.assertEqual(e.exception.id, 'check.vulkan_layers_crash')
        self.assertIn('VK_LAYER_VALVE_steam_overlay_64', e.exception.params['layers'])
        self.assertIn('VK_LAYER_BAD_overlay', e.exception.params['layers'])
        with self.assertRaises(steps.InstallError) as e:
            self.probe(self.only_all_off, self.only_all_off)
        self.assertEqual((e.exception.id, e.exception.params['layers']), ('check.vulkan_layers_crash', '?'))

    def test_a_driver_that_crashes_without_the_layers_too_stops_the_install(self):
        with self.assertRaises(steps.InstallError) as e:
            self.probe((self.ACCESS_VIOLATION, self.CRASHED_IN_VULKAN), (self.ACCESS_VIOLATION, self.CRASHED_IN_VULKAN),
                       layers=self.LAYERS)
        self.assertEqual(e.exception.id, 'check.vulkan_crash')
        self.assertEqual(len(self.calls), 2)

    def test_a_crash_before_vulkan_is_not_run_again(self):
        with self.assertRaises(steps.InstallError) as e:
            self.probe((self.ACCESS_VIOLATION, ''))
        self.assertEqual(e.exception.id, 'check.host_probe_failed')
        self.assertEqual(len(self.calls), 1)
        if os.name == 'nt':
            self.assertEqual(e.exception.params['code'], '0xC0000005')

    @unittest.skipUnless(os.name == 'nt', 'winerror is set on Windows only')
    def test_a_probe_blocked_by_smart_app_control_names_the_policy(self):
        for code in (4551, 4559, 1260, 225):
            with self.subTest(code=code):
                blocked = OSError(None, 'An Application Control policy has blocked this file', None, code)
                with self.assertRaises(steps.InstallError) as e:
                    self.probe(blocked)
                self.assertEqual(e.exception.id, 'check.host_blocked')
                self.assertIn('Application Control', e.exception.params['detail'])
                self.assertTrue(e.exception.params['path'].endswith('hostcheck.exe'))

    def test_another_start_failure_is_reported_not_raised(self):
        with self.assertRaises(steps.InstallError) as e:
            self.probe(OSError(2, 'The system cannot find the file specified'))
        self.assertEqual(e.exception.id, 'check.host_probe_failed')
        self.assertIn('cannot find', e.exception.params['code'])

    def test_a_failed_host_check_runs_once_per_install(self):
        # key() probes first and run() reports: the crashing probe and its retries must not run twice
        check, ctx = steps.Check(), SimpleNamespace()
        failure = steps.InstallError('check.vulkan_crash', code='1')
        with mock.patch.object(steps.Check, 'check_host', side_effect=failure) as probe:
            check.key(ctx)
            with self.assertRaises(steps.InstallError) as e:
                check.host(ctx)
        self.assertEqual(e.exception.id, 'check.vulkan_crash')
        self.assertEqual(probe.call_count, 1)

    def test_layer_names_come_from_the_manifests_the_loader_reads(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / 'one.json').write_text(json.dumps({'file_format_version': '1.1.2', 'layer': {
                'name': 'VK_LAYER_TEST_one', 'library_path': 'one.dll'}}), encoding='utf-8-sig')
            (folder / 'two.json').write_text(json.dumps({'file_format_version': '1.0.1', 'layers': [
                {'name': 'VK_LAYER_TEST_a'}, {'name': 'VK_LAYER_TEST_b'}]}), encoding='utf-8')
            (folder / 'broken.json').write_text('{', encoding='utf-8')
            with mock.patch.dict(os.environ, {'VK_ADD_IMPLICIT_LAYER_PATH': tmp}):
                mine = [(n, p.name) for n, p in steps.implicit_vulkan_layers() if p.parent == folder]
        self.assertEqual(mine, [('VK_LAYER_TEST_one', 'one.json'), ('VK_LAYER_TEST_a', 'two.json'),
                                ('VK_LAYER_TEST_b', 'two.json')])

    def test_messages_in_every_language(self):
        need = {'check.host_blocked': ('{path}', '{detail}'), 'check.vulkan_crash': ('{code}',),
                'check.vulkan_layer_crash': ('{code}', '{layers}', '{disable}', 'VK_LOADER_LAYERS_DISABLE'),
                'check.vulkan_layers_crash': ('{code}', '{layers}', 'VK_LOADER_LAYERS_DISABLE', '~implicit~')}
        for path in sorted((ROOT / 'installer' / 'text').glob('*.json')):
            text = json.loads(path.read_text(encoding='utf-8'))
            self.assertNotIn('warn.vulkan_layer_crash', text, path.name)
            for key, parts in need.items():
                for part in parts:
                    self.assertIn(part, text[key], f'{path.name} {key}')


class RenHDrumTest(unittest.TestCase):
    """The RenHDrum step: off without --renhdrum, pinned SHA-256 download, keeps player's library, fails cleanly."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.dest, temp, src = base / 'dest', base / 'temp', base / 'src'
        for d in (self.dest, temp, src):
            d.mkdir()
        self.remote_name = 'renhdrum.dll' if steps.os.name == 'nt' else 'librenhdrum-linux-x64.so'
        self.local_name = 'renhdrum.dll' if steps.os.name == 'nt' else 'librenhdrum-linux-x64.so'
        (src / self.remote_name).write_bytes(b'R' * 1024)
        self.sha = steps.file_sha256(src / self.remote_name)
        self.src = src
        self.saved = steps.RENHDRUM_BASE, steps.RENHDRUM_WIN, steps.RENHDRUM_LINUX_X64
        steps.RENHDRUM_BASE = src.as_uri() + '/'
        asset = (self.remote_name, self.local_name, 1024, self.sha)
        steps.RENHDRUM_WIN = asset
        steps.RENHDRUM_LINUX_X64 = asset
        self.ctx = SimpleNamespace(dest=self.dest, temp=temp, host={}, reporter=Reporter(out=io.StringIO()),
                                   options=SimpleNamespace(renhdrum=True))

    def tearDown(self):
        steps.RENHDRUM_BASE, steps.RENHDRUM_WIN, steps.RENHDRUM_LINUX_X64 = self.saved
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def warnings(self):
        return [json.loads(line)['id'] for line in self.ctx.reporter.out.getvalue().splitlines()
                if json.loads(line)['type'] == 'warning']

    def test_off_without_the_option(self):
        self.ctx.options.renhdrum = False
        self.assertEqual(steps.RenHDrum().run(self.ctx), {})
        self.assertFalse((self.dest / self.local_name).exists())
        self.assertNotEqual(steps.RenHDrum().key(self.ctx),
                            steps.RenHDrum().key(SimpleNamespace(options=SimpleNamespace(renhdrum=True))))

    def test_downloads_and_verifies_pinned_library(self):
        rec = steps.RenHDrum().run(self.ctx)
        self.assertEqual(rec, {'installed': steps.RENHDRUM_VERSION})
        self.assertEqual((self.dest / self.local_name).read_bytes(), (self.src / self.remote_name).read_bytes())
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertTrue(steps.RenHDrum().current(self.ctx, rec))
        (self.dest / self.local_name).unlink()
        self.assertFalse(steps.RenHDrum().current(self.ctx, rec))

    def test_wrong_hash_fails_cleanly_without_installing(self):
        bad = (self.remote_name, self.local_name, 1024, '0' * 64)
        steps.RENHDRUM_WIN = steps.RENHDRUM_LINUX_X64 = bad
        rec = steps.RenHDrum().run(self.ctx)
        self.assertEqual(rec, {'failed': True})
        self.assertFalse((self.dest / self.local_name).exists())
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertEqual(self.warnings(), ['warn.renhdrum_download_failed'])
        self.assertFalse(steps.RenHDrum().current(self.ctx, rec))

    def test_keeps_existing_player_library(self):
        (self.dest / self.local_name).write_bytes(b'custom-renhdrum')
        rec = steps.RenHDrum().run(self.ctx)
        self.assertEqual(rec, {'kept': True})
        self.assertEqual((self.dest / self.local_name).read_bytes(), b'custom-renhdrum')
        self.assertEqual(self.warnings(), ['warn.renhdrum_kept'])
        self.assertTrue(steps.RenHDrum().current(self.ctx, rec))


@unittest.skipUnless(steps.os.name == 'nt', 'FSR is Windows-only')
class FsrTest(unittest.TestCase):
    """The FSR step: off without --fsr, Windows-only, keeps a player's libraries, installs both files or none."""

    NAMES = ('amd_fidelityfx_loader_vk.dll', 'amd_fidelityfx_upscaler_vk.dll')

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        base = Path(self.tmp.name)
        self.dest, temp, src = base / 'dest', base / 'temp', base / 'src'
        for d in (self.dest, temp, src):
            d.mkdir()
        files = []
        for i, name in enumerate(self.NAMES):
            (src / name).write_bytes(bytes([65 + i]) * (1000 + i))
            files.append((name, 1000 + i, steps.file_sha256(src / name)))
        self.src = src
        self.saved = steps.FSR_BASE, steps.FSR_FILES
        steps.FSR_BASE = src.as_uri() + '/'   # urllib reads file: URLs as it reads https: ones
        steps.FSR_FILES = tuple(files)
        amd = {'devices': [{'name': 'AMD Radeon RX 9070 XT', 'api': [1, 4, 0], 'type': 2}]}
        self.ctx = SimpleNamespace(dest=self.dest, temp=temp, host=amd, reporter=Reporter(out=io.StringIO()),
                                   options=SimpleNamespace(fsr=True))

    def tearDown(self):
        steps.FSR_BASE, steps.FSR_FILES = self.saved
        self.ctx.reporter.close()
        self.tmp.cleanup()

    def warnings(self):
        return [json.loads(line)['id'] for line in self.ctx.reporter.out.getvalue().splitlines()
                if json.loads(line)['type'] == 'warning']

    def test_off_without_the_option(self):
        self.ctx.options.fsr = False
        self.assertEqual(steps.Fsr().run(self.ctx), {})
        self.assertFalse(any((self.dest / n).exists() for n in self.NAMES))
        self.assertNotEqual(steps.Fsr().key(self.ctx), steps.Fsr().key(SimpleNamespace(options=SimpleNamespace(fsr=True))))

    def test_downloads_and_checks_both_libraries(self):
        rec = steps.Fsr().run(self.ctx)
        self.assertEqual(rec, {'installed': steps.FSR_VERSION})
        for n in self.NAMES:
            self.assertEqual((self.dest / n).read_bytes(), (self.src / n).read_bytes())
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertTrue(steps.Fsr().current(self.ctx, rec))
        (self.dest / self.NAMES[1]).unlink()
        self.assertFalse(steps.Fsr().current(self.ctx, rec))

    def test_a_wrong_file_installs_neither(self):
        name, size, _ = steps.FSR_FILES[1]
        steps.FSR_FILES = (steps.FSR_FILES[0], (name, size, '0' * 64))
        rec = steps.Fsr().run(self.ctx)
        self.assertEqual(rec, {'failed': True})
        self.assertFalse(any((self.dest / n).exists() for n in self.NAMES))
        self.assertFalse(list(self.ctx.temp.iterdir()))
        self.assertEqual(self.warnings(), ['warn.fsr_download_failed'])
        self.assertFalse(steps.Fsr().current(self.ctx, rec))

    def test_keeps_the_players_libraries(self):
        (self.dest / self.NAMES[1]).write_bytes(b'newer')
        self.assertEqual(steps.Fsr().run(self.ctx), {'kept': True})
        self.assertEqual((self.dest / self.NAMES[1]).read_bytes(), b'newer')
        self.assertFalse((self.dest / self.NAMES[0]).exists())
        self.assertEqual(self.warnings(), ['warn.fsr_kept'])

    def test_publication_failure_removes_new_files_and_retry_installs(self):
        original = steps.replace_file
        for fail_at in (1, 2):
            with self.subTest(fail_at=fail_at):
                calls = []
                def publish(src, dst):
                    calls.append(dst)
                    if len(calls) == fail_at:
                        raise PermissionError('fixture publication failure')
                    original(src, dst)
                with mock.patch.object(steps, 'replace_file', side_effect=publish):
                    self.assertEqual(steps.Fsr().run(self.ctx), {'failed': True})
                self.assertFalse(list(self.dest.iterdir()))
                self.assertFalse(list(self.ctx.temp.iterdir()))
                self.assertEqual(steps.Fsr().run(self.ctx), {'installed': steps.FSR_VERSION})
                for name in self.NAMES:
                    (self.dest / name).unlink()

    def test_completes_either_matching_half_without_replacing_it(self):
        for existing in self.NAMES:
            with self.subTest(existing=existing):
                path = self.dest / existing
                path.write_bytes((self.src / existing).read_bytes())
                # No source download or publication is allowed for the existing member.
                (self.src / existing).rename(self.src / (existing + '.saved'))
                original = steps.replace_file
                with mock.patch.object(steps, 'replace_file', wraps=original) as publish:
                    self.assertFalse(steps.Fsr().current(self.ctx, {'kept': True}))
                    self.assertEqual(steps.Fsr().run(self.ctx), {'installed': steps.FSR_VERSION})
                    self.assertEqual([call.args[1].name for call in publish.call_args_list],
                                     [name for name in self.NAMES if name != existing])
                (self.src / (existing + '.saved')).rename(self.src / existing)
                for name in self.NAMES:
                    self.assertEqual((self.dest / name).read_bytes(), (self.src / name).read_bytes())
                    (self.dest / name).unlink()

    def test_failed_repair_keeps_existing_matching_member(self):
        path = self.dest / self.NAMES[0]
        content = (self.src / self.NAMES[0]).read_bytes()
        path.write_bytes(content)
        with mock.patch.object(steps, 'replace_file', side_effect=PermissionError('fixture')):
            self.assertEqual(steps.Fsr().run(self.ctx), {'failed': True})
        self.assertEqual(path.read_bytes(), content)
        self.assertFalse((self.dest / self.NAMES[1]).exists())
        self.assertEqual(steps.Fsr().run(self.ctx), {'installed': steps.FSR_VERSION})

    def test_matching_complete_pair_needs_no_download(self):
        for name in self.NAMES:
            (self.dest / name).write_bytes((self.src / name).read_bytes())
        with mock.patch.object(steps.urllib.request, 'urlopen', side_effect=AssertionError('download')):
            self.assertEqual(steps.Fsr().run(self.ctx), {'installed': steps.FSR_VERSION})
        self.assertTrue(steps.Fsr().current(self.ctx, {'kept': True}))

    def test_custom_pair_is_kept_even_with_one_matching_member(self):
        (self.dest / self.NAMES[0]).write_bytes((self.src / self.NAMES[0]).read_bytes())
        (self.dest / self.NAMES[1]).write_bytes(b'custom')
        self.assertTrue(steps.Fsr().current(self.ctx, {'kept': True}))
        self.assertEqual(steps.Fsr().run(self.ctx), {'kept': True})
        self.assertEqual((self.dest / self.NAMES[1]).read_bytes(), b'custom')

    def test_cancel_cleans_new_publications_and_propagates(self):
        original = steps.replace_file
        def publish(src, dst):
            if dst.name == self.NAMES[1]:
                raise KeyboardInterrupt()
            original(src, dst)
        with mock.patch.object(steps, 'replace_file', side_effect=publish):
            with self.assertRaises(KeyboardInterrupt):
                steps.Fsr().run(self.ctx)
        self.assertFalse(list(self.dest.iterdir()))
        self.assertFalse(list(self.ctx.temp.iterdir()))

    def test_cleanup_failure_leaves_a_repairable_matching_half(self):
        original_publish, original_remove = steps.replace_file, steps.remove
        def publish(src, dst):
            if dst.name == self.NAMES[1]:
                raise PermissionError('fixture publication failure')
            original_publish(src, dst)
        def remove(path):
            if path == self.dest / self.NAMES[0]:
                raise PermissionError('fixture cleanup failure')
            original_remove(path)
        with mock.patch.object(steps, 'replace_file', side_effect=publish), \
             mock.patch.object(steps, 'remove', side_effect=remove):
            self.assertEqual(steps.Fsr().run(self.ctx), {'failed': True})
        self.assertFalse(steps.Fsr().current(self.ctx, {'kept': True}))
        self.assertEqual(steps.Fsr().run(self.ctx), {'installed': steps.FSR_VERSION})

    def test_parked_empty_or_matching_half_is_planned_again(self):
        for matching_half in (False, True):
            with self.subTest(matching_half=matching_half):
                if matching_half:
                    (self.dest / self.NAMES[0]).write_bytes((self.src / self.NAMES[0]).read_bytes())
                state = {'format': 1, 'release': 'old', 'inputs': {}, 'steps': {
                    'fsr': {'key': steps.Fsr().key(self.ctx), 'release': 'old', 'kept': True}}}
                ctx = runner.Context(SimpleNamespace(release='new'), self.dest, self.ctx.temp,
                                     self.ctx.reporter, self.ctx.options, state=state)
                ctx.steps = [steps.Fsr()]
                ctx.plan()
                self.assertTrue(ctx.runs['fsr'])

    def test_downloads_on_an_nvidia_gpu(self):
        self.ctx.host = {'devices': [{'name': 'NVIDIA GeForce GTX 1050', 'api': [1, 3, 0], 'type': 2}]}
        rec = steps.Fsr().run(self.ctx)
        self.assertEqual(rec, {'installed': steps.FSR_VERSION})
        for name in self.NAMES:
            self.assertEqual((self.dest / name).read_bytes(), (self.src / name).read_bytes())

    def test_old_no_amd_skip_record_is_retried(self):
        old_key = steps.fingerprint('fsr-1', steps.FSR_VERSION,
                                    *(sha for _, _, sha in steps.FSR_FILES))
        state = {'format': 1, 'release': 'old', 'inputs': {},
                 'steps': {'fsr': {'key': old_key, 'release': 'old', 'skipped': 'no_amd'}}}
        ctx = runner.Context(SimpleNamespace(release='new'), self.dest, self.ctx.temp, self.ctx.reporter,
                             self.ctx.options, state=state)
        ctx.steps = [steps.Fsr()]
        ctx.plan()
        self.assertTrue(ctx.runs['fsr'])


class InstallInSetupFolderTest(unittest.TestCase):
    """Issue #723: installing into the release folder itself succeeds when it holds only release items."""

    def run_check(self, dest, root, dev=False):
        layout = SimpleNamespace(root=root, dev=dev, missing=lambda cpu: [])
        ctx = SimpleNamespace(layout=layout, reporter=None, dest=dest,
                              temp=dest / 'build-cache' / 'work', mode='install', state={},
                              options=SimpleNamespace(lang='xx', firmware=None))
        with self.assertRaises(steps.InstallError) as e:
            steps.Check().run(ctx)
        return e.exception.id

    def test_release_folder_passes_empty_check(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'TotK-Setup.exe').write_bytes(b'exe')
            (dest / 'VERSION').write_text('0.5.3\n', encoding='utf-8')
            (dest / 'bin').mkdir()
            (dest / 'recomplauncher.json').write_text('{}\n', encoding='utf-8')
            self.assertEqual(self.run_check(dest, dest, dev=False), 'check.lang_unknown')

    def test_stray_file_in_release_folder_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'TotK-Setup.exe').write_bytes(b'exe')
            (dest / 'unrelated.txt').write_text('x', encoding='utf-8')
            self.assertEqual(self.run_check(dest, dest, dev=False), 'check.dest_not_empty')

    def test_other_folder_with_release_names_is_refused(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d) / 'setup'
            dest = Path(d) / 'other'
            root.mkdir()
            dest.mkdir()
            (dest / 'VERSION').write_text('0.5.3\n', encoding='utf-8')
            self.assertEqual(self.run_check(dest, root, dev=False), 'check.dest_not_empty')

    def test_dev_checkout_root_is_still_refused(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'VERSION').write_text('0.5.3\n', encoding='utf-8')
            self.assertEqual(self.run_check(dest, dest, dev=True), 'check.dest_not_empty')

    def test_kit_copies_into_build_kit_when_dest_is_release_root(self):
        with tempfile.TemporaryDirectory() as d:
            dest = Path(d)
            (dest / 'VERSION').write_text('0.5.3\n', encoding='utf-8')
            (dest / 'TotK-Setup.exe').write_bytes(b'exe')
            layout = SimpleNamespace(root=dest, dev=False, release='0.5.3')
            ctx = SimpleNamespace(layout=layout, dest=dest, reporter=Reporter(out=io.StringIO()))
            with mock.patch.object(layouts, 'uses_kit', return_value=True), \
                    mock.patch.object(layouts, 'KIT_ITEMS', ('VERSION',)):
                steps.Kit().run(ctx)
            self.assertEqual((dest / layouts.KIT / 'VERSION').read_text(encoding='utf-8'), '0.5.3\n')
            self.assertFalse((dest / layouts.KIT / 'TotK-Setup.exe').exists())


if __name__ == '__main__':
    unittest.main()
