"""prompts = auto without game files: the controller kind to the prompts and their folder (runtime/input_map.c),
SDL's gamepad types to the kind (runtime/input.c pad_kind_of, read from the source and compiled against SDL's header)
and the display's shape kept for auto (runtime/cfg.c shape_keeps_prompts, tests/prompts_auto_shape_check.c).

    python tests/prompts_auto_check.py [--cc C:/msys64/ucrt64/bin/clang.exe] [--sdl-include DIR]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def pad_kind_of_source():
    """The production function body, so the check cannot drift from it."""
    source = (ROOT / 'runtime/input.c').read_text(encoding='utf-8')
    match = re.search(r'(?m)^static int pad_kind_of\(SDL_GamepadType type\) \{', source)
    assert match, 'runtime/input.c has no pad_kind_of'
    end, depth = match.end(), 1
    while depth:
        assert end < len(source), 'unclosed pad_kind_of'
        depth += {'{': 1, '}': -1}.get(source[end], 0)
        end += 1
    return source[match.start():end] + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--cc', default='C:/msys64/ucrt64/bin/clang.exe' if os.name == 'nt' else 'clang')
    ap.add_argument('--sdl-include', type=Path, help='the folder that holds SDL3/ (default: the compiler\'s own)')
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='totk-prompts-auto-') as temp:
        folder = Path(temp)
        (folder / 'pad_kind_of.h').write_text(pad_kind_of_source(), encoding='utf-8')
        exe = folder / ('check.exe' if os.name == 'nt' else 'check')
        command = [args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), '-I', str(folder)]
        if args.sdl_include:
            command += ['-I', str(args.sdl_include)]
        command += [str(ROOT / 'tests/prompts_auto_check.c'), str(ROOT / 'runtime/input_map.c'), '-lm', '-o', str(exe)]
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True, timeout=30)
        # the display's shape with every prompts value, through the production cfg.c: with no shaped prompts folder, the
        # live one (serves every style on 1.4.3 only) and the Xbox ones of an older setup
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith('TOTK_')}
        for version, cases in (('143', ('none', 'live', 'xbox')), ('121', ('none', 'live'))):
            shape_exe = folder / (f'shape{version}.exe' if os.name == 'nt' else f'shape{version}')
            subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror', f'-DTEST_GAME_VERSION={version}',
                            '-I', str(ROOT / 'runtime'), str(ROOT / 'tests/prompts_auto_shape_check.c'),
                            str(ROOT / 'runtime/cfg.c'), str(ROOT / 'runtime/input_map.c'), '-lm', '-o', str(shape_exe)],
                           check=True)
            for case in cases:
                subprocess.run([str(shape_exe), case], check=True, timeout=30, cwd=folder, env=env)


if __name__ == '__main__':
    main()
