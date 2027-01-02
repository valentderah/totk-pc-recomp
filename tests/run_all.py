"""Run every test in tests/ through one command, and say what each one needed.

The tests were written to be run one at a time (each header says how). This keeps that layout and adds the two
things it lacked: one entry point, and a report that separates a failure from a test that could not run here.

    python tests/run_all.py                 # the ones that need no game files: fast, safe in a loop
    python tests/run_all.py --all           # also the ones that read game files or a built totk.exe
    python tests/run_all.py --only ncz_test,spin_waits_test
    python tests/run_all.py --list

Each test declares its interpreter (.venv for the lifter, .venv-py314 for the extraction tools) and what it
needs. A need that cannot be met is SKIP with the reason, never a failure: a missing game dump is not a broken
build. Exit is 0 when nothing failed, 1 when something did.

No third-party imports: this runs before any venv is trusted.
"""

import argparse
from contextlib import nullcontext
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WIN = os.name == 'nt'
MSYS_BIN = Path(r'C:\msys64\ucrt64\bin')     # clang/gcc for flags_check and excl_mt


# The needs that only --all meets: game files, a build, the embeddable Python, a desktop. A compiler (cc) is not one.
GAME_NEEDS = {'exefs', 'exe', 'romfs', 'embed', 'gui'}


def interp(venv):
    """The requested venv, this interpreter if absent, or its standalone base for user-site tests."""
    if venv == 'system':
        return Path(getattr(sys, '_base_executable', None) or sys.executable)
    d = ROOT / venv
    p = d / ('Scripts/python.exe' if WIN else 'bin/python')
    return p if p.exists() else Path(sys.executable)


