"""The installer window: event model, form, catalogs, cancel, DPI awareness, a self-closing Tk run and one end-to-end
run.

    .venv-py314\\Scripts\\python tests\\installer_gui_test.py

The end-to-end test runs the real CLI in --verify mode on a finished install (every step skips) and folds its events
through the same code the window uses (the fixture's step keys are recomputed for the checkout under test, because the keys fingerprint recomp/, tools/ and runtime/). The install is build/inst-gui/e2e-install: hard links to build/install-test, so
nothing there is written, except the state file and totk.ini, which a run rewrites and which are copied. The run hashes
the 17 GB RomFS; it is skipped when the hash differs from the expected one in all three tries. On the developer machine
(RAM with a bad bit) a buffered read of a file sometimes returns flipped bits from the page cache while the file on
disk is intact (an unbuffered read of install-test's romfs.bin gives the expected hash), so such a skip is the machine,
not the installer. It is also skipped when build/install-test is absent.
"""
import io
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
import unittest.mock
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from installer import layout as layouts  # noqa: E402
from installer import dpi  # noqa: E402
from installer import recent  # noqa: E402
try:
    from installer import gui  # noqa: E402
except ImportError:   # no tkinter
    gui = None
from installer import state as statefile  # noqa: E402
from installer.events import Reporter  # noqa: E402
from installer.runner import Context  # noqa: E402
from installer.steps import Fonts, all_steps  # noqa: E402
from installer.guilogic import (DONE, FAILED, PENDING, RUNNING, SKIPPED, UI_LANGUAGE_LABELS,  # noqa: E402
                                UI_LANGUAGES, Catalog, Form, Model, Process, amount, default_game_language,
                                describe_event, fsr_default, parse_line, ui_language_for_langid,
                                system_dark_mode, ui_language_for_locale, windows_ui_language)

INSTALLED = ROOT / 'build' / 'install-test'
FIXTURE = ROOT / 'build' / 'inst-gui' / 'e2e-install'
COPIED = ('totk.ini', statefile.NAME)   # written by a run, so never linked
START = {'type': 'start', 'release': 'r1', 'mode': 'install', 'dest': 'D:\\T', 'log': 'D:\\T.log',
         'steps': ['check', 'fonts', 'extract', 'lift', 'compile', 'prepare', 'cleanup']}


def fold(*events):
    m = Model()
    for e in events:
        m.apply(e)
    return m


class ThemeTest(unittest.TestCase):
    @unittest.mock.patch.object(sys, 'platform', 'win32')
    def test_windows_app_preference(self):
        registry = unittest.mock.MagicMock(REG_DWORD=4)
        with unittest.mock.patch.dict(sys.modules, winreg=registry):
            for value, expected in ((0, True), (1, False)):
                registry.QueryValueEx.return_value = (value, 4)
                self.assertEqual(system_dark_mode(), expected)
                self.assertEqual(registry.QueryValueEx.call_args.args[1], 'AppsUseLightTheme')
            registry.OpenKey.side_effect = FileNotFoundError
            self.assertFalse(system_dark_mode())

    @unittest.mock.patch.object(sys, 'platform', 'linux')
    @unittest.mock.patch.dict(os.environ, DBUS_SESSION_BUS_ADDRESS='test')
    @unittest.mock.patch.object(subprocess, 'check_output')
    def test_linux_desktop(self, read):
        for reply, dark in ((b'(<<uint32 1>>,)\n', True), (b'(<uint32 2>,)', False), (b'(<<uint32 0>>,)', False)):
            read.reset_mock()
            read.return_value = reply
            self.assertEqual(system_dark_mode(), dark)
            self.assertEqual(read.call_count, 1)
        read.side_effect = [FileNotFoundError, b"'prefer-dark'\n"]
        self.assertTrue(system_dark_mode())
        read.side_effect = subprocess.TimeoutExpired('theme', 0.25)
        self.assertFalse(system_dark_mode())


class ParseTest(unittest.TestCase):
    def test_event_line(self):
        self.assertEqual(parse_line('{"type": "step", "step": "check", "state": "started"}\n')['step'], 'check')

    def test_noise_is_not_an_event(self):
        for line in ('', 'Traceback (most recent call last):', '{broken', '[1, 2]', '{"no_type": 1}', '{"type": 3}'):
            self.assertIsNone(parse_line(line), line)

    def test_unicode_survives(self):
        e = parse_line(json.dumps({'type': 'warning', 'id': 'x', 'params': {'p': 'Привет'}}, ensure_ascii=False))
        self.assertEqual(e['params']['p'], 'Привет')


