"""The performance log summary reports total frames divided by elapsed time.

    python tests/perf_summary_test.py
"""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def window(frame, fps, count=60, replay=1.0):
    # Synthetic text in runtime/perf.c perf_present's format; no game log is read.
    line = (f'perf: frame {frame}: interval avg {1000 / fps:.2f} ms max 50.00 ms ({fps:.1f} fps); '
            'render thread blocked: pacing 0% fence 0% drain 0% pipeline build 0% shader xlate 0% texture 0%')
    if replay is not None:
        line += f'; render busy avg 90.00 ms; replay avg {replay:.2f} ms'
    if count is not None:
        line += f'; ab 0/{count}; world 20.0 s'
    return line + '\n'


def gpu_window(frame, timing, memory='n/a'):
    return (f'perf: frame {frame}: gpu avg {timing}; fence wait per frame: render thread 0.00 ms, '
            f'other threads 0.05 ms; vram {memory}; ram working set 2100 MiB, private 3000 MiB; bound: pace\n')


def dirty_window(frame, frames, submits, mib):
    # vk_memory.c dirty_frame logs the rate to two decimals, not the submission count.
    return (f'mem: dirty frame {frame}: frames {frames} submits_per_frame {submits / frames:.2f}; '
            f'eager_mib {mib * submits / frames:.3f}/0/0; avg_mib {mib:.3f} max_mib {mib:.3f}; '
            'live_pools 0/0/0 live_mib 0/0/0 ever_pools 0/0/0 ever_mib 0/0/0 untracked_mib 0\n')


