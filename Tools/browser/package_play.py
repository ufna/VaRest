"""Append the public Shipping game to a static site bundle for GitHub Pages."""
import argparse
import hashlib
import json
import re
from pathlib import Path
import zipfile

HERE = Path(__file__).resolve().parent


def check_textures(stage, index, cache):
    """Keep the phone cook in the published site, including after a desktop-only restage."""
    tag = re.search(r'<meta name="ue-texture-sets" content="([^"]+)">', index)
    if not tag or set(tag[1].split(';')) != {'bc=texture-compression-bc', 'astc=texture-compression-astc'}:
        raise ValueError('WebRelay needs both BC and ASTC. Package with -WasmAddTextureSet.')
    manifest = json.loads((stage / 'wasm-manifest.json').read_text())
    mounted = {row['url']: row['set'] for row in manifest if row.get('set')}
    cached = {row['url']: row['set'] for row in cache if row.get('set')}
    if mounted != cached or set(mounted.values()) != {'bc', 'astc'}:
        raise ValueError('Texture sets differ between the game and its cache')
    for key, name in mounted.items():
        if ('/Paks/ASTC/' in key) != (name == 'astc'):
            raise ValueError('Wrong texture set for ' + key)


def append_play(stage, site):
    stage = stage.resolve(strict=True)
    index = (stage / 'index.html').read_text(encoding='utf-8')
    if ('name="ue-sw-isolation" content="1"' not in index or
            'name="ue-query-args" content="all"' in index):
        raise ValueError('Public build requires worker isolation and restricted command-line arguments')
    index = index.replace('name="ue-query-args" content="safe"', 'name="ue-query-args" content="off"')
    index = index.replace('name="ue-browser-advice" content=""', 'name="ue-browser-advice" content="none"')
    index = index.replace('name="ue-touch-dpr" content="2"', 'name="ue-touch-dpr" content="1"')
    index = index.replace('name="ue-start" content="click"', 'name="ue-start" content="auto"')
    # A fallback for opening game.html directly on a touch device.
    index = index.replace('<head>', '<head><meta name="ue-orientation" content="any">', 1)
    cache = json.loads((stage / 'wasm-cache.json').read_text())
    wasm = [row['url'] for row in cache if row['url'].endswith('.wasm')]
    if wasm != ['WebRelay/Binaries/Wasm/WebRelay-Wasm-Shipping.wasm']:
        raise ValueError('Expected only the Shipping WebRelay executable')
    check_textures(stage, index, cache)
    files = {'UECommandLine.txt', 'NOTICES.txt', 'wasm-tiers.json', 'wasm-manifest.json'}
    files.update(p.name for p in stage.glob('wasm-*.js'))
    for entry in cache:
        key = entry['url']
        path = stage / key
        if not path.resolve().is_relative_to(stage) or key != path.relative_to(stage).as_posix() or '..' in path.parts:
            raise ValueError(key)
        if path.suffix not in {'.ini', '.bin', '.pak', '.utoc', '.ucas', '.js', '.wasm'}:
            raise ValueError(key)
        with path.open('rb') as f:
            if hashlib.file_digest(f, 'sha1').hexdigest() != entry['sha1']:
                raise ValueError('Changed after staging: ' + key)
        entry['br'] = 0  # Pages does not map precompressed siblings to Content-Encoding
        files.add(key)
    worker = (HERE / 'relay-worker.js').read_text() + '\n' + (stage / 'sw.js').read_text()
    with zipfile.ZipFile(site, 'a', zipfile.ZIP_DEFLATED) as archive:
        if any(name.startswith('play/') for name in archive.namelist()):
            raise ValueError('Rebuild the site zip before adding WebRelay')
        for key in sorted(files):
            path = stage / key
            if path.is_symlink() or path.stat().st_size >= 100 * 1024**2:
                raise ValueError('Not a Pages asset: ' + key)
            archive.write(path, 'play/' + key)
        archive.writestr('play/pilot.json', '{"online":true,"displayName":"Pilot"}\n')
        archive.write(HERE / 'play.html', 'play/index.html')
        for name in ('play.css', 'play.js'):
            archive.write(HERE / name, 'play/' + name)
        archive.write(HERE.parents[1] / 'Source/VaRestBrowser/Web/varest-browser.js', 'play/varest-browser.js')
        for name in ('index.html', 'duo.css', 'arena.js', 'duo.js'):
            archive.write(HERE.parent / 'duo/web' / name, 'play/duo/' + name)
        archive.writestr('play/game.html', index)
        archive.writestr('play/sw.js', worker)
        archive.writestr('play/wasm-cache.json', json.dumps(cache))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', type=Path)
    parser.add_argument('site', type=Path)
    args = parser.parse_args()
    append_play(args.stage, args.site)
