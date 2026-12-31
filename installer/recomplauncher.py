"""RecompLauncher's setup step: python -m installer.recomplauncher --launcher-prepare [--base=FILE] [--update=FILE]
                                                                   [--keys=FILE] [--firmware=DIR] [--dlss] [--fsr]

RecompLauncher (recomplauncher.com) unpacks a release into its game folder, reads recomplauncher.json at the top of it
and runs this module once per release, with no window and nothing to answer (docs/installer.md, "RecompLauncher"). It
runs the command-line setup (installer/cli.py) on <release>/game and turns its JSON events into the launcher's protocol:

    progress <0..1> <text>      overall share done and what runs now, at most one line per PROGRESS_EVERY
    wrong-input <id> <reason>   a game file, the keys or the firmware folder the setup refused; <id> is the input's id
                                in recomplauncher.json (INPUT_IDS)
    any other line              warnings and the error, in English; the launcher shows the last ten lines on a failure

Exit code: the setup's own (0 done, 1 failed, 2 bad command line, 3 cancelled).

The launcher passes each picked file as one argument (--base=FILE) and leaves out the argument of a file the player did
not pick, so an update run (the game folder already holds totk-install.json) works without the game files. The game
language is the `lang` of the game's totk.ini, which the launcher's Language setting writes; without one, the recorded
language of an earlier install, else the system's (guilogic.default_game_language), as the setup window starts with.
"""
import argparse
import json
import os
import subprocess
import sys
import time
from pathlib import Path

from . import ini
from .events import load_catalog, render
from .guilogic import default_game_language, windows_ui_language

GAME_DIR = 'game'   # the install folder inside the release folder; recomplauncher.json names the same one
PROGRESS_EVERY = 1.0   # seconds between two progress lines of one phase

# Rough share of a first install's time per step, measured on a 12-core PC: the compile and the shader preparation
# dominate. A step the plan skips counts as done.
WEIGHTS = {'check': 2, 'kit': 1, 'fonts': 1, 'extract': 20, 'lift': 12, 'compile': 30, 'prepare': 28,
           'pc_prompts': 2, 'shapes': 2, 'dlss': 1, 'fsr': 1, 'renhdrum': 1, 'cleanup': 1}

# The setup's input names (the `input` parameter of its check errors) -> the input ids in recomplauncher.json
INPUT_IDS = {'base': 'game', 'update': 'update', 'keys': 'keys'}
# Errors about one input that carry no `input` parameter
ERROR_INPUTS = {
    'check.keys_unreadable': 'keys', 'check.keys_no_header_key': 'keys', 'check.fonts_keys_needed': 'keys',
    'check.base_not_totk': 'game', 'check.base_is_update': 'game', 'check.base_combined': 'game',
    'check.base_wrong_version': 'game',
    'check.update_not_nsp': 'update', 'check.update_is_base': 'update', 'check.update_not_totk': 'update',
    'check.update_wrong_version': 'update',
    'check.firmware_missing': 'firmware', 'check.firmware_empty': 'firmware',
}


def wrong_input(error):
    """The recomplauncher.json input id an error event refuses, or None when it is not about one input."""
    id_ = error.get('id', '')
    if id_ in ERROR_INPUTS:
        return ERROR_INPUTS[id_]
    if id_.startswith('check.'):
        return INPUT_IDS.get((error.get('params') or {}).get('input'))
    return None


def game_language(dest):
    """--lang for this run: the totk.ini choice, else None on an installed folder (the setup keeps the recorded one),
    else the system's."""
    lang = ini.read_language(dest, automatic=True)
    # An unsupported INI value must not become an explicit --lang on update. Let setup use its recorded fallback.
    if lang not in ini.LANGUAGE_CHOICES and (Path(dest) / 'totk-install.json').is_file():
        return None
    return lang or default_game_language(windows_ui_language())


