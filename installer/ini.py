"""totk.ini: set the game language and keep everything else (keys and syntax as runtime/cfg.c reads them).

A new file starts from totk.ini.example, whose lines are all commented defaults. The language goes into `lang`
(a Switch language code, runtime/ov_system.c): the last active `lang = ...` line is rewritten in place, else the commented
`# lang = ...` line of the example is activated, else the line is added to [language] (created at the end if
missing). Choosing auto removes every active language override and keeps the locale setting.
Other lines, comments and line order stay as they are.
"""
import codecs
import os
import re
from io import StringIO
from pathlib import Path
from uuid import uuid4

# runtime/ov_system.c: the codes TOTK_LANG offers. Each language appears once, under the code the game accepts.
LANGUAGES = ('ja', 'en-US', 'en-GB', 'fr', 'fr-CA', 'de', 'it', 'es', 'es-419', 'nl', 'pt', 'pt-BR', 'ru', 'ko',
             'zh-Hans', 'zh-Hant')
LANGUAGE_CHOICES = LANGUAGES + ('auto',)   # installer-only; omit LANG in the runtime INI
# Older installer builds wrote these two codes; they are read as the canonical ones and rewritten on the next install.
ALIASES = {'zh-CN': 'zh-Hans', 'zh-TW': 'zh-Hant'}
# Their text falls back to the Switch shared fonts (runtime/ov_system.c), which the fonts step extracts from the
# firmware folder when the player gives one.
NEED_SHARED_FONTS = ('ko', 'zh-Hans', 'zh-Hant')

ACTIVE = re.compile(r'^(\s*)(?:totk_)?lang(\s*=\s*)(.*?)(\s*)$', re.IGNORECASE)
COMMENTED = re.compile(r'^\s*[#;]\s*(?:totk_)?lang\s*=.*$', re.IGNORECASE)
SECTION = re.compile(r'^\s*\[(.*)\]\s*$')


def canonical_language(lang):
    """The code LANGUAGES lists for lang: an alias of an older installer build is mapped, anything else is kept."""
    return ALIASES.get(lang, lang)


def set_language(text, lang):
    """text with `lang = <lang>` (an alias written as its canonical code); see the module docstring."""
    lang = canonical_language(lang)
    # Keep the terminator on each line, including a missing final one. StringIO with newline='' recognizes
    # the same CR, LF and CRLF boundaries as the game without translating them on Windows.
    lines = list(StringIO(text, newline=''))
    if lang == 'auto':
        return ''.join(line for line in lines if not ACTIVE.match(line))

    def ending(line):
        return line[len(line.rstrip('\r\n')):]

    eol = (ending(lines[0]) if lines else '') or '\n'
    for i in range(len(lines) - 1, -1, -1):
        m = ACTIVE.match(lines[i].rstrip('\r\n'))
        if m:
            lines[i] = f'{m.group(1)}lang{m.group(2)}{lang}{ending(lines[i])}'
            return ''.join(lines)
    for i, line in enumerate(lines):
        if COMMENTED.match(line.rstrip('\r\n')):
            lines[i] = f'lang = {lang}{ending(lines[i])}'
            return ''.join(lines)
    for i, line in enumerate(lines):
        m = SECTION.match(line.rstrip('\r\n'))
        if m and m.group(1).strip().lower() == 'language':
            if not ending(line):
                lines[i] += eol
            lines.insert(i + 1, f'lang = {lang}{ending(line) or eol}')
            return ''.join(lines)
    if lines and not ending(lines[-1]):
        lines[-1] += eol
    if lines and lines[-1].strip():
        lines.append(eol)
    return ''.join(lines) + f'[language]{eol}lang = {lang}{eol}'


def get_language(text):
    for line in reversed(text.splitlines()):
        m = ACTIVE.match(line)
        if m:
            value = m.group(3)
            if len(value) >= 2 and value[0] == value[-1] == '"':
                value = value[1:-1]
            if value:   # cfg.c add ignores empty values, including an empty quoted string
                return value
    return None


def is_utf16(raw):
    """Whether an editor saved the file as UTF-16 ("Unicode"). The game finds no setting in it; write() makes it UTF-8."""
    return raw.startswith((codecs.BOM_UTF16_LE, codecs.BOM_UTF16_BE))


def decode(raw):
    """The text of an INI file. The game reads bytes, so a comment or path that is not UTF-8 (a file saved as ANSI) hides
    no setting from it: those bytes become surrogates here, and write() puts the same bytes back."""
    if is_utf16(raw):
        return raw.decode('utf-16', errors='replace')
    return raw.decode('utf-8-sig', errors='surrogateescape')


def read_language(dest, *, automatic=False):
    """Read an override, or auto when requested and a readable INI has no active override."""
    try:
        text = decode((Path(dest) / 'totk.ini').read_bytes())
    except OSError:
        return None
    value = get_language(text)
    return "auto" if automatic and value is None else canonical_language(value)


def installed_language(dest, state):
    """For updates, prefer the player's current supported language to the install record."""
    current = read_language(dest, automatic=True)
    return current if current in LANGUAGE_CHOICES else canonical_language(state.get('lang'))


def write(dest, lang, example=None):
    """Write dest/totk.ini with lang; an existing file keeps its other lines. Returns the path."""
    path = Path(dest) / 'totk.ini'
    existing = path.is_file()
    if existing:
        raw = path.read_bytes()
    elif example and Path(example).is_file():
        raw = Path(example).read_bytes()
    else:
        raw = b''
    bom = b'\xef\xbb\xbf' if raw.startswith(b'\xef\xbb\xbf') else b''
    text = decode(raw)
    if existing and not is_utf16(raw) and lang != 'auto' and get_language(text) == canonical_language(lang):
        return path
    new = bom + set_language(text, lang).encode('utf-8', errors='surrogateescape')
    if existing and new == raw:
        return path
    # Stage beside the destination without claiming another writer's totk.ini.tmp.
    tmp = path.with_name(f'totk.ini.{uuid4().hex}.tmp')
    staged = tmp.open('xb')
    try:
        with staged:
            if existing and os.name == 'posix':
                os.fchmod(staged.fileno(), path.stat().st_mode & 0o777)
            staged.write(new)
        os.replace(tmp, path)
    except OSError:
        tmp.unlink(missing_ok=True)
        raise
    return path