class ModelTest(unittest.TestCase):
    def test_steps_follow_the_events(self):
        m = fold(START, {'type': 'plan', 'run': ['check', 'extract'], 'skip': {'lift': 'current', 'compile': 'current'}},
                 {'type': 'step', 'step': 'check', 'state': 'started'})
        self.assertEqual([m.states[s] for s in m.steps],
                         [RUNNING, PENDING, PENDING, SKIPPED, SKIPPED, PENDING, PENDING])
        self.assertEqual(m.current, 'check')
        m.apply({'type': 'step', 'step': 'check', 'state': 'done', 'seconds': 1.0})
        self.assertEqual(m.states['check'], DONE)
        self.assertIsNone(m.current)
        m.apply({'type': 'step', 'step': 'extract', 'state': 'skipped', 'reason': 'current'})
        self.assertEqual(m.states['extract'], SKIPPED)

    def test_progress_fraction(self):
        m = fold(START, {'type': 'step', 'step': 'extract', 'state': 'started'},
                 {'type': 'progress', 'step': 'extract', 'phase': 'copy', 'done': 5, 'total': 20, 'unit': 'bytes'})
        self.assertEqual((m.current, m.phase, m.fraction()), ('extract', 'copy', 0.25))
        m.apply({'type': 'progress', 'step': 'extract', 'phase': 'merge'})
        self.assertIsNone(m.fraction())   # a phase without size is indeterminate
        m.apply({'type': 'progress', 'step': 'extract', 'phase': 'copy', 'done': 30, 'total': 20})
        self.assertEqual(m.fraction(), 1.0)

    def test_a_new_step_resets_progress(self):
        m = fold(START, {'type': 'progress', 'step': 'check', 'phase': 'inputs', 'done': 1, 'total': 2},
                 {'type': 'step', 'step': 'extract', 'state': 'started'})
        self.assertIsNone(m.phase)
        self.assertIsNone(m.fraction())

    def test_error_marks_the_step(self):
        m = fold(START, {'type': 'step', 'step': 'check', 'state': 'started'},
                 {'type': 'error', 'id': 'check.disk_space', 'step': 'check', 'params': {'path': 'D:\\T'}},
                 {'type': 'end', 'result': 'failed', 'seconds': 2})
        self.assertEqual(m.states['check'], FAILED)
        self.assertEqual(m.error[0], 'check.disk_space')
        self.assertEqual(m.result, 'failed')

    def test_space_text(self):
        m = fold({'type': 'space', 'dest': 'D:\\T', 'need': 36_400_000_000, 'free': 100_000_000_000, 'temp': 'C:\\t',
                  'temp_need': 0, 'temp_free': 5, 'same_disk': True})
        text = m.need_text(Catalog('en'))
        self.assertIn('36.4', text)
        self.assertIn('100.0', text)
        self.assertEqual(Model().need_text(Catalog('en')), '')
        m = fold({'type': 'space', 'dest': 'D:\\T', 'need': 20_000_000_000, 'free': 1, 'temp': 'C:\\t',
                  'temp_need': 2_000_000_000, 'temp_free': 3, 'same_disk': False})
        self.assertIn('C:\\t', m.need_text(Catalog('en')))

    def test_warnings_collect(self):
        m = fold(START, {'type': 'warning', 'id': 'warn.lang_needs_fonts', 'params': {'lang': 'ko'}})
        self.assertEqual(m.warnings, [('warn.lang_needs_fonts', {'lang': 'ko'})])

    def test_finish_without_end_event(self):
        m = fold(START, {'type': 'step', 'step': 'lift', 'state': 'started'})
        m.finish(-1073741510)
        self.assertEqual(m.result, 'failed')
        self.assertEqual(m.states['lift'], FAILED)
        self.assertEqual(m.error[0], 'ui.process_died')

    def test_finish_after_cancel(self):
        m = fold(START, {'type': 'step', 'step': 'lift', 'state': 'started'}, {'type': 'end', 'result': 'cancelled'})
        m.finish(3)
        self.assertEqual(m.result, 'cancelled')
        self.assertIsNone(m.error)
        self.assertEqual(m.states['lift'], PENDING)   # not finished; the next run resumes here

    def test_exit_code_3_alone_is_cancelled(self):
        m = Model()
        m.finish(3)
        self.assertEqual(m.result, 'cancelled')

    def test_unknown_event_is_ignored(self):
        m = fold(START, {'type': 'future_thing', 'x': 1})
        self.assertEqual(m.states['check'], PENDING)


class RunStatesTest(unittest.TestCase):
    OK = [START, {'type': 'plan', 'run': ['check', 'extract'], 'skip': {'fonts': 'current', 'lift': 'current',
                                                                     'compile': 'current', 'prepare': 'current',
                                                                     'cleanup': 'not_needed'}},
          {'type': 'step', 'step': 'check', 'state': 'started'}, {'type': 'step', 'step': 'check', 'state': 'done'},
          {'type': 'step', 'step': 'extract', 'state': 'started'}, {'type': 'step', 'step': 'extract', 'state': 'done'},
          {'type': 'step', 'step': 'fonts', 'state': 'skipped'},
          {'type': 'step', 'step': 'lift', 'state': 'skipped'}, {'type': 'step', 'step': 'compile', 'state': 'skipped'},
          {'type': 'step', 'step': 'prepare', 'state': 'skipped'}, {'type': 'step', 'step': 'cleanup', 'state': 'done'},
          {'type': 'end', 'result': 'ok', 'seconds': 1}]
    FAILED = [START, {'type': 'step', 'step': 'check', 'state': 'started'}, {'type': 'step', 'step': 'check', 'state': 'done'},
              {'type': 'step', 'step': 'extract', 'state': 'started'},
              {'type': 'error', 'id': 'extract.romfs_mismatch', 'step': 'extract', 'params': {}},
              {'type': 'warning', 'id': 'warn.lang_needs_fonts', 'params': {'lang': 'ko'}},
              {'type': 'end', 'result': 'failed', 'seconds': 1}]

    def test_ok_run_has_only_done_and_skipped_steps(self):
        m = fold(*self.OK)
        m.finish(0)
        self.assertEqual(m.result, 'ok')
        self.assertIsNone(m.error)
        self.assertEqual({m.states[s] for s in m.steps}, {DONE, SKIPPED})

    def test_a_new_run_keeps_nothing_of_the_failed_one(self):
        m = fold(*self.FAILED)
        m.finish(1)
        self.assertEqual(m.states['extract'], FAILED)
        for e in self.OK:   # the same model object fed a second run (the window makes a new one, but even then)
            m.apply(e)
        m.finish(0)
        self.assertEqual({m.states[s] for s in m.steps}, {DONE, SKIPPED})
        self.assertIsNone(m.error)
        self.assertEqual(m.warnings, [])
        self.assertEqual(m.result, 'ok')


class FsrDefaultTest(unittest.TestCase):
    """Download AMD FSR is ticked at start with an AMD adapter only: not with other GPUs, nor when no adapter could be
    listed."""

    def test_amd(self):
        self.assertTrue(fsr_default(['AMD Radeon RX 9060 XT']))
        self.assertTrue(fsr_default(['Intel(R) UHD Graphics', 'AMD Radeon(TM) Graphics']))

    def test_other_gpus(self):
        self.assertFalse(fsr_default(['NVIDIA GeForce RTX 4080 SUPER']))
        self.assertFalse(fsr_default(['Intel(R) Arc(TM) A770 Graphics', 'Microsoft Basic Render Driver']))

    def test_unknown(self):
        self.assertFalse(fsr_default([]))


class FormTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)
        for name in ('base.nsp', 'upd.nsp', 'prod.keys'):
            (self.dir / name).write_bytes(b'x')

    def tearDown(self):
        self.tmp.cleanup()

    def form(self, **kw):
        values = dict(base=str(self.dir / 'base.nsp'), update=str(self.dir / 'upd.nsp'), keys=str(self.dir / 'prod.keys'),
                      lang='en-US', dest=str(self.dir / 'out'))
        values.update(kw)
        return Form(**values)

    def test_complete_form(self):
        self.assertEqual(self.form().problems(), [])

    def test_empty_form(self):
        self.assertEqual(Form().problems(), ['ui.need_dest', 'ui.need_base', 'ui.need_update', 'ui.need_keys',
                                             'ui.need_lang'])

    def test_missing_files(self):
        self.assertEqual(self.form(base=str(self.dir / 'no.nsp'), keys=str(self.dir / 'no.keys')).problems(),
                         ['ui.missing_base', 'ui.missing_keys'])

    def test_unknown_language(self):
        self.assertEqual(self.form(lang='xx').problems(), ['ui.need_lang'])

    def test_firmware_folder(self):
        firmware = self.dir / 'firmware'
        firmware.mkdir()
        self.assertEqual(self.form(firmware=str(firmware)).problems(), [])
        self.assertEqual(self.form(firmware=str(self.dir / 'no-firmware')).problems(), ['ui.missing_firmware'])

    def test_command(self):
        firmware = self.dir / 'firmware'
        firmware.mkdir()
        cmd = self.form(firmware=str(firmware)).command('py.exe', root=ROOT, temp=self.dir / 't', verify_hashes=True)
        self.assertEqual(cmd[:3], ['py.exe', '-m', 'installer'])
        for flag in ('--base', '--update', '--keys', '--firmware', '--lang', '--dest', '--root', '--temp', '--verify'):
            self.assertIn(flag, cmd)
        self.assertEqual(cmd[cmd.index('--firmware') + 1], str(firmware))
        self.assertEqual(cmd[cmd.index('--lang') + 1], 'en-US')

    def test_installed_folder_needs_only_itself(self):
        out = self.dir / 'out'
        statefile.save(self._mkdir(out), statefile.empty('r0') | {'lang': 'ru'})
        form = Form(dest=str(out))
        self.assertTrue(form.update_mode())
        self.assertEqual(form.problems(), [])
        cmd = form.command('py.exe')
        self.assertEqual(cmd, ['py.exe', '-m', 'installer', '--dest', str(out)])

    def test_installed_folder_still_checks_given_files(self):
        out = self.dir / 'out'
        statefile.save(self._mkdir(out), statefile.empty('r0'))
        self.assertEqual(Form(dest=str(out), base=str(self.dir / 'no.nsp')).problems(), ['ui.missing_base'])

    def test_broken_state_is_a_new_install(self):
        out = self._mkdir(self.dir / 'out')
        (out / statefile.NAME).write_text('{nope', encoding='utf-8')
        self.assertFalse(Form(dest=str(out)).update_mode())

    def test_malformed_state_does_not_crash_form_validation(self):
        out = self._mkdir(self.dir / 'out')
        for fields in ({'format': '1'}, {'format': None}, {'inputs': [1]}, {'steps': {'compile': 'done'}},
                       {'lang': {}}):
            with self.subTest(fields=fields):
                (out / statefile.NAME).write_text(json.dumps(statefile.empty('r0') | fields), encoding='utf-8')
                form = Form(dest=str(out))
                self.assertIsNone(form.installed_state())
                self.assertFalse(form.update_mode())
                self.assertEqual(form.problems(), ['ui.need_base', 'ui.need_update', 'ui.need_keys', 'ui.need_lang'])

    @staticmethod
    def _mkdir(path):
        path.mkdir(parents=True, exist_ok=True)
        return path


class DriverHelpTest(unittest.TestCase):
    def test_driver_errors_offer_the_vendor_pages(self):
        from installer import guilogic
        for id in ('check.vulkan_missing', 'check.vulkan_no_device', 'check.vulkan_too_old',
                   'check.vulkan_crash', 'check.gpu_requirements'):
            self.assertTrue(guilogic.driver_help((id, {}, 'check')), id)
        for error in (None, ('check.disk_space', {}, 'check'), ('compile.failed', {}, 'compile'),
                      ('check.vulkan_layer_crash', {}, 'check'), ('check.vulkan_layers_crash', {}, 'check')):
            self.assertFalse(guilogic.driver_help(error), error)

    def test_every_page_is_a_vendor_https_page(self):
        from installer import guilogic
        self.assertEqual([v for v, _ in guilogic.DRIVER_PAGES], ['NVIDIA', 'AMD', 'Intel'])
        for vendor, url in guilogic.DRIVER_PAGES:
            self.assertTrue(url.startswith(f'https://www.{vendor.lower()}.com/'), url)


