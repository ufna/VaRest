"""Exercise a homepage rollout and failed updates without network access."""
import gzip
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import tempfile
import unittest
import zipfile


HERE = Path(__file__).resolve().parent
SITE = HERE.parents[1] / 'Artifacts/VaRest2-site.zip'
installer = runpy.run_path(str(HERE / 'publish.py'))
publish = installer['publish']


class Publishing(unittest.TestCase):
    def test_rollout(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            current = root / 'current'
            full = root / 'full.zip'
            shutil.copyfile(SITE, full)
            wasm = 'WebRelay/Binaries/Wasm/WebRelay-Wasm-Shipping.wasm'
            with zipfile.ZipFile(full, 'a') as z:
                for folder, script in [('play/', 'play.js'), ('play/duo/', 'duo.js')]:
                    z.writestr(folder + 'version.json', z.read('version.json'))
                    z.writestr(folder + script, z.read('app.js'))
                    z.writestr(folder + 'index.html', z.read('index.html').replace(b'app.js?', script.encode() + b'?'))
                for filename in ['game.html', 'sw.js', 'wasm-tiers.json', 'UECommandLine.txt']:
                    z.writestr('play/' + filename, 'fixture')
                cache = []
                for path, texture in [(wasm, None), ('desktop.pak', 'bc'), ('phone.pak', 'astc')]:
                    data = path.encode()
                    z.writestr('play/' + path, data)
                    cache.append(dict(url=path, size=len(data), sha1=hashlib.sha1(data).hexdigest(), set=texture))
                z.writestr('play/wasm-cache.json', json.dumps(cache))
                z.writestr('play/wasm-manifest.json', json.dumps(cache[1:]))
            with self.assertRaises(FileNotFoundError):
                publish(root, SITE)
            publish(root, full)
            first = current.resolve()
            game = (current / 'play').resolve()
            image = root / 'poster.jpg'
            image.write_bytes(b'poster')
            installer['publish_media'](root, image)
            publish(root, SITE)
            self.assertNotEqual(first, current.resolve())
            self.assertEqual(game, (current / 'play').resolve())
            self.assertTrue((first / 'play/duo/index.html').is_file())
            self.assertEqual(gzip.decompress((game / (wasm + '.gz')).read_bytes()), wasm.encode())
            self.assertEqual(next((root / 'media').iterdir()).read_bytes(), b'poster')

            stable = current.resolve()
            for name in ['../escaped.txt', 'play/sw.js', 'missing.jpg']:
                broken = root / 'bad.zip'
                shutil.copyfile(SITE, broken)
                with zipfile.ZipFile(broken, 'a') as z:
                    z.writestr(name, b'version https://git-lfs.github.com/spec/v1\n' if name == 'missing.jpg' else b'bad')
                with self.assertRaises((ValueError, FileNotFoundError)):
                    publish(root, broken)
                self.assertEqual(stable, current.resolve())


if __name__ == '__main__':
    unittest.main()
