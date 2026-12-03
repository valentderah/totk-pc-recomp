"""Every setting the runtime knows is described: in totk.ini.example for players or in docs/settings.md for the rest.

    python tests/settings_doc_check.py

Fails when a name of known[] (runtime/cfg.c) is in neither file, when docs/settings.md lists a name the runtime does
not know, or when a default written in docs/settings.md differs from the one the code holds: the metas[] table of
runtime/cfg.c or an rt_knob(name, default) call. Also fails when known[] is not one key per line in strcmp order
without duplicates, the layout that keeps changes adding different keys off each other's lines. No game files, no build.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def known_names(cfg):
    """The names of known[] in source order, duplicates kept."""
    start = cfg.index('static const char *const known[]')
    return re.findall(r'"([A-Z0-9_]+)"', cfg[start:cfg.index('};', start)])


def known_problems(cfg):
    """known[] holds one key per line (blank and // lines aside), each key once, in strcmp order: Python compares
    these ASCII names byte by byte, as strcmp does."""
    lines = cfg.splitlines()
    first = next(i for i, line in enumerate(lines) if line.startswith('static const char *const known[]'))
    problems, seen, previous = [], set(), None
    for number, line in enumerate(lines[first + 1:], first + 2):
        text = line.strip()
        if text == '};':
            break
        if not text or text.startswith('//'):
            continue
        match = re.fullmatch(r'"([A-Z0-9_]+)",\s*(//.*)?', text)
        if not match:
            problems.append(f'runtime/cfg.c:{number}: known[] holds one quoted key per line: {text}')
            continue
        name = match.group(1)
        if name in seen:
            problems.append(f'runtime/cfg.c:{number}: {name} is in known[] twice')
        elif previous is not None and name < previous:
            problems.append(f'runtime/cfg.c:{number}: {name} comes after {previous} in known[], strcmp order puts it '
                            f'before')
        seen.add(name)
        previous = name
    return problems


def code_defaults(cfg):
    """{name: default} of metas[] and of the rt_knob calls; metas[] wins, as it is where a default lives."""
    found = {}
    for path in (ROOT / 'runtime').rglob('*'):
        if path.suffix in ('.c', '.cpp', '.h'):
            text = path.read_text(encoding='utf-8', errors='replace')
            found.update(re.findall(r'rt_knob\("(?:TOTK_)?([A-Z0-9_]+)", *"([^"]*)"\)', text))
    found.update(re.findall(r'\{"([A-Z0-9_]+)", "([^"]*)", (?:"[^"]*"|NULL)', cfg))
    return found


def main():
    cfg = (ROOT / 'runtime' / 'cfg.c').read_text(encoding='utf-8')
    example = (ROOT / 'totk.ini.example').read_text(encoding='utf-8')
    doc = (ROOT / 'docs' / 'settings.md').read_text(encoding='utf-8')
    known = set(known_names(cfg))
    in_example = {name.upper() for name in re.findall(r'^#? ?([a-z][a-z0-9_]*) = ', example, re.M)}
    rows = re.findall(r'^\| `([a-z0-9_<>]+)`(?: \(default ([^)]*)\))? \|(.*)$', doc, re.M)
    in_doc = {name.upper() for name, _, _ in rows if '<' not in name}
    # The row of the button bindings names each key in its text.
    for name, _, text in rows:
        if '<' in name:
            in_doc |= {key.upper() for key in re.findall(r'`(bind_[a-z_]+)`', text)}

    problems = known_problems(cfg)
    problems += [f'{name}: in runtime/cfg.c known[], described in neither totk.ini.example nor docs/settings.md'
                 for name in sorted(known - in_example - in_doc)]
    problems += [f'{name}: in docs/settings.md, not in runtime/cfg.c known[]' for name in sorted(in_doc - known)]
    # cfg_value and the cfg_int/cfg_double/cfg_bool over it stop the game when the key is unset and metas[] has no row;
    # a line that tests cfg_get of the same key first reads it only when it is set
    metas = set(re.findall(r'\{"([A-Z0-9_]+)", "[^"]*", (?:"[^"]*"|NULL)', cfg))
    unsafe = set()
    for path in sorted((ROOT / 'runtime').rglob('*')):
        if path.suffix in ('.c', '.cpp', '.h'):
            for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
                for name in re.findall(r'\bcfg_(?:value|int|double|bool)\("TOTK_([A-Z0-9_]+)"\)', line):
                    if name not in metas and f'cfg_get("TOTK_{name}")' not in line:
                        unsafe.add((name, path.relative_to(ROOT).as_posix()))
    problems += [f'{name}: {where} reads it through cfg_value, runtime/cfg.c metas[] has no row: the game stops '
                 f'when it is unset' for name, where in sorted(unsafe)]
    defaults = code_defaults(cfg)
    for name, written, _ in rows:
        code = defaults.get(name.upper())
        if code and written != f'`{code}`':
            problems.append(f'{name}: docs/settings.md says default {written or "none"}, the code says {code}')

    for problem in problems:
        print(problem)
    print(f'settings_doc_check: {len(known)} names, {len(known & in_example)} in totk.ini.example, '
          f'{len(known & in_doc)} in docs/settings.md, {len(problems)} problems')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