class CatalogTest(unittest.TestCase):
    def test_every_language_covers_english_with_the_same_placeholders(self):
        en = Catalog('en').english
        for lang in UI_LANGUAGES[1:]:
            with self.subTest(lang=lang):
                other = Catalog(lang).texts
                self.assertEqual(sorted(set(en) - set(other)), [])
                self.assertEqual(sorted(set(other) - set(en)), [])
                holes = [k for k in en
                         if sorted(re.findall(r'\{\w+\}', en[k])) != sorted(re.findall(r'\{\w+\}', other[k]))]
                self.assertEqual(holes, [])

    def test_language_names_tell_the_codes_apart(self):
        # gui.App.selected_lang maps the shown name back to its code across every window language
        names = {}
        for lang in UI_LANGUAGES:
            cat = Catalog(lang)
            for id in cat.english:
                if id.startswith('lang.'):
                    names.setdefault(cat(id), set()).add(id)
        self.assertEqual({n: ids for n, ids in names.items() if len(ids) > 1}, {})
        self.assertEqual(sorted(UI_LANGUAGE_LABELS), sorted(UI_LANGUAGES))

    def test_every_id_the_window_uses_exists(self):
        cat = Catalog('en')
        ids = ['ui.' + n for n in ('title', 'start', 'cancel', 'open_folder', 'notice', 'space_one', 'space_two',
                                   'process_died', 'result_ok', 'result_failed', 'result_cancelled')]
        ids += [f'step.{s}' for s in ('check', 'fonts', 'extract', 'lift', 'compile', 'prepare', 'cleanup')]
        ids += ['ui.state_' + n for n in ('started', 'done', 'skipped', 'pending', 'running', 'failed')]
        for lang in UI_LANGUAGES:
            cat.set_language(lang)
            self.assertEqual(cat.lang, lang)
            self.assertEqual([i for i in ids if not cat.has(i)], [])

    def test_codes_become_names(self):
        for lang, korean in (('en', 'Korean'), ('ru', 'Корейский'), ('pt-BR', 'Coreano'), ('zh-Hans', '韩语'),
                             ('de', 'Koreanisch'), ('fr', 'Coréen'), ('es', 'Coreano'), ('it', 'Coreano'),
                             ('nl', 'Koreaans'), ('ja', '韓国語'), ('ko', '한국어')):
            cat = Catalog(lang)
            self.assertIn(korean, cat('warn.lang_needs_fonts', lang='ko'))
            self.assertNotIn(' ko ', cat('warn.lang_needs_fonts', lang='ko'))
            self.assertNotIn('extract', cat('state.output_changed', step='extract'))
            for word in ('base', 'update', 'keys'):
                self.assertIn(cat('param.input.' + word), cat('check.keys_wrong', input=word))
            self.assertNotIn('en-US', cat('check.lang_unknown', lang='xx', known='ja, en-US'))
        self.assertEqual(Catalog('en')('check.lang_unknown', lang='xx', known='ja, en-US'),
                         "Unknown language 'xx'. Known: Japanese, English (US).")

    def test_fallback_and_params(self):
        cat = Catalog('ru')
        self.assertIn('36.4', cat('ui.log_space', need='36.4', free='1.0'))
        self.assertEqual(cat('no.such.id'), 'no.such.id')
        self.assertIn('a, b', cat('check.release_incomplete', paths=['a', 'b']))
        cat.set_language('xx')   # unknown language falls back to English
        self.assertEqual(cat.lang, 'en')

    def test_describe_and_amount(self):
        cat = Catalog('en')
        self.assertEqual(amount(cat, 6e9, 16e9, 'bytes'), '6.0 / 16.0 GB')
        self.assertEqual(amount(cat, 1, 9, 'shaders'), '1 / 9 shaders')
        self.assertEqual(amount(cat, 1, 9, 'widgets'), '1 / 9 widgets')
        line = describe_event(cat, {'type': 'step', 'step': 'check', 'state': 'done', 'seconds': 1.5})
        self.assertIn('1.5 s', line)
        self.assertEqual(describe_event(cat, {'type': 'start'}), '')

    def test_windows_language_is_a_known_value(self):
        self.assertIn(windows_ui_language(), UI_LANGUAGES)

    def test_windows_langid_picks_the_window_language(self):
        for langid, lang in ((0x0419, 'ru'), (0x0819, 'ru'), (0x0416, 'pt-BR'), (0x0816, 'en'),
                             (0x0804, 'zh-Hans'), (0x1004, 'zh-Hans'),
                             (0x0404, 'zh-Hans'), (0x0c04, 'zh-Hans'), (0x1404, 'zh-Hans'), (0x0409, 'en'),
                             (0x0407, 'de'), (0x0c07, 'de'), (0x040c, 'fr'), (0x0c0c, 'fr'), (0x0c0a, 'es'),
                             (0x080a, 'es'), (0x0410, 'it'), (0x0413, 'nl'), (0x0813, 'nl'), (0x0411, 'ja'),
                             (0x0412, 'ko'), (0x041d, 'en')):
            self.assertEqual(ui_language_for_langid(langid), lang, hex(langid))

    def test_chinese_window_starts_with_a_game_language_that_needs_no_shared_fonts(self):
        self.assertEqual(default_game_language('zh-Hans'), 'en-US')
        self.assertEqual(default_game_language('ru'), 'ru')
        self.assertEqual(default_game_language('ja'), 'ja')
        self.assertEqual(default_game_language('pt-BR'), 'pt-BR')
        self.assertEqual(default_game_language('ko'), 'en-US')

    def test_posix_locale_picks_the_window_language(self):
        for loc, lang in (('ru_RU.UTF-8', 'ru'), ('pt_BR.UTF-8', 'pt-BR'), ('pt_PT.UTF-8', 'en'),
                          ('zh_CN.UTF-8', 'zh-Hans'), ('zh_TW.UTF-8', 'zh-Hans'), ('zh_HK', 'zh-Hans'),
                          ('de_AT.UTF-8', 'de'), ('fr_CA', 'fr'), ('ja_JP.UTF-8', 'ja'), ('ko_KR.UTF-8', 'ko'),
                          ('fr@euro', 'fr'), ('de@euro', 'de'), ('zh@Hans', 'zh-Hans'), ('pt@BR', 'en'),
                          ('pt-Latn-BR', 'pt-BR'),
                          ('PT_latn_br', 'pt-BR'),
                          ('pt_BR.UTF-8', 'pt-BR'),
                          ('pt-BR-u-ca-gregory', 'pt-BR'),
                          ('pt-BR-x-pt', 'pt-BR'),
                          ('pt-Latn', 'en'),
                          ('pt-PT-u-rg-brzzzz', 'en'),
                          ('pt-u-rg-BR', 'en'),
                          ('pt-x-BR', 'en'),
                          ('pt_BRazil', 'en'),
                          ('pt_Latn_PT.UTF-8', 'en'),
                          ('nl', 'nl'), ('C.UTF-8', 'en'), ('', 'en'), ('sv_SE.UTF-8', 'en')):
            self.assertEqual(ui_language_for_locale(loc), lang, loc)


BREAK_CHILD = 'import time\nprint("ready", flush=True)\ntime.sleep(60)\n'


class CancelTest(unittest.TestCase):
    def test_ctrl_break_ends_the_process_group(self):
        p = Process([sys.executable, '-c', BREAK_CHILD])
        try:
            self.assertEqual(p.lines.get(timeout=20).strip(), 'ready')
            t0 = time.monotonic()
            p.cancel()
            code = None
            while code is None and time.monotonic() - t0 < 20:
                code = p.poll()
                time.sleep(0.05)
            self.assertIsNotNone(code, 'the child ignored Ctrl+Break')
            self.assertNotEqual(code, 0)
        finally:
            p.kill()


