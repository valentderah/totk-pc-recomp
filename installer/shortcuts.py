"""Per-user Windows and Linux shortcuts for the installed game."""
import ctypes
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def _folder(csidl: int) -> Path:
    # Ask the shell so redirected desktops and localized folder names work.
    path = ctypes.create_unicode_buffer(260)
    ctypes.oledll.shell32.SHGetFolderPathW(None, csidl | 0x8000, None, 0, path)  # CSIDL_FLAG_CREATE
    if not path.value:
        raise OSError('Windows shell folder unavailable')
    return Path(path.value)


def _save(link: Path, exe: Path) -> None:
    # The shell is available through Windows PowerShell without bundling a Python COM package. Keep user paths out of
    # the script text. WScript.Shell converts paths to the system code page and fails on a folder with other letters,
    # such as a Cyrillic or Japanese one on a Western Windows. Shell.Application takes them, but it only edits a link
    # that exists: a new one, or one in place of a damaged file, starts as an empty file.
    script = """
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$folder = (New-Object -ComObject Shell.Application).NameSpace([IO.Path]::GetDirectoryName($env:TOTK_LINK))
$name = [IO.Path]::GetFileName($env:TOTK_LINK)
$shortcut = $folder.ParseName($name).GetLink
if (-not $shortcut) {
    [IO.File]::WriteAllBytes($env:TOTK_LINK, @())
    $shortcut = $folder.ParseName($name).GetLink
}
$shortcut.Path = $env:TOTK_EXE
$shortcut.Arguments = ''
$shortcut.WorkingDirectory = [IO.Path]::GetDirectoryName($env:TOTK_EXE)
$shortcut.SetIconLocation($env:TOTK_EXE, 0)
$shortcut.Save()
"""
    powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
    try:
        result = subprocess.run(
            [str(powershell), '-NoProfile', '-NonInteractive', '-Command', script],
            env=dict(os.environ, TOTK_LINK=str(link), TOTK_EXE=str(exe)),
            creationflags=subprocess.CREATE_NO_WINDOW, capture_output=True, timeout=15,
            encoding='utf-8', errors='replace')
        if result.returncode or not link.is_file():
            raise OSError(result.stderr.strip() or str(link))
    finally:
        if link.is_file() and not link.stat().st_size:
            link.unlink()   # a failed run leaves no empty shortcut behind


def _desktop_dir() -> Path:
    try:
        result = subprocess.run(['xdg-user-dir', 'DESKTOP'], capture_output=True, timeout=5)
        path = Path(os.fsdecode(result.stdout).rstrip('\n')) if result.returncode == 0 else Path()
    except FileNotFoundError:
        path = Path.home() / 'Desktop'
    # XDG points disabled user directories at HOME.
    if not path.is_absolute() or not path.is_dir() or path.samefile(Path.home()):
        raise OSError('Desktop directory unavailable')
    return path


def _publish(path: Path, data: bytes, mode: int) -> None:
    # Replace the entry atomically, even if an old shortcut is a symlink.
    tmp = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    try:
        with tmp:
            tmp.write(data)
        os.chmod(tmp.name, mode)
        os.replace(tmp.name, path)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def _linux_shortcuts(game: Path, start_menu: bool, desktop: bool) -> list[str]:
    errors = []
    data = Path(os.environ.get('XDG_DATA_HOME', ''))
    if not data.is_absolute():
        data = Path.home() / '.local' / 'share'
    icon = 'applications-games'
    png = Path(__file__).resolve().parents[1] / 'runtime' / 'totk.png'
    if png.is_file():
        try:
            _publish(game / 'totk.png', png.read_bytes(), 0o644)
            icon = str(game / 'totk.png')
        except OSError:
            pass  # The theme icon also works on a read-only install.

    def field(value):
        return str(value).replace('\\', '\\\\').replace('\n', '\\n').replace('\r', '\\r').replace('\t', '\\t')

    # Exec quoting is decoded after desktop-entry string escapes. No shell is involved.
    exe = ''.join('\\' + c if c in '\\"$\x60' else c for c in str(game / 'totk')).replace('%', '%%')
    # GIO checks the first executable before expanding %% in the game path.
    entry = ('[Desktop Entry]\nType=Application\nName=TotK Recomp\n'
             f'Exec=/usr/bin/env -- "{field(exe)}"\nPath={field(game)}\nIcon={field(icon)}\n'
             'Terminal=false\nCategories=Game;\n').encode()
    if start_menu:
        try:
            apps = data / 'applications'
            apps.mkdir(parents=True, exist_ok=True)
            _publish(apps / 'totk.desktop', entry, 0o644)
        except OSError as exc:
            errors.append(f'Applications: {exc}')
    if desktop:
        try:
            _publish(_desktop_dir() / 'totk.desktop', entry, 0o755)
        except (OSError, subprocess.TimeoutExpired) as exc:
            errors.append(f'Desktop: {exc}')
    return errors


def create_shortcuts(game_dir: Path, *, start_menu: bool, desktop: bool) -> list[str]:
    """Return individual failures so one unavailable folder does not block the other."""
    if sys.platform == 'linux' and (start_menu or desktop):
        return _linux_shortcuts(game_dir.absolute(), start_menu, desktop)
    errors = []
    if os.name == 'nt':
        exe = game_dir.absolute() / 'totk.exe'
        for enabled, csidl, name in ((start_menu, 2, 'Programs'), (desktop, 16, 'Desktop')):
            if enabled:
                try:
                    _save(_folder(csidl) / 'TotK Recomp.lnk', exe)
                except subprocess.TimeoutExpired:
                    errors.append(f'{name}: PowerShell timeout')
                except OSError as exc:
                    errors.append(f'{name}: {exc}')
    return errors
