"""Offline tests of the Setup download and handoff. Run with python tests/installer_updates_test.py."""
import hashlib
import io
import json
import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from installer import updates  # noqa: E402


def release(tag, data=b'example'):
    asset = dict(size=len(data), digest='sha256:' + hashlib.sha256(data).hexdigest())
    return dict(tag_name=tag, prerelease='-rc' in tag, draft=False, body='### Changes\r\n**Fixed**',
                assets=[dict(asset, name=f'TotK-Setup-{tag[1:]}-{suffix}')
                        for suffix in ('windows.zip', 'x86_64-pgo.AppImage')])


def package(name='Setup/TotK-Setup.exe'):
    archive = io.BytesIO()
    with zipfile.ZipFile(archive, 'w') as z:
        z.writestr(name, b'test')
    return archive.getvalue()


class Updates(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name) / 'install folder'
        (self.folder / 'build-cache').mkdir(parents=True)
        self.result = self.folder / 'status'
        self.launch = self.enterContext(patch.object(updates.subprocess, 'Popen'))
        self.fetch = self.enterContext(patch.object(updates.urllib.request, 'urlopen'))
        self.enterContext(patch.object(updates, 'WIN', True))

    def request(self, releases, action='check', payload=b''):
        self.fetch.side_effect = [io.BytesIO(json.dumps(releases).encode()), io.BytesIO(payload)]
        updates.run(self.folder, '0.5.2+abcd', 'stable', '123', action, self.result)
        return self.result.read_text(encoding='utf-8').splitlines()

    def test_channels(self):
        releases = [release('v0.5.10-rc10'), release('v0.5.10-rc2'), release('v0.5.9'),
                    dict(release('v0.6.0'), draft=True), dict(release('v0.7.0'), assets=[])]
        self.assertEqual(self.request(releases), ['available', 'v0.5.9', '0', 'Changes', 'Fixed'])
        self.assertEqual(updates.select(releases, '0.5.9', 'preview')[0], 'v0.5.10-rc10')
        self.assertIsNone(updates.select(releases, '0.5.10', 'preview'))
        self.assertIsNone(updates.select(releases, '0.5.10-rc2', 'stable'))
        self.assertEqual(self.request([release('v0.5.2')])[0], 'current')
        self.launch.assert_not_called()

    def test_windows(self):
        data = package()
        tag = 'v0.5.3'
        self.assertEqual(self.request([release(tag, data)], tag, data), ['ready', tag, '100'])
        setup, *args = self.launch.call_args.args[0]
        self.assertEqual(setup.read_bytes(), b'test')
        self.assertEqual(args, ['--self-update', self.folder, '--wait-pid', '123'])
        self.assertTrue(self.fetch.call_args.args[0].endswith('/v0.5.3/TotK-Setup-0.5.3-windows.zip'))

    def test_linux(self):
        tag = 'v0.5.3'
        old = self.folder / 'build-cache' / 'update-1.AppImage'
        old.write_bytes(b'old')
        with patch.object(updates, 'WIN', False), patch.dict(os.environ, APPIMAGE=str(old)):
            self.assertEqual(self.request([release(tag)], tag, b'example')[0], 'ready')
        self.assertEqual(old.read_bytes(), b'old')
        self.assertEqual(self.launch.call_args.args[0][0].read_bytes(), b'example')
        self.assertNotIn('APPIMAGE', self.launch.call_args.kwargs['env'])

    def test_linux_preserves_existing_images(self):
        cache = self.folder / 'build-cache'
        files = [cache / f'update-{i}.AppImage' for i in (1, 2)]
        for path in files:
            path.write_bytes(b'keep')
        with patch.object(updates, 'WIN', False), patch.dict(os.environ, APPIMAGE='/other/Setup.AppImage'):
            self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'ready')
        self.assertEqual([path.read_bytes() for path in files], [b'keep', b'keep'])
        self.assertEqual(self.launch.call_args.args[0][0].read_bytes(), b'example')

    def test_linux_alternates_downloads(self):
        active = self.folder / 'original.AppImage'
        active.write_bytes(b'original')
        paths = []
        for data in (b'first', b'second', b'third'):
            previous = active.read_bytes()
            with patch.object(updates, 'WIN', False), patch.dict(os.environ, APPIMAGE=str(active)):
                self.assertEqual(self.request([release('v0.5.3', data)], 'v0.5.3', data)[0], 'ready')
            self.assertEqual(active.read_bytes(), previous)
            active = self.launch.call_args.args[0][0]
            self.assertEqual(active.read_bytes(), data)
            paths.append(active)
        self.assertEqual(paths[0], paths[2])
        self.assertNotEqual(paths[0], paths[1])

    def test_linux_shortcut_preserves_rebuild_image(self):
        cache = self.folder / 'build-cache'
        with patch.object(updates, 'WIN', False), patch.dict(os.environ):
            os.environ.pop('APPIMAGE', None)
            for data in (b'first', b'second', b'third'):
                self.assertEqual(self.request([release('v0.5.3', data)], 'v0.5.3', data)[0], 'ready')
                setup = self.launch.call_args.args[0][0]
                if data != b'first':
                    self.assertEqual(active.read_bytes(), previous)
                active, previous = setup, data
                (cache / 'rebuild.txt').write_text(f'{setup}\n--rebuild\n{self.folder}\n', encoding='utf-8')

    def test_linux_preserves_running_and_rebuild_images(self):
        cache = self.folder / 'build-cache'
        images = cache / 'update-appimages'
        images.mkdir()
        (images / '.totk-download').touch()
        first, second = (images / f'update-{i}.AppImage' for i in (1, 2))
        first.write_bytes(b'running')
        second.write_bytes(b'rebuild')
        (cache / 'rebuild.txt').write_text(str(second.relative_to(self.folder)), encoding='utf-8')
        with patch.object(updates, 'WIN', False), patch.dict(os.environ, APPIMAGE=str(first)):
            self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'ready')
        self.assertEqual(first.read_bytes(), b'running')
        self.assertEqual(second.read_bytes(), b'rebuild')
        self.assertEqual(self.launch.call_args.args[0][0].read_bytes(), b'example')

    def test_linux_marker_failure_allows_retry(self):
        with patch.object(updates, 'WIN', False):
            with patch.object(Path, 'touch', side_effect=OSError('interrupted')):
                self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'failed')
            self.assertFalse((self.folder / 'build-cache' / 'update-appimages').exists())
            self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'ready')

    def test_linux_refuses_unmarked_directory(self):
        folder = self.folder / 'build-cache' / 'update-appimages'
        folder.mkdir()
        old = folder / 'update-1.AppImage'
        old.write_bytes(b'keep')
        with patch.object(updates, 'WIN', False):
            self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'failed')
        self.assertEqual(old.read_bytes(), b'keep')
        self.launch.assert_not_called()

    @unittest.skipIf(os.name == 'nt', 'Linux directory symlink')
    def test_linux_refuses_linked_directory(self):
        cache = self.folder / 'build-cache'
        other = self.folder / 'other'
        other.mkdir()
        (other / '.totk-download').touch()
        (cache / 'update-appimages').symlink_to(other, target_is_directory=True)
        with patch.object(updates, 'WIN', False):
            self.assertEqual(self.request([release('v0.5.3')], 'v0.5.3', b'example')[0], 'failed')
        self.assertEqual(list(other.iterdir()), [other / '.totk-download'])
        self.launch.assert_not_called()

    def test_bad_download(self):
        tag = 'v0.5.3'
        data = package()
        for bad in (data[:-1], data + b'x', b'x' + data[1:]):
            self.assertEqual(self.request([release(tag, data)], tag, bad)[0], 'failed')
        unsafe = package('../outside.exe')
        self.assertEqual(self.request([release(tag, unsafe)], tag, unsafe)[0], 'failed')
        self.assertEqual(self.request([release('v0.5.4')], tag)[0], 'failed')
        self.launch.assert_not_called()

    def test_offline(self):
        self.fetch.side_effect = TimeoutError
        updates.run(self.folder, '0.5.2', 'stable', '123', 'check', self.result)
        self.assertEqual(self.result.read_bytes(), b'failed\n\n0\n')
        self.launch.assert_not_called()


if __name__ == '__main__':
    unittest.main()
