"""Exercise the standalone menu on a graphical desktop with Vulkan 1.3.

Run with the path to a built totk executable. The menu hook visits every visible page and closes the
window. Only the normal close path saves the edited value. Keep the executable and its ini
together in a disposable directory so this never changes the player's settings.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('exe', type=Path)
    source = parser.parse_args().exe.resolve(strict=True)
    build = Path(__file__).resolve().parents[1] / 'build'
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build, prefix='config-test-') as tmp:
        folder = Path(tmp)
        exe = folder / source.name
        shutil.copy2(source, exe)
        env = {k: v for k, v in os.environ.items() if not k.startswith('TOTK_')}
        search = 'PATH' if os.name == 'nt' else 'LD_LIBRARY_PATH'
        env[search] = os.pathsep.join(filter(None, (str(source.parent), env.get(search))))
        env.update(TOTK_MENU_TEST='1:3', TOTK_MENU_TEST_SET='2:FULLSCREEN=1', TOTK_BACKGROUND_WINDOW='1')
        ini = folder / 'totk.ini'
        ini.write_text('[display]\nfullscreen = 0\n[language]\nmenu_lang = ru\n', encoding='utf-8')
        subprocess.run([exe, '--config', '--profile', str(folder / 'profile')], cwd=folder,
                       env=env, check=True, timeout=45)
        saved = ini.read_text(encoding='utf-8')
        if 'fullscreen = 1' not in saved.splitlines() or 'menu_lang = ru' not in saved.splitlines():
            raise SystemExit('The settings window did not persist the change and preserve the menu language')
        print('Config window closed and saved settings')


if __name__ == '__main__':
    main()