class DpiTest(unittest.TestCase):
    def test_px_follows_the_display_scale(self):
        scale = dpi.scale()
        self.assertGreaterEqual(scale, 1.0)
        self.assertEqual(dpi.px(0), 0)
        self.assertEqual(dpi.px(14), round(14 * scale))

    def test_px_at_the_scales_of_other_displays(self):
        """A 96 DPI runner cannot show the scaling: give px() the scales Windows reports at 125, 150 and 200%."""
        saved = dpi._scale
        try:
            for scale, pad, wrap in ((1.0, 14, 620), (1.25, 18, 775), (1.5, 21, 930), (2.0, 28, 1240)):
                dpi._scale = scale
                self.assertEqual((dpi.px(14), dpi.px(620)), (pad, wrap), scale)
        finally:
            dpi._scale = saved

    @unittest.skipUnless(os.name == 'nt', 'the awareness and the DPI Tk reads are Windows settings')
    def test_the_window_draws_at_the_display_scale(self):
        """A fresh process imports the window (which makes itself DPI aware) and starts Tk: the fonts must be sized for
        the display, not for 96 DPI, which is what Windows then stretched (the blurry window)."""
        try:
            import tkinter  # noqa: F401
        except ImportError:
            self.skipTest('no tkinter')
        code = ('import tkinter\n'
                'from installer import dpi, gui\n'
                'root = tkinter.Tk()\n'
                'print(dpi.awareness(), dpi.scale(), root.tk.call("tk", "scaling"), gui.PAD, gui.WRAP, '
                'root.winfo_screenwidth())\n'
                'root.destroy()\n')
        r = subprocess.run([sys.executable, '-c', code], cwd=ROOT, capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])
        awareness, scale, scaling, pad, wrap, width = r.stdout.split()
        self.assertGreaterEqual(int(awareness), 1)   # 1 system aware, 2 per-monitor aware
        # Tk's win/tkWinX.c TkWinDisplayChanged rounds the nominal screen width to whole millimetres.
        # Its generic/tkCmds.c ScalingCmd converts that width back to pixels per point, so a 120 DPI display
        # can report 120.118 DPI. Keep the exact comparison, accounting for that round trip.
        width_mm = int(25.4 * int(width) / (float(scale) * 96) + 0.5)
        expected_scaling = 25.4 * int(width) / (72 * width_mm)
        self.assertAlmostEqual(float(scaling), expected_scaling, places=6)
        self.assertEqual((int(pad), int(wrap)), (round(14 * float(scale)), round(620 * float(scale))))


class RecentTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.file = self.tmp / 'sub' / 'setup.json'
        old = os.environ.get(recent.ENV)
        os.environ[recent.ENV] = str(self.file)
        self.addCleanup(lambda: os.environ.pop(recent.ENV, None) if old is None else os.environ.update({recent.ENV: old}))
        self.dest = self.tmp / 'TotK'
        self.dest.mkdir()

    def test_override_is_honoured(self):
        self.assertEqual(recent.path(), self.file)

    def test_missing_file(self):
        self.assertEqual(recent.load(), {})

    def installed(self):
        (self.dest / statefile.NAME).write_text('{}', encoding='utf-8')

    def files(self):
        out = {}
        for name in ('base', 'update', 'keys'):
            f = self.tmp / (name + '.bin')
            f.write_text('x', encoding='utf-8')
            out[name] = str(f)
        fw = self.tmp / 'fw'
        fw.mkdir()
        out['firmware'] = str(fw)
        return out

    def write(self, **fields):
        self.file.parent.mkdir(parents=True, exist_ok=True)
        self.file.write_text(json.dumps(fields), encoding='utf-8')

    def test_folder_without_state(self):
        recent.save(self.dest)
        self.assertEqual(recent.load(), {})

    def test_round_trip(self):
        self.installed()
        src = self.files()
        recent.save(self.dest, src)
        want = {name: os.path.abspath(v) for name, v in src.items()}
        want['dest'] = os.path.abspath(self.dest)
        self.assertEqual(json.loads(self.file.read_text(encoding='utf-8')), {'format': 1, **want})
        self.assertEqual(recent.load(), want)
        self.assertFalse(self.file.with_name('setup.json.tmp').exists())

    def test_empty_field_keeps_saved_value(self):
        self.installed()
        src = self.files()
        recent.save(self.dest, src)
        recent.save(self.dest, {'base': '', 'update': '  ', 'keys': src['keys']})
        self.assertEqual(recent.load()['base'], os.path.abspath(src['base']))
        self.assertEqual(recent.load()['firmware'], os.path.abspath(src['firmware']))

    def test_missing_path_not_saved(self):
        self.installed()
        recent.save(self.dest, {'base': str(self.tmp / 'gone.xci'), 'firmware': str(self.tmp / 'nofw')})
        self.assertEqual(recent.load(), {'dest': os.path.abspath(self.dest)})
        self.assertNotIn('base', json.loads(self.file.read_text(encoding='utf-8')))

    def test_vanished_path_dropped_on_load(self):
        self.installed()
        src = self.files()
        recent.save(self.dest, src)
        os.remove(src['base'])
        self.assertNotIn('base', recent.load())
        self.assertIn('update', recent.load())

    def test_directory_as_file_dropped(self):
        self.installed()
        self.write(format=1, dest=str(self.dest), base=str(self.tmp), update=str(self.tmp), keys=str(self.tmp))
        self.assertEqual(recent.load(), {'dest': str(self.dest)})

    def test_file_as_firmware_dropped(self):
        self.installed()
        src = self.files()
        self.write(format=1, dest=str(self.dest), firmware=src['base'])
        self.assertEqual(recent.load(), {'dest': str(self.dest)})

    def test_dest_file_dropped(self):
        f = self.tmp / 'afile'
        f.write_text('x', encoding='utf-8')
        self.write(format=1, dest=str(f))
        self.assertEqual(recent.load(), {})

    def test_bad_values_dropped(self):
        self.installed()
        src = self.files()
        self.write(format=1, dest=str(self.dest), base=5, update='', keys='rel/prod.keys', firmware=['x'])
        self.assertEqual(recent.load(), {'dest': str(self.dest)})
        self.write(format=1, dest=str(self.dest), base=src['base'] + '\0x', update=None, keys=True)
        self.assertEqual(recent.load(), {'dest': str(self.dest)})
        self.write(format=1, dest='relative/dir')
        self.assertEqual(recent.load(), {})

    def test_stat_errors_dropped(self):
        self.installed()
        src = self.files()
        self.write(format=1, dest=str(self.dest), base=src['base'])
        for exc in (OSError('share gone'), ValueError('embedded null byte')):
            with unittest.mock.patch.object(Path, 'is_file', side_effect=exc):
                self.assertEqual(recent.load(), {})

    def test_old_dest_only_format(self):
        self.installed()
        self.write(format=0, dest=str(self.dest))
        self.assertEqual(recent.load(), {'dest': str(self.dest)})

    def test_garbage_file(self):
        self.file.parent.mkdir()
        for text in ('not json', '[]', '{"dest": 5}', '{"format": 1}'):
            self.file.write_text(text, encoding='utf-8')
            self.assertEqual(recent.load(), {}, text)

    @unittest.skipIf(gui is None, 'no tkinter')
    def test_blocking_load_leaves_fields_empty(self):
        with unittest.mock.patch.object(recent, 'load', side_effect=lambda: time.sleep(5) or {'dest': 'x'}):
            start = time.monotonic()
            self.assertEqual(gui.load_recent(0.3), {})
            self.assertLess(time.monotonic() - start, 2)

    @unittest.skipIf(gui is None, 'no tkinter')
    def test_fast_load_is_returned(self):
        with unittest.mock.patch.object(recent, 'load', return_value={'dest': 'x'}):
            self.assertEqual(gui.load_recent(), {'dest': 'x'})