# name: (venv, needs, args, why the need is there)
#   venv: .venv | .venv-py314 | system (the standalone base interpreter)
#   needs: None | needs joined by '+' (exefs | exe | romfs | embed | gui | cc | clang | linux-user | ninja)
#   name: the script below tests/, without .py (diff/simd is tests/diff/simd.py)
TESTS = {
    # ---- no game files, no build ----
    'flags_check':              ('.venv', 'cc', [], 'compiles the CPU flag helpers with clang'),
    'fpform_check':             ('.venv', 'cc', [], 'compiles the FP helpers in both forms with clang'),
    'prompts_clear_again_check': ('.venv', 'cc', [], 'compiles the live prompts second-clear decision with clang'),
    'vk_fault_report_test':     ('system', 'cc+vkheaders', ['--cc', '<cc>'], 'checks device loss with a mock driver'),
    'excl_mt':                  ('.venv', 'cc', [], 'compiles the threaded exclusive-monitor harness with clang'),
    'profile_lock_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks profile exclusion across real OS processes'),
    'check_isa_test':           ('.venv', None, [], ''),
    'build_command_test':       ('.venv', 'ninja', [], 'checks command arguments through Ninja'),
    'hostcheck_test':           ('.venv-py314', None, [], ''),
    'compile_budget_test':      ('.venv', None, [], ''),
    'extract_skip_base_romfs_test': ('.venv-py314', None, [], ''),
    'perf_wait_test':           ('.venv', 'cc', ['--cc', '<cc>'], 'checks replay waits across frame and window boundaries'),
    'crit_path_test':           ('.venv', None, [], ''),
    'perf_summary_test':        ('.venv', None, [], ''),
    'pack_shader_cache_test':   ('.venv', None, [], ''),
    'spin_waits_test':          ('.venv', None, [], ''),
    'prof_report_test':         ('.venv', None, [], ''),
    'worktree_test':            ('.venv', None, [], ''),
    'quicksave_preservation_test': ('.venv', 'cc', ['--cc', '<cc>', '--out', '<out>'], 'compiles quicksave publication and recovery with injected faults'),
    'run_game_test':            ('.venv', None, [], ''),
    'save_recovery_test':       ('system', 'clang+linux-user', [], 'checks save recovery after a partial deletion'),
    'installer_test':           ('.venv-py314', None, [], ''),
    'ncz_test':                 ('.venv-py314', None, [], ''),
    'romfs_prompts_test':       ('.venv-py314', None, [], ''),
    'prompt_completion_test': ('.venv', 'cc', ['--out', '<out>'], 'compiles production prompt scheduling and completion checks'),
    'live_prompts_ids_test':    ('.venv', None, [], ''),
    'prompts_hud_check':        ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the live button guide images with clang'),
    'pad_family_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the pad family table of the live prompts with clang'),
    'hud_layout_test':          ('.venv-py314', None, [], ''),
    'release_linux_apprun_test': ('system', None, [], ''),
    'exefs_patches_test':       ('.venv', None, [], ''),
    'directory_enumeration_check': ('.venv', 'cc', ['--cc', '<cc>'], 'checks production directory enumeration and commit failures'),
    'exefs_plugins_test':       ('.venv', None, [], ''),
    'lift_cache_test':          ('.venv', None, [], ''),
    'ab_series_test':           ('.venv', None, [], ''),
    'ab_summary_test':          ('.venv', None, [], ''),
    'steam_hidden_test':        ('.venv', 'cc', ['--cc', '<cc>'], 'checks Steam Input controller lists'),
    'menu_reset_bindings_test': ('.venv', 'cc', ['--cc', '<cc>', '--out', '<out>'], 'checks reset of bindings and settings'),
    'settings_exit_test':       ('.venv', 'cc', ['--cc', '<cc>', '--out', '<out>'], 'checks settings and profile persistence on exit'),
    'settings_doc_check':       ('.venv', None, [], ''),
    'mouse_direct_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'compiles its checks with clang'),
    'ov_aim_yaw_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'checks camera look-vector preservation with clang'),
    'patch_log_check':          ('.venv', 'cc', ['--cc', '<cc>'], 'checks startup logs with synthetic patch sets'),
    'cheats_vm_check':          ('.venv', 'cc', ['--cc', '<cc>'], 'compiles runtime/cheats.c into a harness with clang'),
    'input_script_time_test':   ('.venv', 'cc', ['--cc', '<cc>'], 'checks script timing with the runtime parser'),
    'cheats_tab_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the Cheats tab into a harness with clang'),
    'mod_install_test':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles mod_zip.c and mod_install.c into a harness'),
    'crash_report_test':        ('.venv', 'cc', ['--cc', '<cc>'], 'compiles crash_explain.c and bug_report.c into a harness'),
    'cursor_art_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the cursor with zero and pattern stack initialization'),
    'pad_remap_test': ('.venv', 'cc', ['--cc', '<cc>'], 'checks shared gamepad bindings and persistence'),
    'touchpad_halves_test':     ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the split of the touchpad click with a mock touchpad'),
    'romfs_shapes_check':       ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the production overlay selection helpers'),
    'romfs_live_clash_check':   ('.venv', 'cc', ['--cc', '<cc>'], 'compiles overlay_clash for live prompts and Common mods'),
    'mouse_shortcut_test':      ('system', 'cc', ['--cc', '<cc>'], 'checks mouse routing for wheel and D-pad screens'),
    'hdr_metadata_check':       ('system', 'cc', ['--cc', '<cc>'], 'checks HDR10 metadata updates during settings edits'),
    'swapchain_setup_check':    ('system', 'cc', ['--cc', '<cc>'], 'checks partial swapchain setup and recovery'),
    'frame_world_check':        ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the production world-clock player walk'),
    'ipc_probe_check':          ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the IPC probe helpers with forced kernel failures'),
    'sync_ahead_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the production sync-ahead wait selection'),
    'grass_writeback_check':    ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the grass map fence write-back with a simulated GPU'),
    'upload_failure_check':     ('.venv', 'cc', ['--cc', '<cc>'], 'injects upload recording, submission and retirement failures'),
    'sparse_bind_check':        ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the sparse mirror bind grouping with a mock driver'),
    'adreno_driver_check':      ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the Adreno too-old driverVersion decision'),
    'ach_icon_check':           ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the achievement icon BNTX bounds checks'),
    'bc3_encode_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the BC3 colour endpoint selector from bc3_encode.comp'),
    'msbt_names_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the MSBT name offset bounds checks'),
    'submit_oom_check':         ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the submit retry memory request'),
    'pass_marks_host_check':    ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the host-side pass marks for drivers without a GPU marker'),
    'loadwin_pace':             ('.venv', 'cc', ['--cc', '<cc>'], 'compiles the loading window into a harness'),
    'pgo_test':                 ('.venv', None, [], ''),
    'patches_v110_check':       ('.venv', 'cc', [], 'compiles synthetic patch contracts for comparison with Unicorn'),
    'patches_v110_highfps_check': ('.venv', 'cc', [], 'compiles synthetic high-fps contracts for comparison with Unicorn'),
    'patches_v110_lightning_check': ('.venv', 'cc', [], 'compiles synthetic lightning contracts for comparison with Unicorn'),
    'diff/atomic':              ('.venv', 'cc', [], 'compiles generated atomic checks for comparison with Unicorn'),
    'diff/simd':                ('.venv', 'cc', [], 'compiles generated SIMD checks for comparison with Unicorn'),
    # ---- read the game or a build ----
    'diff/lift':                ('.venv', 'exefs+cc', ['--exefs', '<exefs>'],
                                 'samples instructions from the game modules; needs an unpacked exefs'),
    'diff/func':                ('.venv', 'exefs+cc', ['--exefs', '<exefs>'],
                                 'lifts whole functions of the game modules; needs an unpacked exefs'),
    'jumptables_check':         ('.venv', 'exefs', ['--exefs', '<exefs>'],
                                 'replays the modules through Unicorn; needs an unpacked exefs'),
    'mods_romfs_check':         ('.venv', 'exe+romfs', ['--exe', '<exe>', '--version', 'v143', '--romfs', '<romfs>'],
                                 'runs the built totk.exe against a mod layout, on the extracted romfs'),
    'installer_e2e':            ('.venv-py314', 'embed', [],
                                 'the release launcher runs installer on the embeddable Python'),
    'installer_gui_test':       ('.venv-py314', 'gui', [],
                                 'drives the installer window; needs an interactive desktop'),
}


