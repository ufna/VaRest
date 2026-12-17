"""Version the public web bundle after assembling the site and optional Unreal game."""
from hashlib import sha256
import json
from pathlib import Path
import re
import sys
import tempfile
import zipfile


def digest(data):
    return sha256(data).hexdigest()[:20]


def version_site(root):
    root = root.resolve()
    guard = Path(__file__).with_name('web-release.js').read_text(encoding='utf-8')
    # Only local shell references. Unreal owns the executable, data, cache keys
    # and integrity checks in wasm-cache.json. Leave its worker URL stable.
    reference = re.compile(r"""(["'])([\w./-]+\.(?:png|jpg|svg|css|js)|\.{1,2}/game\.html)(?:\?v=[\da-f]+)?\1""")

    def fingerprint(path):
        def replace(match):
            quote, name = match.groups()
            asset = (path.parent / name).resolve()
            if not asset.is_relative_to(root) or not asset.is_file():
                raise ValueError(f'Unresolved release asset {name} in {path.name}')
            return f'{quote}{name}?v={digest(asset.read_bytes())}{quote}'

        return reference.sub(replace, path.read_text(encoding='utf-8'))

    def entry(folder, script, extra=b''):
        # Version dependencies before the script which refers to them.
        path = folder / script
        path.write_text(fingerprint(path), encoding='utf-8')
        index = folder / 'index.html'
        html = fingerprint(index)
        release = digest(html.encode() + guard.encode() + extra)
        marker = f'<script data-release="{release}">{guard}</script>'
        if '<link ' not in html or '<script data-release=' in html:
            raise ValueError(f'Expected an unversioned page in {folder}')
        index.write_text(html.replace('<link ', marker + '\n<link ', 1), encoding='utf-8')
        (folder / 'version.json').write_text(json.dumps({'release': release}) + '\n', encoding='utf-8')

    entry(root, 'app.js')
    play = root / 'play'
    if play.is_dir():
        game = play / 'game.html'
        game.write_text(fingerprint(game), encoding='utf-8')
        runtime = b''.join(sha256((play / name).read_bytes()).digest() for name in
                           ('wasm-manifest.json', 'wasm-cache.json', 'wasm-tiers.json', 'sw.js', 'UECommandLine.txt'))
        entry(play, 'play.js', runtime)
        entry(play / 'duo', 'duo.js', runtime)


if __name__ == '__main__':
    archive = Path(sys.argv[1])
    with tempfile.TemporaryDirectory(dir=archive.parent) as temp:
        root = Path(temp)
        with zipfile.ZipFile(archive) as source:
            source.extractall(root)
        version_site(root)
        with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as output:
            for path in sorted(root.rglob('*')):
                if path.is_file():
                    output.write(path, path.relative_to(root))
