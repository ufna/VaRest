"""Install a VaRest site ZIP on the static host without touching other sites."""
import argparse
import fcntl
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time
import zipfile


def digest(path, algorithm='sha256'):
    with path.open('rb') as f:
        return hashlib.file_digest(f, algorithm).hexdigest()


def publish_media(root, asset):
    extension = asset.suffix.lower()
    if extension not in {'.mp4', '.webm', '.webp', '.png', '.jpg'}:
        raise ValueError('Unsupported public media format')
    with asset.open('rb') as f:
        header = f.read(128)
        if not header or header.startswith(b'version https://git-lfs.github.com/spec/'):
            raise ValueError('Expected media bytes')
    media = root / 'media'
    media.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        copy = Path(tmp) / 'upload'
        shutil.copyfile(asset, copy)
        target = media / (digest(copy) + extension)
        copy.replace(target)
    print('https://varest.ufna.dev/media/' + target.name)


def extract(archive, dest):
    with zipfile.ZipFile(archive) as source:
        for item in source.infolist():
            name = item.filename
            if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9._/-]*', name) or any(
                    part.startswith('.') or not part for part in name.split('/')):
                raise ValueError(f'Invalid public path {name}')
            path = dest / name
            if path.suffix not in {'.html', '.css', '.js', '.xml', '.txt', '.svg', '.png',
                                   '.jpg', '.json', '.wasm', '.pak', '.utoc', '.ucas', '.ini', '.bin'}:
                raise ValueError(f'Unexpected file {name}')
            path.parent.mkdir(parents=True, exist_ok=True)
            with source.open(item) as src, path.open('xb') as out:
                header = src.read(128)
                if header.startswith(b'version https://git-lfs.github.com/spec/'):
                    raise ValueError(f'LFS pointer in {name}')
                out.write(header)
                shutil.copyfileobj(src, out)


def check_page(folder, script):
    release = json.loads((folder / 'version.json').read_text())['release']
    html = (folder / 'index.html').read_text()
    if not re.fullmatch('[a-f0-9]{20}', release) or f'data-release="{release}"' not in html:
        raise ValueError(f'Inconsistent version in {folder}')
    if f'{script}?v={digest(folder / script)[:20]}' not in html:
        raise ValueError(f'Stale script in {folder}')


def check_play(play):
    check_page(play, 'play.js')
    check_page(play / 'duo', 'duo.js')
    for name in ('game.html', 'sw.js', 'wasm-manifest.json', 'wasm-tiers.json', 'UECommandLine.txt'):
        if not (play / name).is_file():
            raise ValueError(f'Missing {name}')
    entries = json.loads((play / 'wasm-cache.json').read_text())
    cache = {item['url']: item for item in entries}
    wasm = 'WebRelay/Binaries/Wasm/WebRelay-Wasm-Shipping.wasm'
    if wasm not in cache or len(cache) != len(entries):
        raise ValueError('Missing Shipping Wasm or repeated game file')
    for item in json.loads((play / 'wasm-manifest.json').read_text()):
        if any(cache[item['url']].get(key) != item.get(key) for key in ('sha1', 'size', 'set')):
            raise ValueError('Game manifest differs from cache')
    if {entry['set'] for entry in entries if entry.get('set')} != {'bc', 'astc'}:
        raise ValueError('Missing desktop or mobile textures')
    for entry in entries:
        path = (play / entry['url']).resolve()
        if (not path.is_relative_to(play.resolve()) or path.stat().st_size != entry['size']
                or digest(path, 'sha1') != entry['sha1']):
            raise ValueError(f'Unmatched cache entry {path.name}')
    return play / wasm


def publish(root, archive):
    root = root.resolve(strict=True)
    games = root / 'games'
    releases = root / 'releases'
    current = root / 'current'
    for folder in (games, releases, root / 'media'):
        folder.mkdir(exist_ok=True)
    prefix = time.strftime('%Y%m%d-%H%M%S-', time.gmtime())
    with (root / '.publish.lock').open('a') as lock, tempfile.TemporaryDirectory(dir=root, prefix=prefix) as tmp:
        fcntl.flock(lock, fcntl.LOCK_EX)
        stage = Path(tmp) / 'www'
        stage.mkdir()
        extract(archive, stage)
        check_page(stage, 'app.js')
        for name in ('index.html', 'app.js', 'style.css'):
            for asset in re.findall(r'/media/([a-f0-9]{64}\.\w+)', (stage / name).read_text()):
                if digest(root / 'media' / asset) != asset[:64]:
                    raise ValueError(f'Invalid media file {asset}')
        play = stage / 'play'
        if play.is_dir():
            wasm = check_play(play)
            with wasm.open('rb') as src, gzip.open(str(wasm) + '.gz', 'wb', compresslevel=6) as out:
                shutil.copyfileobj(src, out)
            game = games / Path(tmp).name
            play.rename(game)
        else:
            game = (current / 'play').resolve(strict=True)
            if game.parent != games:
                raise ValueError('Unexpected current game location')
            check_play(game)
        play.symlink_to('../../games/' + game.name)
        release = releases / Path(tmp).name
        stage.rename(release)
        link = Path(tmp) / 'next'
        link.symlink_to(release.relative_to(root))
        link.replace(current)
        print(f'Published {release.name} with games from {game.name}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file', type=Path)
    parser.add_argument('--root', type=Path, default=Path('/var/www/varest.ufna.dev'))
    parser.add_argument('--media', action='store_true', help='publish one immutable promo asset')
    parser.add_argument('--receive', metavar='SHA256', help='read and verify the upload from stdin')
    args = parser.parse_args()
    os.umask(0o022)
    install = publish_media if args.media else publish
    if args.receive:
        with tempfile.TemporaryDirectory(dir=args.root) as tmp:
            upload = Path(tmp) / ('upload' + args.file.suffix)
            with upload.open('wb') as out:
                shutil.copyfileobj(sys.stdin.buffer, out)
            if digest(upload) != args.receive:
                raise ValueError('Upload checksum mismatch')
            install(args.root, upload)
    else:
        install(args.root, args.file)