@unittest.skipIf(gui is None, 'no tkinter')
class SelfUpdateTest(unittest.TestCase):
    def test_wait_for_game_exit(self):
        self.assertFalse(gui.game_exited(os.getpid(), 0))
        with subprocess.Popen([sys.executable, '-c', 'pass']) as child:
            self.assertTrue(gui.game_exited(child.pid))
        self.assertTrue(gui.game_exited(child.pid))

    @unittest.mock.patch('installer.gui.App.start_game')
    @unittest.mock.patch('installer.gui.App.begin')
    def test_update_target_retry_and_restart(self, begin, start_game):
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / 'Game folder'
            dest.mkdir()
            statefile.save(dest, statefile.empty('old'))
            other = Path(tmp) / 'other'
            other.mkdir()
            statefile.save(other, statefile.empty('other'))
            with unittest.mock.patch.dict(os.environ, {recent.ENV: str(Path(tmp) / 'recent.json')}):
                recent.save(other, {'firmware': str(other)})
                gui.fix_tcl_paths()
                root = gui.tk.Tk()
                self.addCleanup(root.destroy)
                app = gui.App(root, 'en', layouts.dev_layout(ROOT), self_update=dest)
                begin.assert_called_once()
                command = begin.call_args.args[0]
                self.assertEqual(command[command.index('--dest') + 1], str(dest))
                self.assertNotIn('--firmware', command)
                self.assertNotIn('--dlss', command)
                self.assertNotIn('--fsr', command)
                app.model.apply({'type': 'error', 'id': 'check.inputs_needed'})
                app.process = SimpleNamespace(lines=queue.Queue(), poll=lambda: 1)
                app.poll()
                start_game.assert_not_called()
                self.assertEqual(app.screen, 'form')
                self.assertEqual(app.form_error.cget('text'), app.cat('check.inputs_needed'))
                app.model = Model()
                app.model.result = 'ok'
                app.process = SimpleNamespace(lines=queue.Queue(), poll=lambda: 0)
                app.poll()
                start_game.assert_called_once()