class PerfSummaryTest(unittest.TestCase):
    def summarize(self, text, lo=0, hi=1000):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'perf.log'
            log.write_text(text, encoding='utf-8')
            result = subprocess.run([sys.executable, str(ROOT / 'tools' / 'perf_summary.py'),
                                     str(log), str(lo), str(hi)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def test_compare_keeps_periods_and_runs_separate(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = Path(tmp) / 'before.log', Path(tmp) / 'after.log'
            a.write_text('[host] frametime: 60 s: 3600 frames in 60.0 s, mean 60.0 fps, 1% low 45.0 fps, over 25 ms 3, 50 ms 1, 100 ms 0\n'
                         'frametime:   worst frame 110: 174.1 ms\n'
                         'frametime: exit: 100 frames in 2.0 s, mean 50.0 fps, 1% low 20.0 fps, over 25 ms 4, 50 ms 1, 100 ms 0\n')
            b.write_text(window(60, 100))
            result = subprocess.run([sys.executable, str(ROOT / 'tools/perf_summary.py'), '--frametime', str(a), str(b)],
                                    capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        rows = result.stdout.splitlines()
        self.assertEqual(len(rows), 3)
        self.assertIn('before.log', rows[0])
        self.assertIn('60 s: 3600 frames in 60.0 s, mean 60.0 fps, 1% low 45.0 fps', rows[0])
        self.assertIn('exit: 100 frames in 2.0 s, mean 50.0 fps, 1% low 20.0 fps', rows[1])
        self.assertIn('after.log', rows[2])
        self.assertIn('no frametime reports', rows[2])

    def test_final_shot_warns_only_for_the_affected_log(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = Path(tmp) / 'picture.log', Path(tmp) / 'play.log'
            a.write_text(window(60, 60) + 'boot: shot last frame.png (1920x1080)\n')
            b.write_text(window(60, 60) + 'TOTK_SHOTS=w1-2:1\n')
            for args in [('--frametime', a, b), (a, '0', '60')]:
                result = subprocess.run([sys.executable, ROOT / 'tools/perf_summary.py', *args],
                                        capture_output=True, text=True, check=True)
                self.assertIn('picture.log', result.stderr)
                self.assertNotIn('play.log', result.stderr)
                self.assertIn('--shot', result.stderr)
                self.assertIn('SUMMARY', result.stdout)

    def test_equal_frame_windows_use_their_combined_duration(self):
        # 120 frames in 0.6 + 2.4 seconds = 40 fps, not (100 + 25) / 2.
        out = self.summarize(window(60, 100) + window(120, 25))
        self.assertIn('mean fps 40.0, min window fps 25.0, max frame 50.0 ms', out)

    def test_partial_window_uses_its_logged_frame_count(self):
        # 30 frames in 0.3 seconds and 60 in 2.4 seconds = 33.3 fps.
        out = self.summarize(window(60, 100, 30) + window(120, 25))
        self.assertIn('mean fps 33.3,', out)

    def test_older_logs_without_counts_keep_equal_window_weights(self):
        out = self.summarize(window(60, 100, None, None) + window(120, 25, None, None))
        self.assertIn('mean fps 40.0,', out)

    def test_frame_bounds_only_include_the_selected_windows(self):
        text = window(60, 100) + window(120, 50) + window(180, 25) + window(240, 200)
        out = self.summarize(text, lo=60, hi=180)
        self.assertIn('SUMMARY frames 60-180: mean fps 33.3, min window fps 25.0,', out)
        self.assertNotIn('perf 60:', out)
        self.assertNotIn('perf 240:', out)

    def test_replay_mean_compares_the_same_selected_weighted_windows(self):
        def log(delta):
            return (window(3000, 60, replay=80) + window(3060, 60, 60, 10 + delta) +
                    gpu_window(3060, '7.00 ms') + window(3080, 60, 20, 14 + delta) +
                    gpu_window(3080, '7.00 ms') + window(4801, 60, replay=80))

        before = self.summarize(log(0), lo=3000, hi=4800)
        after = self.summarize(log(2), lo=3000, hi=4800)
        self.assertIn('SUMMARY replay: mean 11.00 ms (2 windows, 80/80 frames timed)', before)
        self.assertIn('SUMMARY replay: mean 13.00 ms (2 windows, 80/80 frames timed)', after)
        self.assertIn('SUMMARY gpu: gpu mean 7.00 ms', before)
        self.assertIn('SUMMARY gpu: gpu mean 7.00 ms', after)

    def test_replay_missing_samples_are_not_counted_as_zero(self):
        text = window(60, 60, 60, None) + window(120, 60, 20, 5)
        out = self.summarize(text)
        self.assertIn('SUMMARY replay: mean 5.00 ms (1 window, 20/80 frames timed)', out)

    def test_replay_absent_in_older_log(self):
        out = self.summarize(window(60, 60, None, None))
        self.assertIn('SUMMARY frames 0-1000: mean fps 60.0,', out)
        self.assertIn('SUMMARY replay: n/a', out)

    def test_replay_zero_is_valid_and_defaults_to_sixty_frames_without_count(self):
        samples = window(60, 60, None, 0) + window(80, 60, 20, 4)
        self.assertIn('SUMMARY replay: mean 1.00 ms (2 windows, 80/80 frames timed)', self.summarize(samples))

    def test_independent_weighted_case_missing_at_inclusive_endpoint(self):
        text = (window(3000, 60, replay=80) + window(3060, 60, 60, 10) +
                window(3120, 60, 30, 20) + window(3180, 60, 60, None) +
                window(3181, 60, replay=90))
        out = self.summarize(text, lo=3000, hi=3180)
        self.assertIn('SUMMARY replay: mean 13.33 ms (2 windows, 90/150 frames timed)', out)
        self.assertIn('perf 3180:', out)
        self.assertNotIn('perf 3000:', out)
        self.assertNotIn('perf 3181:', out)

    def test_logged_zero_count_is_ignored_not_replaced_by_fallback(self):
        zero_count = window(60, 60, 0, 90)
        self.assertNotIn('SUMMARY frames', self.summarize(zero_count))
        out = self.summarize(zero_count + window(120, 60, 30, 5))
        self.assertNotIn('perf 60:', out)
        self.assertIn('SUMMARY replay: mean 5.00 ms (1 window, 30/30 frames timed)', out)

    def test_gpu_timing_skips_empty_window_but_keeps_memory_sample(self):
        text = (window(60, 60, 30) + gpu_window(60, '5.00 ms', '2500 of 8000 MiB') +
                window(90, 60, 0) + gpu_window(90, '20.00 ms', '7000 of 8000 MiB'))
        out = self.summarize(text)
        self.assertIn('SUMMARY gpu: gpu mean 5.00 ms, vram max 7000 of 8000 MiB', out)

    def test_gpu_timing_is_unavailable_when_only_empty_window_is_timed(self):
        out = self.summarize(window(60, 60, 0) + gpu_window(60, '20.00 ms', '7000 of 8000 MiB'))
        self.assertIn('SUMMARY gpu: gpu n/a, vram max 7000 of 8000 MiB', out)

    def test_frame_weight_uses_explicit_count_at_end_of_line(self):
        partial = window(80, 25, 20, 40).partition('; world')[0].removesuffix(';')
        for newline in ('', '\n', '\r\n'):
            with self.subTest(newline=newline):
                out = self.summarize(window(60, 100, 60, 10) + partial + newline)
                self.assertIn('mean fps 57.1,', out)
                self.assertIn('SUMMARY replay: mean 17.50 ms (2 windows, 80/80 frames timed)', out)

    def test_explicit_zero_count_at_eof_is_not_a_legacy_missing_count(self):
        partial = window(60, 60, 0, 90).partition('; world')[0].removesuffix(';')
        out = self.summarize(partial)
        self.assertNotIn('SUMMARY frames', out)
        self.assertNotIn('SUMMARY replay', out)

    def test_gpu_time_uses_only_the_frame_counts_of_timed_windows(self):
        text = (window(60, 60, 30) + gpu_window(60, '2.00 ms') +
                window(120, 60) + gpu_window(120, 'n/a') +
                window(180, 60) + gpu_window(180, '8.00 ms'))
        self.assertIn('gpu mean 6.00 ms', self.summarize(text))

    def test_unpaired_gpu_line_does_not_reuse_a_partial_window(self):
        text = window(60, 60, 30) + gpu_window(60, '2.00 ms') + gpu_window(120, '8.00 ms')
        self.assertIn('gpu mean 6.00 ms', self.summarize(text))

    def test_vram_budget_is_from_the_peak_sample(self):
        text = gpu_window(60, 'n/a', '7000 of 8000 MiB') + gpu_window(120, 'n/a', '4000 of 6000 MiB')
        self.assertIn('gpu n/a, vram max 7000 of 8000 MiB', self.summarize(text))

    def test_constant_rate_is_unchanged(self):
        out = self.summarize(window(60, 60) + window(120, 60))
        self.assertIn('mean fps 60.0, min window fps 60.0,', out)

    def test_dirty_average_weights_submissions(self):
        # 60 MiB in 60 submissions and 540 MiB in 180 submissions.
        out = self.summarize(dirty_window(60, 60, 60, 1) + dirty_window(120, 60, 180, 3))
        self.assertIn('eager MiB/frame avg 5.000', out)
        self.assertIn('submits/frame 2.00; per submit avg 2.500 MiB max 3.000 MiB', out)

    def test_dirty_partial_window_recovers_counts_from_rounded_rates(self):
        # The rates are logged as 0.03 and 0.03. The two windows have one and two submissions.
        out = self.summarize(dirty_window(60, 40, 1, 1) + dirty_window(120, 60, 2, 4))
        self.assertIn('per submit avg 3.000 MiB', out)

    def test_dirty_empty_window_adds_no_submissions(self):
        empty = dirty_window(60, 60, 0, 0)
        self.assertIn('per submit avg 0.000 MiB', self.summarize(empty))
        self.assertIn('per submit avg 2.000 MiB', self.summarize(empty + dirty_window(120, 60, 60, 2)))

    def test_no_perf_windows_does_not_print_a_frame_summary(self):
        self.assertNotIn('SUMMARY frames', self.summarize('unrelated diagnostic\n'))


if __name__ == '__main__':
    unittest.main()