def load_work_dir():
    """[work] dir from config.local.toml, so a game test finds the extracted files."""
    cfg = ROOT / 'config.local.toml'
    if not cfg.exists():
        return ROOT / 'build'
    try:
        with open(cfg, 'rb') as f:
            d = tomllib.load(f).get('work', {}).get('dir')
        return Path(d) if d else ROOT / 'build'
    except Exception:
        return ROOT / 'build'


def find_exefs():
    work = load_work_dir()
    for c in (work / 'exefs-v143', work / 'extracted' / 'v143' / 'exefs',
              ROOT / 'build' / 'extracted' / 'v143' / 'exefs'):
        if (c / 'main').exists():
            return c
    return None


def find_exe():
    """A built totk[.exe]: the plain v143 tree, else the newest variant (v143-heropath, ...)."""
    name = 'totk.exe' if WIN else 'totk'
    if (ROOT / 'build' / 'v143' / name).exists():
        return ROOT / 'build' / 'v143' / name
    builds = sorted(ROOT.glob('build/v143-*/' + name),
                    key=lambda p: p.stat().st_mtime, reverse=True)
    return builds[0] if builds else None


def find_romfs():
    """The extracted romfs of v143: its index.json names the real file paths."""
    cands = [ROOT / 'build' / 'extracted' / 'v143' / 'romfs', load_work_dir() / 'romfs']
    gui = ROOT / 'build' / 'build_gui.json'         # the GUI builder remembers where it built from
    if gui.exists():
        try:
            r = json.loads(gui.read_text(encoding='utf-8')).get('romfs')
            if r:
                cands.append(Path(r))
        except Exception:
            pass
    for c in cands:
        if (c / 'index.json').exists():
            return c
    return None


def find_embed():
    for c in (ROOT / 'build' / 'py314-embed',):
        if (c / ('python.exe' if WIN else 'bin/python3')).exists():
            return c
    return None


def find_cc():
    """The compiler the differential harness uses: CC, MSYS2 UCRT64, or clang on PATH."""
    cc = os.environ.get('CC')
    if cc:
        found = shutil.which(cc)
        return Path(found) if found else None
    c = MSYS_BIN / 'clang.exe'
    if WIN and c.exists():
        return c
    w = shutil.which('clang')
    return Path(w) if w else None


def resolve(needs):
    """({placeholder: what the arg takes}, or the reasons the needs cannot be met here)."""
    if needs is None:
        return {}, None
    vals, missing = {}, []
    for need in needs.split('+'):
        if need == 'exefs':
            p = find_exefs()
            if p is None: missing.append('no unpacked exefs (run tools/extract.py)')
            else: vals['<exefs>'] = str(p)
        elif need == 'exe':
            p = find_exe()
            if p is None: missing.append('no built build/v143/totk' + ('.exe' if WIN else ''))
            else: vals['<exe>'] = str(p)
        elif need == 'romfs':
            p = find_romfs()
            if p is None: missing.append('no extracted romfs index (run tools/extract.py)')
            else: vals['<romfs>'] = str(p)
        elif need == 'embed':
            p = find_embed()
            if p is None: missing.append('no build/py314-embed (tools/make_release.py makes it)')
            else: vals['<embed>'] = str(p)
        elif need == 'cc':
            p = find_cc()
            if p is None: missing.append('no clang (MSYS2 UCRT64 on Windows)')
            else: vals['<cc>'] = str(p)
        elif need == 'clang':
            if not shutil.which('clang'): missing.append('no clang on PATH')
        elif need == 'linux-user':
            if sys.platform != 'linux' or os.geteuid() == 0:
                missing.append('needs an unprivileged Linux user for directory permissions')
        elif need == 'vkheaders':
            if '<cc>' not in vals: continue
            probe = subprocess.run([vals['<cc>'], '-E', '-x', 'c', '-'], capture_output=True,
                                   input=b'#include <vulkan/vulkan_core.h>\n#ifndef VK_EXT_device_fault\n#error old headers\n#endif\n')
            if probe.returncode: missing.append('no Vulkan headers with VK_EXT_device_fault')
        elif need == 'ninja':
            p = MSYS_BIN / 'ninja.exe'
            if not (WIN and p.is_file()):
                found = shutil.which('ninja')
                p = Path(found) if found else None
            if p is None: missing.append('no Ninja on PATH or in MSYS2 UCRT64')
        elif need == 'gui':
            missing.append('drives a window; run it by hand on a desktop session')
        else:
            return {}, f'unknown need {need!r}'
    return vals, ('; '.join(missing) if missing else None)