@unittest.skipIf(gui is None, 'no tkinter')
class SmallScreenTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = unittest.mock.patch.dict(os.environ, {recent.ENV: str(Path(self.tmp.name) / 'recent.json')})
        env.start()
        self.addCleanup(env.stop)
        gui.fix_tcl_paths()
        self.root = gui.tk.Tk()
        self.addCleanup(self.root.destroy)
        self.root.tk.call('tk', 'scaling', 2.0)
        for name, value in (('winfo_screenheight', 700), ('winfo_screenwidth', 1200)):
            mock = unittest.mock.patch.object(self.root, name, return_value=value)
            mock.start()
            self.addCleanup(mock.stop)
        self.app = gui.App(self.root, 'en', layouts.dev_layout(ROOT))
        self.root.update()

    def test_language_prefill_follows_destination_until_manually_selected(self):
        app = self.app
        installed = Path(self.tmp.name) / 'installed'
        installed.mkdir()
        statefile.save(installed, statefile.empty('old') | {'lang': 'de'})
        fresh = Path(self.tmp.name) / 'fresh'
        app.vars['dest'].set(str(installed))
        self.assertEqual(app.selected_lang(), 'de')
        app.vars['dest'].set(str(fresh))
        self.assertEqual(app.selected_lang(), 'en-US')

        app.lang_box.set(app.lang_label('pt-BR'))
        app.lang_box.event_generate('<<ComboboxSelected>>')
        app.vars['dest'].set(str(installed))
        self.assertEqual(app.selected_lang(), 'pt-BR')
        app.vars['dest'].set(str(fresh))
        self.assertEqual(app.selected_lang(), 'pt-BR')

    def assert_start_visible(self):
        self.assertLessEqual(self.root.winfo_height(), 700)
        bottom = self.app.start_button.winfo_rooty() + self.app.start_button.winfo_height()
        self.assertLessEqual(bottom, self.root.winfo_rooty() + self.root.winfo_height())

    @unittest.skipUnless(os.name == 'nt' or sys.platform == 'linux', 'Windows or Linux shortcuts')
    @unittest.mock.patch('installer.shortcuts.create_shortcuts', return_value=[])
    def test_shortcuts_after_install(self, create):
        app = self.app
        self.assertTrue(app.desktop_var.get())
        for result, desktop in [('failed', True), ('cancelled', True), ('ok', False), ('ok', True)]:
            create.reset_mock()
            app.desktop_var.set(desktop)
            app.model.dest = self.tmp.name
            app.model.result = result
            app.process = SimpleNamespace(lines=queue.Queue(), poll=lambda: 0 if result == 'ok' else 1)
            app.poll()
            if result == 'ok':
                create.assert_called_once_with(Path(self.tmp.name), start_menu=True, desktop=desktop)
            else:
                create.assert_not_called()

    def test_form_fits_a_small_screen_with_large_fonts(self):
        self.assert_start_visible()
        self.app.toggle_details()
        self.root.update()
        self.assert_start_visible()

    def test_expanded_details_are_reachable_without_moving_start(self):
        self.app.toggle_details()
        self.root.update()
        self.assert_start_visible()
        start_y = self.app.start_button.winfo_rooty()
        canvas = self.app.scroll_areas['form'].canvas
        canvas.yview_moveto(1)
        self.root.update()
        bottom = self.app.details.winfo_rooty() + self.app.details.winfo_height()
        self.assertLessEqual(bottom, canvas.winfo_rooty() + canvas.winfo_height() + 1)
        self.assertEqual(self.app.start_button.winfo_rooty(), start_y)
        view = canvas.yview()
        self.app.fit()   # progress polling must not reset the user's scroll position
        self.root.update()
        self.assertEqual(canvas.yview(), view)
        self.app.lang_box.focus_force()
        self.root.update()
        self.assertGreaterEqual(self.app.lang_box.winfo_rooty(), canvas.winfo_rooty())
        self.assertLessEqual(self.app.lang_box.winfo_rooty() + self.app.lang_box.winfo_height(),
                             canvas.winfo_rooty() + canvas.winfo_height())

    def test_mouse_wheel_and_linux_buttons_scroll_the_content(self):
        self.app.toggle_details()
        self.root.update()
        canvas = self.app.scroll_areas['form'].canvas
        canvas.yview_moveto(0)
        canvas.event_generate('<MouseWheel>', delta=-120)
        self.root.update()
        self.assertGreater(canvas.yview()[0], 0)
        canvas.event_generate('<MouseWheel>', delta=120)
        self.root.update()
        self.assertEqual(canvas.yview()[0], 0)
        self.assert_start_visible()

        if sys.platform.startswith('linux') and gui.tk.TkVersion >= 9:
            # The old wheel bindings must leave side buttons available to later handlers.
            seen = []
            for button in ('<Button-4>', '<Button-5>'):
                self.root.bind(button, lambda e: seen.append(e.num), add='+')
                canvas.event_generate(button)
            self.root.update()
            self.assertEqual(len(seen), 2)
            self.assertEqual(canvas.yview()[0], 0)
        elif sys.platform.startswith('linux'):
            canvas.event_generate('<Button-5>')
            self.root.update()
            self.assertGreater(canvas.yview()[0], 0)
            canvas.event_generate('<Button-4>')
            self.root.update()
            self.assertEqual(canvas.yview()[0], 0)
        else:
            self.app.scroll_areas['form'].wheel(SimpleNamespace(widget=canvas, num=5, delta=0))
            self.root.update()
            self.assertGreater(canvas.yview()[0], 0)
        self.assert_start_visible()

    def test_content_that_fits_needs_no_scrollbar(self):
        with unittest.mock.patch.object(self.root, 'winfo_screenheight', return_value=2000):
            self.app.fit(shrink=True)
            self.root.update()
        area = self.app.scroll_areas['form']
        self.assertFalse(area.scrollbar.winfo_manager())
        self.assertEqual(area.canvas.yview(), (0.0, 1.0))

    @unittest.mock.patch('installer.gui.webbrowser.open')
    def test_driver_pages_follow_the_error_and_open_only_on_click(self, launch):
        app = self.app
        app.model.result = 'failed'
        app.model.error = ('check.vulkan_crash', {'code': '0xC0000005'}, 'check')
        app.refresh_finish()
        app.show('finish')
        self.root.update()
        launch.assert_not_called()
        buttons = app.driver_frame.winfo_children()
        self.assertEqual(len(buttons), len(gui.DRIVER_PAGES))
        for button, (vendor, url) in zip(buttons, gui.DRIVER_PAGES):
            self.assertEqual(button.cget('text'), vendor)
            self.assertTrue(button.winfo_ismapped())
            button.invoke()
            launch.assert_called_once_with(url)
            launch.reset_mock()
        app.model.error = ('check.vulkan_layer_crash',
                           {'code': '0xC0000005', 'layers': 'overlay', 'disable': 'overlay'}, 'check')
        app.refresh_finish()
        self.root.update()
        self.assertFalse(app.driver_frame.winfo_ismapped())
        launch.assert_not_called()

    def test_driver_buttons_are_reachable_after_long_device_details(self):
        app = self.app
        app.model.result = 'failed'
        app.model.error = ('check.vulkan_too_old', {'devices': 'Old graphics card (1.2)\n' * 40}, 'check')
        app.refresh_finish()
        app.show('finish')
        self.root.update()
        area = app.scroll_areas['finish']
        button = app.driver_frame.winfo_children()[-1]
        self.assertTrue(area.contains(button))
        # Deliver the same event even on desktops where the test cannot take keyboard focus.
        button.event_generate('<FocusIn>')
        self.root.update()
        top = app.driver_frame.winfo_y() + button.winfo_y()
        visible = area.canvas.canvasy(0)
        self.assertGreaterEqual(top, visible)
        self.assertLessEqual(top + button.winfo_height(), visible + area.canvas.winfo_height() + 1)

    def test_progress_and_finish_actions_stay_visible_with_long_content(self):
        self.app.phase_label.configure(text='Long progress detail\n' * 40)
        self.app.show('run')
        self.root.update()
        self.assertLessEqual(self.root.winfo_height(), 700)
        self.assertLessEqual(self.app.cancel_button.winfo_rooty() + self.app.cancel_button.winfo_height(),
                             self.root.winfo_rooty() + self.root.winfo_height())
        self.app.finish_text.configure(text='Long finish detail\n' * 40)
        self.app.show('finish')
        self.root.update()
        close = next(w for w, _, id, _ in self.app.bound if id == 'ui.close')
        self.assertLessEqual(self.root.winfo_height(), 700)
        self.assertLessEqual(close.winfo_rooty() + close.winfo_height(),
                             self.root.winfo_rooty() + self.root.winfo_height())


class FakeVar:
    def __init__(self, value=''):
        self.value = value

    def get(self):
        return self.value

    def set(self, value):
        self.value = value


