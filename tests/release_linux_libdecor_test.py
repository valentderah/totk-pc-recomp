"""Exercise the Linux release's library lookup with an older libdecor behind SDL (#512)."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))


@unittest.skipUnless(sys.platform.startswith('linux') and all(shutil.which(t) for t in ('clang', 'ld.lld', 'ldd')),
                     'needs Linux, clang, lld and ldd')
class ReleaseLibraries(unittest.TestCase):
    def test_sdl_uses_bundled_decor(self):
        import build_game
        from installer import layout, steps

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sibling = root / 'bin'
            sibling.mkdir()
            old = root / 'old'
            old.mkdir()
            sdl, decor = layout.release_layout(root).dlls
            self.assertEqual(decor.name, 'libdecor-0.so.0')
            env = dict(os.environ, LD_BIND_NOW='1')
            env.pop('LD_LIBRARY_PATH', None)

            def build(dest, code, *args):
                subprocess.run(['clang', '-fuse-ld=lld', '-x', 'c', '-', '-o', str(dest), *args],
                               input=code, text=True, check=True, env=env)

            build(old / decor.name, 'void old(void) {}', '-shared', '-Wl,-soname,' + decor.name)
            build(decor, 'void libdecor_frame_get_min_content_size(void) {}', '-shared', '-Wl,-soname,' + decor.name)
            build(sdl, 'extern void libdecor_frame_get_min_content_size(void);'
                  'void init(void) { libdecor_frame_get_min_content_size(); }',
                  '-shared', '-Wl,-soname,' + sdl.name, '-L' + str(sibling), '-l:' + decor.name, '-Wl,-rpath,' + str(old))
            exe = sibling / 'probe'
            main = 'extern void init(void); int main(void) { init(); }'
            link = ['-Wl,--as-needed', '-Wl,-rpath,$ORIGIN', '-L' + str(sibling), '-l:' + sdl.name]
            build(exe, main, *link)
            result = subprocess.run([exe], capture_output=True, text=True, env=env)
            self.assertEqual(result.returncode, 127)
            self.assertIn('libdecor_frame_get_min_content_size', result.stderr)
            build(exe, main, *link, *build_game.DECOR_LINK)
            subprocess.run([exe], check=True, env=env)
            old.rename(root / 'unavailable')
            self.assertEqual(steps.missing_libraries((sdl, decor)), [])


if __name__ == '__main__':
    unittest.main()