class Translator:
    """Setup events in, launcher lines out (write). The overall share adds the weights of the steps the plan runs."""

    def __init__(self, write, catalog=None, clock=time.monotonic):
        self.write = write
        self.catalog = catalog if catalog is not None else load_catalog()
        self.clock = clock
        self.weights = dict(WEIGHTS)
        self.total = sum(self.weights.values())
        self.done = 0.0          # weight of the finished and skipped steps
        self.step = None         # the step that runs
        self.share = 0.0         # the share of the running step done, 0..1
        self.text = ''
        self.last = None         # (time, text) of the last progress line

    def fraction(self):
        if self.total <= 0:
            return 0.0
        running = self.weights.get(self.step, 0) * self.share if self.step else 0
        return max(0.0, min(1.0, (self.done + running) / self.total))

    def progress(self, force=False):
        now = self.clock()
        if not force and self.last and self.last[1] == self.text and now - self.last[0] < PROGRESS_EVERY:
            return
        self.last = (now, self.text)
        self.write(f'progress {self.fraction():.3f} {self.text}'.rstrip())

    def event(self, e):
        kind = e.get('type')
        if kind == 'start':
            for s in e.get('steps', []):
                self.weights.setdefault(s, 1)
            self.weights = {s: self.weights[s] for s in e.get('steps', self.weights)}
            self.total = sum(self.weights.values())
        elif kind == 'plan':
            run = set(e.get('run', []))
            self.weights = {s: w for s, w in self.weights.items() if s in run}
            self.total = sum(self.weights.values())
        elif kind == 'step':
            state = e.get('state')
            if state == 'started':
                self.step, self.share = e['step'], 0.0
                self.text = render(self.catalog, 'step.' + e['step'])
                self.progress(force=True)
            elif state == 'done' and e.get('step') == self.step:
                self.done += self.weights.get(self.step, 0)
                self.step, self.share = None, 0.0
        elif kind == 'progress':
            if e.get('step') != self.step:
                return
            self.text = render(self.catalog, f'phase.{e["step"]}.{e["phase"]}')
            if e.get('total'):
                self.share = max(self.share, min(1.0, e.get('done', 0) / e['total']))
            self.progress()
        elif kind == 'warning':
            self.write(render(self.catalog, e.get('id', ''), e.get('params')))
        elif kind == 'error':
            text = render(self.catalog, e.get('id', ''), e.get('params'))
            self.write(text)
            which = wrong_input(e)
            if which:
                self.write(f'wrong-input {which} {text}')
        elif kind == 'end':
            if e.get('result') == 'ok':
                self.done, self.step, self.text = self.total, None, render(self.catalog, 'ui.result_ok')
                self.progress(force=True)


def setup_command(args, root, dest):
    """The command-line setup's argv for this run."""
    command = [sys.executable, '-m', 'installer', '--root', str(root), '--dest', str(dest)]
    for flag in ('base', 'update', 'keys', 'firmware'):
        value = getattr(args, flag)
        if value:
            command += [f'--{flag}', value]
    lang = game_language(dest)
    if lang:
        command += ['--lang', lang]
    command += [flag for flag in ('--dlss', '--fsr', '--renhdrum') if getattr(args, flag[2:], False)]
    return command


def write_line(text):
    sys.stdout.write(text + '\n')
    sys.stdout.flush()


def prepare(args):
    root = Path(__file__).resolve().parent.parent
    dest = root / GAME_DIR
    command = setup_command(args, root, dest)
    translator = Translator(write_line)
    # No --temp: the setup's temp folder stays in the game folder (layout.TEMP_IN_DEST), not in the launcher's per-run
    # TEMP, because the rebuild for code mods keeps working in it after the launcher's folder is gone.
    env = {**os.environ, 'PYTHONIOENCODING': 'utf-8'}
    proc = subprocess.Popen(command, cwd=root, env=env, stdout=subprocess.PIPE, stdin=subprocess.DEVNULL,
                            encoding='utf-8', errors='replace')
    try:
        for line in proc.stdout:
            line = line.strip()
            if not line:
                continue
            try:
                event = json.loads(line)
            except ValueError:
                write_line(line)
                continue
            translator.event(event)
        return proc.wait()
    except KeyboardInterrupt:
        proc.terminate()
        return proc.wait()


def main(argv=None):
    ap = argparse.ArgumentParser(prog='python -m installer.recomplauncher', description=__doc__.splitlines()[0])
    ap.add_argument('--launcher-prepare', action='store_true', required=True,
                    help='run the setup on the game folder inside this release folder')
    ap.add_argument('--base', help='base game, XCI or NSP (or NSZ, XCZ)')
    ap.add_argument('--update', help='the update NSP or NSZ')
    ap.add_argument('--keys', help='prod.keys')
    ap.add_argument('--firmware', help='Switch firmware folder, for Chinese and Korean text')
    ap.add_argument('--dlss', action='store_true', help="download NVIDIA's DLSS library")
    ap.add_argument('--fsr', action='store_true', help="download AMD's FSR 4 libraries")
    ap.add_argument('--renhdrum', action='store_true', help='download RenHDrum 0.9.1 HD Rumble library')
    args = ap.parse_args(argv)
    sys.stdout.reconfigure(encoding='utf-8')   # the launcher reads UTF-8; a Windows console code page would not be
    return prepare(args)


if __name__ == '__main__':
    sys.exit(main())
