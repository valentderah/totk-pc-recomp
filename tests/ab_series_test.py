"""Check the A/B launch commands without running a game."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import ab_series as series  # noqa: E402


class AbSeriesTest(unittest.TestCase):
    @unittest.skipIf(os.name == 'nt', 'taskset is used on Linux')
    def test_failed_launch_does_not_summarize_old_logs(self):
        with tempfile.TemporaryDirectory() as tmp, \
             patch.object(sys, 'argv', ['ab_series.py', 'build', '--save', 'town', '--script', 'input.txt',
                                        '--seconds', '60', '--switch', 'INJ_REPLAY', '--out', tmp]), \
             patch.object(subprocess, 'call', return_value=1) as launch:
            with self.assertRaises(SystemExit) as error:
                series.main()
            self.assertEqual(error.exception.code, 1)
            launch.assert_called_once()

    def test_pair_commands(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp).resolve()
            argv = ['ab_series.py', 'test build', '--save', 'town', '--script', 'input.txt', '--seconds', '60',
                    '--switch', 'INJ_REPLAY', '--pairs', '1', '--affinity', 'A5', '--out', tmp, '--no-warmup']
            with patch.object(sys, 'argv', argv), patch.object(subprocess, 'call', return_value=0) as launch:
                self.assertEqual(series.main(), 0)
        abba, baab, summary = [call.args[0] for call in launch.call_args_list]
        python = str(ROOT / '.venv' / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python'))
        for order, cmd in [('abba', abba), ('baab', baab)]:
            tag = f'ab-1-{order}'
            args = [python, str(ROOT / 'tools/run_game.py'), 'test build', '--save', 'town', '--script', 'input.txt',
                    '--seconds', '60.0', '--quiet', '--tag', tag, '--log', str(out / f'{tag}.log')]
            for kv in (*series.BASE_ENV, 'TOTK_INJ_REPLAY=ab', 'TOTK_AB=2'):
                args += ['--env', kv]
            if order == 'baab':
                args += ['--env', 'TOTK_AB_ORDER=baab']
            if os.name == 'nt':
                self.assertEqual(cmd, 'cmd /c start "" /b /wait /affinity A5 ' + subprocess.list2cmdline(args))
            else:
                self.assertEqual(cmd, ['taskset', 'A5'] + args)
        self.assertEqual(summary, [python, str(ROOT / 'tools/ab_summary.py'), '--skip', '3',
                                   str(out / 'ab-1-abba.log'), str(out / 'ab-1-baab.log')])


if __name__ == '__main__':
    unittest.main()
