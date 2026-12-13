"""One release check or a player-requested Setup download, run by the game's menu."""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path

REPO = 'valentderah/totk-pc-recomp'
WIN = os.name == 'nt'


def version(text):
    """Compare release numbers numerically, with a final release after all its candidates."""
    m = re.fullmatch(r'v?(\d+)\.(\d+)\.(\d+)(?:-rc(\d+))?', text)
    if not m:
        return None
    major, minor, patch, rc = m.groups()
    return int(major), int(minor), int(patch), rc is None, int(rc or 0)


def select(releases, current, channel):
    best = version(current.partition('+')[0])
    if not best or channel not in ('stable', 'preview'):
        raise ValueError('unknown build or channel')
    found = None
    for release in releases:
        tag = release['tag_name']
        number = version(tag)
        if release['draft'] or not number or number <= best:
            continue
        if channel == 'stable' and (release['prerelease'] or '-rc' in tag):
            continue
        ver = tag.removeprefix('v')
        names = [f'TotK-Setup-{ver}-windows.zip'] if WIN else [
            f'TotK-Setup-{ver}-x86_64-pgo.AppImage', f'TotK-Setup-{ver}-x86_64.AppImage',
            'TotK-Setup-x86_64.AppImage']
        assets = {asset['name']: asset for asset in release['assets']}
        for name in names:
            asset = assets.get(name)
            if asset and asset['size'] > 0 and re.fullmatch('sha256:[0-9a-f]{64}', asset.get('digest') or ''):
                found = tag, asset, release.get('body') or ''
                best = number
                break
    return found


def notes(body):
    body = re.sub(r'(?m)^> ?', '', body.replace('\r', ''))
    body = re.sub(r'(?m)^#+ |\*\*|`|\x00', '', body)
    data = body.strip().encode('utf-8')
    return data.decode() if len(data) < 4096 else data[:4092].decode('utf-8', 'ignore') + '...'


def report(path, phase, tag='', percent=0, body=''):
    # A menu poll must see a complete message, even while the next percentage is being written.
    tmp = path.with_name(path.name + '.tmp')
    tmp.write_text(f'{phase}\n{tag}\n{percent}\n{body}', encoding='utf-8', newline='\n')
    for attempt in range(5):
        try:
            tmp.replace(path)
            return
        except PermissionError:
            if attempt == 4:
                raise
            time.sleep(0.02)  # Windows cannot replace a file while a menu poll has it open.


def download(path, tag, asset, result):
    url = f'https://github.com/{REPO}/releases/download/{tag}/{asset["name"]}'
    size, written, percent = asset['size'], 0, 0
    digest = hashlib.sha256()
    with urllib.request.urlopen(url, timeout=30) as response, path.open('xb') as f:
        while chunk := response.read(1024 * 1024):
            written += len(chunk)
            if written > size:
                raise ValueError('oversized download')
            digest.update(chunk)
            f.write(chunk)
            if written * 100 // size != percent:
                percent = written * 100 // size
                report(result, 'downloading', tag, percent)
    if written != size or 'sha256:' + digest.hexdigest() != asset['digest']:
        raise ValueError('incomplete or corrupt download')


def unpack(archive, dest):
    # tools/make_release.py writes one directory containing Setup and all its dependencies.
    with zipfile.ZipFile(archive) as z:
        for name in z.namelist():
            if '\\' in name or ':' in name or name.startswith('/') or '..' in name.split('/'):
                raise ValueError('invalid release path')
        z.extractall(dest)
    setup, = dest.glob('*/TotK-Setup.exe')
    return setup


def install(folder, tag, asset, pid, result):
    cache = folder / 'build-cache'
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        package = Path(tmp) / 'download'
        download(package, tag, asset, result)
        if WIN:
            stage = Path(tmp) / 'setup'
            exe = unpack(package, stage).relative_to(stage)
            target = cache / 'update-setup'
            (stage / '.totk-download').touch()
            if (target / '.totk-download').is_file():
                shutil.rmtree(target)
            stage.rename(target)
            setup = target / exe
        else:
            # The installed game's rebuild command keeps using its AppImage. Preserve that file
            # until the new setup has written its own rebuild command, even if setup is cancelled.
            # Only reuse a directory created for these downloads. Older files directly in
            # build-cache have no ownership marker and may be a player's own Setup.
            images = cache / 'update-appimages'
            marker = images / '.totk-download'
            if images.exists() or images.is_symlink():
                if images.is_symlink() or marker.is_symlink() or not marker.is_file():
                    raise ValueError('unrecognized AppImage download directory')
            else:
                # Publish the directory and its ownership marker together.
                stage = Path(tmp) / 'images'
                stage.mkdir()
                (stage / marker.name).touch()
                stage.rename(images)

            # Desktop shortcuts may not inherit APPIMAGE. The first line of rebuild.txt
            # is the executable to preserve (steps.py write_rebuild_command).
            protected = set()
            if env.get('APPIMAGE'):
                protected.add(Path(env['APPIMAGE']).resolve())
            try:
                with (cache / 'rebuild.txt').open(encoding='utf-8') as command:
                    exe = command.readline().rstrip('\r\n')
            except FileNotFoundError:
                exe = ''
            if exe:
                protected.add((folder / exe).resolve())
            # Two slots normally suffice. A separate running Setup can occupy the other.
            for slot in range(1, 4):
                setup = images / f'update-{slot}.AppImage'
                if setup.resolve() not in protected:
                    break
            else:
                raise ValueError('no free AppImage download slot')
            package.chmod(0o755)
            package.replace(setup)
            for name in ('APPIMAGE', 'APPDIR', 'ARGV0', 'PYTHONPATH', 'TCL_LIBRARY', 'TK_LIBRARY'):
                env.pop(name, None)
    subprocess.Popen([setup, '--self-update', folder, '--wait-pid', pid], cwd=setup.parent, env=env,
                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run(folder, current, channel, pid, action, result):
    try:
        url = f'https://api.github.com/repos/{REPO}/releases?per_page=20'
        with urllib.request.urlopen(url, timeout=10) as response:
            found = select(json.load(response), current, channel)
        if action == 'check':
            if found:
                report(result, 'available', found[0], body=notes(found[2]))
            else:
                report(result, 'current')
        elif found and found[0] == action:
            report(result, 'downloading', action)
            install(folder, action, found[1], pid, result)
            report(result, 'ready', action, 100)
        else:
            report(result, 'failed')
    except Exception:
        report(result, 'failed')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve(), *sys.argv[2:6], Path(sys.argv[6]))
