"""Run a build of the game unattended on a copy of the user's profile with a backed-up save and scripted input.

The user's profile (build/profile) is never written: each run copies it to <exe dir>/prof-<tag>, swaps in the save
backup, and deletes the copy afterwards. The log records how many other game and Ninja processes ran, because
timings taken next to them are not comparable. Use distinct tags for parallel runs in one build. A second run
with the same tag is rejected while the first owns the profile.

    python tools/run_game.py build/v143 --save <backup> --seconds 15 --tag idle --env TOTK_TRACE=perf
    python tools/run_game.py build/v143 --save <backup> --script <input.txt> --seconds 18 --tag fight --quiet \
        --env TOTK_TRACE=perf,sched

<backup> is a folder of build/save-backup; --script defaults to tools/input/load_save.txt (title screen to the first
save slot), and a recording made with TOTK_INPUT_RECORD replays the same way.
"""
import argparse
import ctypes
import os
import shutil
import subprocess
import sys
import threading
import time
from ctypes import wintypes
from pathlib import Path

if os.name == 'nt':
    import msvcrt
else:
    import fcntl

ROOT = Path(__file__).resolve().parent.parent
PROFILE = ROOT / 'build' / 'profile'
SAVES = ROOT / 'build' / 'save-backup'
SLOTS = ROOT / 'build' / 'run-slots'
GPU_LOCK = ROOT / 'build' / '.gpu-run.lock'
LOCK_OFFSET = 1 << 16   # Windows byte-range lock sits past the holder text, so other processes can still read it
MAX_RUNS = int(os.environ.get('TOTK_MAX_RUNS', '3'))   # more parallel runs exhaust device memory (16 GB RX 9070)
EXE, NINJA = ('totk', 'ninja') if sys.platform == 'linux' else ('totk.exe', 'ninja.exe')


def count(image):
    if sys.platform == 'linux':
        # One entry per process. Match the whole name so totk_xlate does not count as another game.
        name = image.encode() + b'\n'
        total = 0
        for pid in Path('/proc').iterdir():
            if pid.name.isdecimal():
                try:
                    # A zombie keeps its name until its parent reaps it, so it must not count as a running game.
                    total += (pid / 'comm').read_bytes() == name and b'\nState:\tZ' not in (pid / 'status').read_bytes()
                except (FileNotFoundError, ProcessLookupError, PermissionError):
                    pass   # exited or hidden from this user
        return total
    out = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {image}', '/NH'], capture_output=True, text=True).stdout
    return sum(line.lower().startswith(image) for line in out.splitlines())


def busy():
    return count(EXE) + count(NINJA)


def other_processes():
    return f'{EXE} {count(EXE)}, {NINJA} {count(NINJA)}'


