"""The AppImage entry runs the bundled RomFS patch generator for the game (issue 1451).

A Linux AppImage install's build-cache/rebuild.txt names the AppImage file, so the game (runtime/romfs.c
prepare_tools) starts it with --make-romfs-patches first to make a missing patch folder or a mod's UI layout copy.
AppRun must hand the rest of the arguments to python/bin/python3 tools/make_romfs_patches.py, and every other start to
-m installer.gui as before.

The test writes AppRun into a fake mount whose python/bin/python3 is a shell script that prints its arguments, and runs
it with sh. Needs sh on PATH (Git Bash on Windows).
"""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))

import make_release_linux  # noqa: E402

sh = shutil.which('sh')
if not sh:
    print('skipped: no sh on PATH')
    sys.exit(0)

with tempfile.TemporaryDirectory() as tmp:
    mount = Path(tmp) / 'mount'
    (mount / 'python' / 'bin').mkdir(parents=True)
    fake = mount / 'python' / 'bin' / 'python3'
    fake.write_bytes(b'#!/bin/sh\nfor a in "$@"; do printf "%s\\n" "$a"; done\n')
    fake.chmod(0o755)
    apprun = mount / 'AppRun'
    apprun.write_bytes(make_release_linux.APPRUN.encode('utf-8'))
    apprun.chmod(0o755)

    def run(*args):
        out = subprocess.run([sh, apprun.as_posix(), *args], capture_output=True, text=True, check=True).stdout
        return out.splitlines()

    tool = run('--make-romfs-patches', '--version', 'v121', '--archive', 'a file.blarc.zs')
    assert len(tool) == 5 and tool[0].endswith('/tools/make_romfs_patches.py'), tool
    assert tool[1:] == ['--version', 'v121', '--archive', 'a file.blarc.zs'], tool

    gui = run('--rebuild', '/games/totk')
    assert gui == ['-m', 'installer.gui', '--rebuild', '/games/totk'], gui

print('AppRun runs make_romfs_patches.py for --make-romfs-patches and installer.gui otherwise')