@unittest.skipIf(gui is None, 'no tkinter')
class PrefillTest(unittest.TestCase):
    """App.match_prefill on a stand-in object: no window needed."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.update = self.tmp / 'totk-1.4.3.nsp'
        self.update.write_bytes(b'x' * 10)
        self.base = self.tmp / 'totk.xci'
        self.base.write_bytes(b'y' * 20)
        self.app = SimpleNamespace(vars={n: FakeVar() for n in ('base', 'update')}, touched=set(),
                                   recorded={'base': str(self.base), 'update': str(self.update)})
        self.app.set_prefill = lambda name, value: self.app.vars[name].set(value)
        for name, value in self.app.recorded.items():
            self.app.vars[name].set(value)

    def state(self, update_name, update_size, base_size=20):
        return {'inputs': {'base': {'name': 'totk.xci', 'size': base_size},
                           'update': {'name': update_name, 'size': update_size}}}

    def shown(self):
        return {n: v.get() for n, v in self.app.vars.items()}

    def test_same_install_keeps(self):
        gui.App.match_prefill(self.app, self.state('totk-1.4.3.nsp', 10))
        self.assertEqual(self.shown(), {'base': str(self.base), 'update': str(self.update)})

    def test_self_update_rejects_replaced_input(self):
        self.app.self_update = self.tmp
        state = self.state(self.update.name, 10)
        state['inputs']['base']['mtime_ns'] = self.base.stat().st_mtime_ns
        state['inputs']['update']['mtime_ns'] = self.update.stat().st_mtime_ns - 1
        gui.App.match_prefill(self.app, state)
        self.assertEqual(self.shown(), {'base': str(self.base), 'update': ''})

    def test_other_install_clears_and_restores(self):
        gui.App.match_prefill(self.app, self.state('totk-1.2.1.nsp', 10))
        self.assertEqual(self.shown(), {'base': str(self.base), 'update': ''})
        gui.App.match_prefill(self.app, self.state('totk-1.4.3.nsp', 99))   # same name, other size
        self.assertEqual(self.shown()['update'], '')
        gui.App.match_prefill(self.app, self.state('totk-1.4.3.nsp', 10))
        self.assertEqual(self.shown()['update'], str(self.update))

    def test_install_without_recorded_inputs_clears(self):
        gui.App.match_prefill(self.app, {'inputs': {}})
        self.assertEqual(self.shown(), {'base': '', 'update': ''})

    def test_user_picked_field_survives(self):
        self.app.vars['update'].set('C:/mine/other.nsp')
        self.app.touched.add('update')
        gui.App.match_prefill(self.app, self.state('totk-1.2.1.nsp', 10, base_size=1))
        self.assertEqual(self.shown(), {'base': '', 'update': 'C:/mine/other.nsp'})

    def test_fresh_install_keeps(self):
        gui.App.match_prefill(self.app, None)
        self.assertEqual(self.shown(), {'base': str(self.base), 'update': str(self.update)})

    def test_vanished_file_clears(self):
        self.update.unlink()
        gui.App.match_prefill(self.app, self.state('totk-1.4.3.nsp', 10))
        self.assertEqual(self.shown()['update'], '')


class SmokeTest(unittest.TestCase):
    def test_every_screen_in_both_languages(self):
        try:
            import tkinter  # noqa: F401
        except ImportError:
            self.skipTest('no tkinter')
        r = subprocess.run([sys.executable, '-m', 'installer.gui', '--selftest'], cwd=ROOT, timeout=120,
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr[-2000:])


def make_fixture():
    """build/inst-gui/e2e-install: links to install-test (see the module docstring), with the step keys of the state
    set to the ones this checkout computes, so the install counts as current for it."""
    if not (FIXTURE / statefile.NAME).is_file():
        shutil.rmtree(FIXTURE, ignore_errors=True)
        for folder, _dirs, files in os.walk(INSTALLED):
            target = FIXTURE / Path(folder).relative_to(INSTALLED)
            target.mkdir(parents=True, exist_ok=True)
            for name in files:
                src, dst = Path(folder) / name, target / name
                if name in COPIED and target == FIXTURE:
                    shutil.copy2(src, dst)
                else:
                    os.link(src, dst)
    layout = layouts.find(ROOT)
    state = statefile.load(FIXTURE)
    options = SimpleNamespace(base=None, update=None, keys=None, lang=None)
    ctx = Context(layout, FIXTURE, ROOT / 'build' / 'inst-gui' / 'e2e-temp', Reporter(out=io.StringIO()), options, state=state)
    ctx.steps = all_steps()
    ctx.plan()
    # An install made before the fonts step has no record for it: record it as current when its output is (the
    # languages that need the fonts have them in shared-fonts/).
    if Fonts().current(ctx, {}):
        state['steps'].setdefault('fonts', {'release': state.get('release', ''), 'key': ctx.keys['fonts']})
    for step_id, record in state['steps'].items():
        record['key'] = ctx.keys[step_id]
    statefile.save(FIXTURE, state)
    return FIXTURE


@unittest.skipUnless((INSTALLED / statefile.NAME).is_file(), 'build/install-test is absent')
class EndToEndTest(unittest.TestCase):
    @staticmethod
    def run_cli(form, temp, tries=1):
        """Runs the CLI in --verify mode through Process, up to `tries` times while the RomFS hash reads wrong."""
        for attempt in range(tries):
            p = Process(form.command(sys.executable, root=ROOT, temp=temp, verify_hashes=True), cwd=ROOT)
            model, stray = Model(), []
            t0, code = time.monotonic(), None
            while code is None and time.monotonic() - t0 < 600:
                try:
                    line = p.lines.get(timeout=0.2)
                except queue.Empty:
                    line = ''
                if line:
                    event = parse_line(line)
                    if event:
                        model.apply(event)
                    elif line.strip():
                        stray.append(line)
                code = p.poll()
            p.kill()
            model.finish(code)
            if not any(w[0] == 'state.output_changed' for w in model.warnings):
                break
        return code, model, stray, time.monotonic() - t0

    def test_verify_run_skips_every_step(self):
        form = Form(dest=str(make_fixture()))
        self.assertTrue(form.update_mode())
        code, model, stray, elapsed = self.run_cli(form, ROOT / 'build' / 'inst-gui' / 'e2e-temp', tries=3)
        print(f'\nend-to-end: exit {code}, result {model.result}, {elapsed:.1f} s, states {model.states}')
        if any(w[0] == 'state.output_changed' for w in model.warnings):
            self.skipTest('the RomFS hash read wrong three times (page cache of the faulty RAM, see the module docstring)')
        self.assertEqual(code, 0, stray[-5:] or model.error)
        self.assertEqual(model.result, 'ok')
        self.assertIn(model.mode, ('resume', 'update'))
        self.assertEqual({s: model.states[s] for s in model.steps if s not in ('check', 'cleanup')},
                         {s: SKIPPED for s in model.steps if s not in ('check', 'cleanup')})
        self.assertIsNotNone(model.space)
        self.assertEqual(stray, [])

    def test_cancel_during_the_check(self):
        cmd = Form(dest=str(make_fixture())).command(sys.executable, root=ROOT, temp=ROOT / 'build' / 'inst-gui' / 'e2e-temp',
                                                     verify_hashes=True)
        p = Process(cmd, cwd=ROOT)
        model, t0, code, cancelled = Model(), time.monotonic(), None, False
        while code is None and time.monotonic() - t0 < 120:
            try:
                event = parse_line(p.lines.get(timeout=0.2))
            except queue.Empty:
                event = None
            if event:
                model.apply(event)
                if event.get('phase') == 'verify_romfs' and not cancelled:
                    cancelled = True
                    p.cancel()
            code = p.poll()
        p.kill()
        model.finish(code)
        self.assertTrue(cancelled)
        self.assertEqual((code, model.result), (3, 'cancelled'))
        self.assertIsNone(model.error)


if __name__ == '__main__':
    unittest.main(verbosity=2)