def keep_in_background(proc, stop):
    """Push the game window behind the user's windows as soon as it appears, for builds older than
    TOTK_BACKGROUND_WINDOW."""
    user32 = ctypes.windll.user32
    user32.GetWindowThreadProcessId.argtypes = (wintypes.HWND, ctypes.POINTER(wintypes.DWORD))
    user32.SetWindowPos.argtypes = (wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                    wintypes.UINT)
    found = []
    enum_proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def match(hwnd, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == proc.pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    callback = enum_proc(match)
    while proc.poll() is None and not found and not stop.is_set():
        user32.EnumWindows(callback, 0)
        stop.wait(0.05)
    for hwnd in found:
        user32.SetWindowPos(hwnd, 1, 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010)   # HWND_BOTTOM; NOSIZE | NOMOVE | NOACTIVATE


def take_slot():
    """Block until one of MAX_RUNS run slots is free and hold it (a locked file) until this process exits."""
    SLOTS.mkdir(parents=True, exist_ok=True)
    while True:
        for i in range(MAX_RUNS):
            f = open(SLOTS / f'slot{i}.lock', 'a+b')
            if try_lock(f, 0):
                return f
            f.close()
        time.sleep(5)


def try_lock(f, offset=LOCK_OFFSET):
    """Take an exclusive OS lock on the open file without blocking; False if another process holds it."""
    try:
        if os.name == 'nt':
            f.seek(offset)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


def holder_of(path):
    try:
        return path.read_text(encoding='utf-8', errors='replace').strip() or 'unknown'
    except OSError:
        return 'unknown'


def take_gpu_lock(exe_dir, poll=2.0):
    """Block until this process holds the machine-wide measured-run lock (build/.gpu-run.lock) and return the open
    file. The OS drops the lock when the process exits or dies, so a stale file never blocks. The file text names the
    holder (pid and build path) for the waiters."""
    GPU_LOCK.parent.mkdir(parents=True, exist_ok=True)
    f = open(GPU_LOCK, 'a+b')
    waiting = False
    while not try_lock(f):
        if not waiting:
            print(f'run_game: --quiet waits for the GPU run lock held by {holder_of(GPU_LOCK)}', flush=True)
            waiting = True
        time.sleep(poll)
    f.seek(0)
    f.truncate()
    f.write(f'pid {os.getpid()}, build {exe_dir}'.encode())
    f.flush()
    return f


def release_gpu_lock(f):
    if f is None:
        return
    try:
        if os.name == 'nt':
            f.seek(LOCK_OFFSET)
            msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
        else:
            fcntl.flock(f.fileno(), fcntl.LOCK_UN)
    except OSError:
        pass
    f.close()


def tag_name(value):
    if '/' in value or '\\' in value:
        raise argparse.ArgumentTypeError('run tag must be a name without path separators')
    return value


def check_profile_destination(dest):
    source, target = PROFILE.resolve(), Path(dest).resolve()
    if source.is_relative_to(target) or target.is_relative_to(source):
        raise ValueError('profile copy must not overlap the original profile')


def profile_copy(dest, save):
    check_profile_destination(dest)
    if dest.exists():
        shutil.rmtree(dest)
    # fs_host.c save_recover would install a pending commit over the requested backup at startup.
    def ignore_transactions(folder, names):
        if Path(folder) == PROFILE:
            return [name for name in names if Path(name) == Path('save-tx')]
        return []

    shutil.copytree(PROFILE, dest, ignore=ignore_transactions if save else None)
    if save:
        users = [d for d in (dest / 'save').iterdir() if d.is_dir()]
        if len(users) != 1:
            sys.exit(f'run_game: expected one save directory in {dest / "save"}, found {len(users)}')
        shutil.rmtree(users[0])
        shutil.copytree(SAVES / save, users[0])


WORLD_CLOCK = b'world clock starts'   # runtime/frame_rate.c logs it at the first world frame after a save loads
STUCK_RC = 124


def watch_load(proc, log, timeout, stuck, stop):
    """Stop the game when the log shows no world clock `timeout` seconds after launch: the run sits on the title or the
    "Load this save file?" dialog and would hold the machine and the run lock for nothing."""
    deadline, pos, tail = time.time() + timeout, 0, b''
    while proc.poll() is None and not stop.is_set():
        try:
            with open(log, 'rb') as r:
                r.seek(pos)
                chunk = r.read()
        except OSError:
            chunk = b''
        pos += len(chunk)
        if WORLD_CLOCK in tail + chunk:
            return
        tail = chunk[-len(WORLD_CLOCK):] if chunk else tail
        if time.time() > deadline:
            stuck.append(True)
            stop_process(proc)
            return
        stop.wait(2)


def stop_process(proc):
    """Stop this run's child before its disposable profile is removed, including an interrupted wait."""
    if proc.poll() is not None:
        return
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('exe_dir', type=Path, help=f'build directory holding {EXE}')
    ap.add_argument('--save', help='directory name under build/save-backup; default: the profile as it is')
    ap.add_argument('--script', type=Path, default=ROOT / 'tools' / 'input' / 'load_save.txt', help='TOTK_INPUT_SCRIPT')
    ap.add_argument('--seconds', type=float, required=True,
                    help='game time to run: the run ends once the world clock (game time since the save loaded) passed '
                         'this many seconds (shot is taken of that frame)')
    ap.add_argument('--tag', type=tag_name, default='run', help='names the profile copy and the log (no path separators)')
    ap.add_argument('--shot', type=Path, help='PNG of the last frame; turns async pipeline builds off (boot.c)')
    ap.add_argument('--log', type=Path, help='default: <exe dir>/logs/<tag>.log')
    ap.add_argument('--env', action='append', default=[], metavar='KEY=VALUE', help='extra environment, repeatable')
    ap.add_argument('--quiet', action='store_true', help=f'wait until no other {EXE} or {NINJA} runs (benchmarks)')
    ap.add_argument('--show', action='store_true', help='on Windows, open the window on top instead of behind other windows')
    ap.add_argument('--load-timeout', type=float, default=150,
                    help='stop the run with rc 124 when the world clock has not started this many seconds after launch '
                         '(stuck on the title or the save dialog; a normal load takes ~30 s); 0 turns the guard off')
    a = ap.parse_args()

    exe_dir = a.exe_dir.resolve()
    prof = exe_dir / f'prof-{a.tag}'
    try:
        check_profile_destination(prof)
    except ValueError as e:
        ap.error(str(e))
    log = (a.log or exe_dir / 'logs' / f'{a.tag}.log').resolve()
    log.parent.mkdir(parents=True, exist_ok=True)
    gpu = take_gpu_lock(exe_dir) if a.quiet else None
    profile_lock = None
    try:
        slot = take_slot()
        if a.quiet:
            while busy():
                time.sleep(10)
        # Run slots limit GPU use, but two slots can still name the same profile and log.
        # Keep the lock outside the copy so it survives cleanup, including after an interrupted wait.
        locks = exe_dir / '.run-locks'
        locks.mkdir(exist_ok=True)
        profile_lock = open(locks / prof.name, 'a+b')
        if not try_lock(profile_lock):
            ap.error(f'profile already in use: {prof}. Choose a different --tag for a parallel run')
        profile_copy(prof, a.save)

        env = dict(os.environ, TOTK_ASSUME_FOCUS='1', TOTK_INPUT='none', TOTK_INPUT_SCRIPT=str(a.script.resolve()))
        background = os.name == 'nt' and not a.show
        if background:
            env['TOTK_BACKGROUND_WINDOW'] = '1'
        for kv in a.env:
            k, _, v = kv.partition('=')
            env[k] = v
        args = [str(exe_dir / EXE), '--profile', str(prof), '--seconds', str(a.seconds)]
        if a.shot:
            args += ['--shot', str(a.shot.resolve())]
        try:
            with open(log, 'w', encoding='utf-8', errors='replace') as f:
                f.write(f'run_game: others running before: {other_processes()}\n')
                f.flush()
                start = time.time()
                proc = subprocess.Popen(args, cwd=exe_dir, env=env, stdout=f, stderr=subprocess.STDOUT)
                stuck = []
                stop_threads = threading.Event()
                bg_thread = None
                watch_thread = None
                try:
                    if background:
                        bg_thread = threading.Thread(target=keep_in_background, args=(proc, stop_threads), daemon=True)
                        bg_thread.start()
                    if a.load_timeout > 0:
                        watch_thread = threading.Thread(target=watch_load, args=(proc, log, a.load_timeout, stuck, stop_threads), daemon=True)
                        watch_thread.start()
                    rc = proc.wait()
                finally:
                    stop_process(proc)
                    stop_threads.set()
                    if watch_thread is not None:
                        watch_thread.join(timeout=5)
                    if bg_thread is not None:
                        bg_thread.join(timeout=5)
                if stuck:
                    rc = STUCK_RC
                    f.write(f'run_game: no world clock {a.load_timeout:.0f} s after launch, stopped (stuck on the title '
                            f'or the save dialog)\n')
                    print(f'run_game: {log.name}: stuck before the world clock, stopped after {a.load_timeout:.0f} s',
                          flush=True)
                f.write(f'run_game: rc={rc} wall={time.time() - start:.0f}s; others running after: {other_processes()}\n')
        finally:
            shutil.rmtree(prof, ignore_errors=True)
    finally:
        if profile_lock is not None:
            profile_lock.close()
        release_gpu_lock(gpu)
    print(f'{log}: rc={rc}')
    sys.exit(rc)


if __name__ == '__main__':
    main()
