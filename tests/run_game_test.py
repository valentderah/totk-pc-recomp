"""Run-profile copying and CLI rejection with disposable marker files; never launches a game."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import run_game as run  # noqa: E402


class ProfileTest(unittest.TestCase):
    def test_run_slots_are_exclusive(self):
        with patch.object(run, 'SLOTS', self.folder / 'slots'), patch.object(run, 'MAX_RUNS', 2):
            with run.take_slot() as first, run.take_slot() as second:
                self.assertNotEqual(first.name, second.name)
            with run.take_slot() as again:
                self.assertEqual(again.name, first.name)

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.profile = self.folder / 'profile'
        self.profile.mkdir()
        (self.profile / 'marker').write_text('original profile')
        source = patch.object(run, 'PROFILE', self.profile)
        source.start()
        self.addCleanup(source.stop)

    def test_overlapping_copies_fail_before_cleanup_or_copying(self):
        for target in (self.profile, self.profile.parent, self.profile / 'nested'):
            with self.subTest(target=target), \
                 patch.object(run.shutil, 'rmtree', side_effect=AssertionError('cleanup ran before overlap check')), \
                 patch.object(run.shutil, 'copytree', side_effect=AssertionError('copy ran before overlap check')):
                with self.assertRaisesRegex(ValueError, 'profile'):
                    run.profile_copy(target, None)
                self.assertEqual((self.profile / 'marker').read_text(), 'original profile')

    def test_separate_copy_refreshes_only_the_disposable_destination(self):
        target = self.folder / 'build' / 'prof-run'
        target.mkdir(parents=True)
        (target / 'stale').write_text('old copy')
        run.profile_copy(target, None)
        self.assertEqual((self.profile / 'marker').read_text(), 'original profile')
        self.assertEqual((target / 'marker').read_text(), 'original profile')
        self.assertFalse((target / 'stale').exists())

    def test_explicit_save_does_not_replay_the_original_profiles_pending_commit(self):
        user = Path('save') / 'uid'
        (self.profile / user).mkdir(parents=True)
        pending = Path('save-tx') / 'ready-0000000001' / 'progress'
        (self.profile / pending).parent.mkdir(parents=True)
        (self.profile / pending).write_text('pending')
        backup = self.folder / 'backup'
        backup.mkdir()
        (backup / 'progress').write_text('requested')
        target = self.folder / 'prof-test'

        with patch.object(run, 'SAVES', self.folder):
            run.profile_copy(target, 'backup')
        self.assertEqual((target / user / 'progress').read_text(), 'requested')
        self.assertFalse((target / 'save-tx').exists())
        self.assertEqual((self.profile / pending).read_text(), 'pending')

        run.profile_copy(target, None)
        self.assertEqual((target / pending).read_text(), 'pending')

    def test_path_like_tags_are_rejected_before_files_or_locks_are_touched(self):
        for tag in ('../escape', '../../profile', '../../../profile', '..\\escape', 'nested/run', '/absolute'):
            with self.subTest(tag=tag), \
                 patch.object(sys, 'argv', ['run_game.py', str(self.folder / 'build'), '--seconds', '1', '--tag', tag]), \
                 patch.object(Path, 'mkdir', side_effect=AssertionError('created a folder before checking tag')), \
                 patch.object(run, 'take_slot', side_effect=AssertionError('took a slot before checking tag')), \
                 contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit) as error:
                    run.main()
                self.assertEqual(error.exception.code, 2)

    def test_build_inside_the_original_profile_is_rejected_before_writes(self):
        with patch.object(sys, 'argv', ['run_game.py', str(self.profile), '--seconds', '1']), \
             patch.object(Path, 'mkdir', side_effect=AssertionError('created a folder before overlap check')), \
             contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as error:
                run.main()
            self.assertEqual(error.exception.code, 2)
        self.assertEqual((self.profile / 'marker').read_text(), 'original profile')

    def test_parallel_run_cannot_replace_a_live_profile(self):
        build = self.folder / 'build'
        live = build / 'prof-run' / 'in-use'
        log = build / 'logs' / 'run.log'
        args = ['run_game.py', str(build), '--seconds', '1', '--show', '--load-timeout', '0']

        def launch(*a, **kw):
            child = unittest.mock.Mock()
            child.poll.return_value = 0
            child.wait.return_value = 0
            if start.call_count == 1:
                live.write_text('running')
                with self.assertRaises(SystemExit) as busy:
                    run.main()
                self.assertTrue(live.is_file(), 'second run removed the live profile')
                self.assertEqual(live.read_text(), 'running')
                self.assertEqual(busy.exception.code, 2)
                with patch.object(sys, 'argv', args + ['--tag', 'other']), self.assertRaises(SystemExit) as other:
                    run.main()
                self.assertEqual(other.exception.code, 0)
                self.assertTrue(live.is_file())
                self.assertNotIn('rc=', log.read_text())
            return child

        with patch.object(sys, 'argv', args), patch.object(run, 'take_slot', return_value=None), \
             patch.object(run, 'count', return_value=0), patch.object(run.subprocess, 'Popen', side_effect=launch) as start, \
             contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            for _ in range(2):   # the same tag is available again after the first run
                with self.assertRaises(SystemExit) as done:
                    run.main()
                self.assertEqual(done.exception.code, 0)
                self.assertFalse(live.parent.exists())

    @unittest.skipUnless(sys.platform == 'linux', 'Linux process names')
    def test_busy_counts_only_live_games_and_builds(self):
        for pid, name in enumerate((b'totk', b'ninja', b'totk_xlate', b'ninja-helper', b'\xff', None), 1):
            process = self.folder / str(pid)
            process.mkdir()
            if name is not None:   # the last process exited before its name was read
                (process / 'comm').write_bytes(name + b'\n')
                (process / 'status').write_bytes(b'Name:\t?\nState:\tR (running)\n')
        zombie = self.folder / '7'   # keeps its name until its parent reaps it
        zombie.mkdir()
        (zombie / 'comm').write_bytes(b'totk\n')
        (zombie / 'status').write_bytes(b'Name:\ttotk\nState:\tZ (zombie)\n')
        with patch.object(run, 'Path', return_value=self.folder):
            self.assertEqual(run.count('totk'), 1)
            self.assertEqual(run.count('ninja'), 1)
            self.assertEqual(run.busy(), 2)

    def test_normal_run_cleans_its_copy_and_keeps_the_source(self):
        build = (self.folder / 'build').resolve()   # the runner resolves it; on macOS that follows the /var link
        proc = unittest.mock.Mock()
        proc.wait.return_value = 0
        proc.poll.return_value = 0
        with patch.object(sys, 'argv', ['run_game.py', str(build), '--seconds', '1', '--tag', 'bench-1',
                                        '--quiet', '--load-timeout', '0']), \
             patch.object(run, 'GPU_LOCK', self.folder / 'gpu.lock'), \
             patch.object(run.threading, 'Thread') as thread, \
             patch.object(run, 'take_slot', return_value=None), patch.object(run, 'count', return_value=0), \
             patch.object(run.subprocess, 'Popen', return_value=proc) as launch, \
             contextlib.redirect_stdout(io.StringIO()):
            with self.assertRaises(SystemExit) as error:
                run.main()
            self.assertEqual(error.exception.code, 0)
        self.assertEqual((self.profile / 'marker').read_text(), 'original profile')
        self.assertFalse((build / 'prof-bench-1').exists())
        log = (build / 'logs' / 'bench-1.log').read_text()
        self.assertIn('rc=0', log)
        launch.assert_called_once()
        exe, ninja = ('totk', 'ninja') if sys.platform == 'linux' else ('totk.exe', 'ninja.exe')
        self.assertEqual(launch.call_args.args[0][:3], [str(build / exe), '--profile', str(build / 'prof-bench-1')])
        for when in ('before', 'after'):
            self.assertIn(f'others running {when}: {exe} 0, {ninja} 0', log)
        if sys.platform == 'win32':
            self.assertEqual(launch.call_args.kwargs['env']['TOTK_BACKGROUND_WINDOW'], '1')
            self.assertIs(thread.call_args.kwargs['target'], run.keep_in_background)
        else:
            thread.assert_not_called()
        proc.terminate.assert_not_called()

    def test_interrupted_wait_stops_the_owned_child_before_cleanup(self):
        child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        proxy = unittest.mock.Mock(wraps=child)
        interrupted = False

        def wait(*args, **kwargs):
            nonlocal interrupted
            if not interrupted:
                interrupted = True
                raise KeyboardInterrupt
            return child.wait(*args, **kwargs)
        proxy.wait.side_effect = wait
        build = self.folder / 'build'
        remove = run.shutil.rmtree

        def remove_after_exit(path, *args, **kwargs):
            if Path(path) == build / 'prof-run':
                self.assertIsNotNone(child.poll(), 'profile cleanup ran while the child was alive')
            return remove(path, *args, **kwargs)
        try:
            with patch.object(sys, 'argv', ['run_game.py', str(build), '--seconds', '1', '--show']), \
                 patch.object(run, 'take_slot', return_value=None), patch.object(run, 'count', return_value=0), \
                 patch.object(run.shutil, 'rmtree', side_effect=remove_after_exit), \
                 patch.object(run.subprocess, 'Popen', return_value=proxy):
                with self.assertRaises(KeyboardInterrupt):
                    run.main()
            self.assertIsNotNone(child.poll(), 'interrupted run left its child alive')
            self.assertFalse((build / 'prof-run').exists())
            self.assertEqual((self.profile / 'marker').read_text(), 'original profile')
        finally:
            if child.poll() is None:
                child.kill()
            child.wait(timeout=5)

    def test_unresponsive_child_is_killed_after_termination_timeout(self):
        proc = unittest.mock.Mock()
        proc.poll.return_value = None
        proc.wait.side_effect = [subprocess.TimeoutExpired('owned child', 5), 0]
        run.stop_process(proc)
        proc.terminate.assert_called_once()
        proc.kill.assert_called_once()
        self.assertEqual(proc.wait.call_args_list, [unittest.mock.call(timeout=5), unittest.mock.call()])


if __name__ == '__main__':
    unittest.main(verbosity=2)