def run_one(name, all_ok, timeout, verbose):
    venv, needs, args, why = TESTS[name]
    if not (ROOT / 'tests' / f'{name}.py').exists():
        return 'SKIP', 0.0, 'not on this branch', ''
    if needs is not None and not all_ok and set(needs.split('+')) & GAME_NEEDS:
        return 'SKIP', 0.0, f'needs {needs}: {why} (--all)', ''
    value, reason = resolve(needs)
    if reason:
        return 'SKIP', 0.0, reason, ''
    argv = [str(interp(venv)), str(ROOT / 'tests' / f'{name}.py')]
    for a in args:                              # fill each placeholder with its need's value
        s = a
        for k, v in value.items():
            s = s.replace(k, v)
        argv.append(s)
    env = dict(os.environ)
    if MSYS_BIN.is_dir():                       # flags_check and excl_mt compile C
        env['PATH'] = str(MSYS_BIN) + os.pathsep + env.get('PATH', '')
    t0 = time.time()
    try:
        # Harnesses that retain their generated source require a fresh output directory. Own it here so a
        # repeated test run neither reuses stale artifacts nor accumulates directories under build/.
        scratch = None
        if '<out>' in args:
            (ROOT / 'build').mkdir(exist_ok=True)
            scratch = tempfile.TemporaryDirectory(prefix='test-', dir=ROOT / 'build')
        with scratch if scratch is not None else nullcontext() as folder:
            command = [a.replace('<out>', str(Path(folder) / 'run')) for a in argv] if folder else argv
            r = subprocess.run(command, cwd=str(ROOT), env=env, capture_output=True,
                               text=True, encoding='utf-8', errors='replace', timeout=timeout)
    except subprocess.TimeoutExpired:
        return 'FAIL', time.time() - t0, f'timed out after {timeout}s', ''
    dt = time.time() - t0
    out = (r.stdout or '') + (r.stderr or '')
    if r.returncode == 0:
        return 'PASS', dt, '', out if verbose else ''
    tail = '\n'.join(out.strip().splitlines()[-12:])
    return 'FAIL', dt, f'exit {r.returncode}', tail


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--all', action='store_true', help='also run the tests that read game files or a build')
    ap.add_argument('--only', help='comma-separated test names')
    ap.add_argument('--list', action='store_true', help='list the tests and their needs')
    ap.add_argument('--timeout', type=int, default=1800, help='per test, seconds (default 1800)')
    ap.add_argument('-v', '--verbose', action='store_true', help='print every test\'s output')
    a = ap.parse_args()

    if a.list:
        for n in TESTS:
            venv, needs, _, why = TESTS[n]
            print(f'{n:26} {venv:12} {needs or "-":9} {why}')
        return 0

    names = list(TESTS)
    if a.only:
        want = [s.strip() for s in a.only.split(',') if s.strip()]
        missing = [w for w in want if w not in TESTS]
        if missing:
            print(f'unknown test(s): {", ".join(missing)}', file=sys.stderr)
            return 2
        names = want

    print(f'{len(names)} test(s), cwd {ROOT}')
    rows, failed = [], 0
    for n in names:
        status, dt, note, out = run_one(n, a.all, a.timeout, a.verbose)
        failed += status == 'FAIL'
        rows.append((n, status, dt, note))
        line = f'  {status:4} {n:26} {dt:6.1f}s'
        print(line + (f'  {note}' if note else ''))
        if out:
            print('\n'.join('       ' + s for s in out.splitlines()))

    print()
    counts = {k: sum(1 for r in rows if r[1] == k) for k in ('PASS', 'FAIL', 'SKIP')}
    print(f'{counts["PASS"]} passed, {counts["FAIL"]} failed, {counts["SKIP"]} skipped')
    if failed:
        print('failed: ' + ', '.join(r[0] for r in rows if r[1] == 'FAIL'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
