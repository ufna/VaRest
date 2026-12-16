"""Stage the WebRelay game or start its loopback fixtures, independent of the UE web server."""
import argparse
import asyncio
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def prepare(output):
    output = output.expanduser().resolve()
    if output.exists() or ROOT in output.parents:
        raise SystemExit('Choose a new project directory outside the repository.')
    shutil.copytree(HERE / 'WebRelay', output, ignore=shutil.ignore_patterns(
        'Intermediate', 'Saved', 'Binaries', 'DerivedDataCache', 'Plugins'))
    (output / 'Content').mkdir(exist_ok=True)
    subprocess.run([sys.executable, '-IB', ROOT / 'Tools/package_source.py',
                    output / 'Plugins', '--browser', '--socketio', '--webrtc', '--inspector'], check=True)
    # UE scans cooked data for the build user's login. On the author's machine both
    # public URLs match it. These editor-only links aren't needed by the test game.
    descriptor = output / 'Plugins/VaRest/VaRest.uplugin'
    plugin = json.loads(descriptor.read_text())
    for key in ('DocsURL', 'CreatedByURL'):
        plugin.pop(key, None)
    descriptor.write_text(json.dumps(plugin, indent=4) + '\n')
    print(output / 'WebRelay.uproject')


def serve():
    sys.path.insert(0, str(HERE))
    import peer

    class GameEcho(peer.Echo):
        @staticmethod
        def allowed_origin(value):
            return re.fullmatch(rb'http://(?:localhost|127\.0\.0\.1)(?::[0-9]{1,5})?', value) is not None

    config, pin = peer.transport()

    def profile(handler, _):
        origin = handler.headers.get('Origin', '')
        if not GameEcho.allowed_origin(origin.encode()):
            handler.send_json(403, {})
            return
        handler.send_json(200, {'online': True, 'certificateHash': pin}, [
            ('Access-Control-Allow-Origin', origin), ('Vary', 'Origin'),
            ('Cache-Control', 'no-store'), ('Cross-Origin-Resource-Policy', 'cross-origin')])

    peer.server.register_route(('GET',), r'/web-profile', profile)
    try:
        asyncio.run(peer.run_peers(config, GameEcho, 'WebRelay ready on http://127.0.0.1:18773'))
    except KeyboardInterrupt:
        pass


def check(directory):
    result = json.loads((directory / 'result.json').read_text())
    console = (directory / 'console.log').read_text(errors='replace')
    if not result.get('pass') or result['counters']['webgpu_errors'] != 0:
        raise SystemExit('UE boot or WebGPU failed')
    # A running engine also reports READY when the game cannot reach Relay.
    outcomes = re.findall(r'VAREST_WEB_RESULT (\w+)', console)
    if outcomes != ['PASS']:
        raise SystemExit(f'Expected one successful WebRelay run, observed {outcomes}')
    if 'VAREST_WEB_WORKER isolated=1 grew=1' not in console:
        raise SystemExit('Missing game worker and heap growth check')
    print('WebRelay PASS', result['tier']['ran'], result['markers_s']['ready'], 's to READY,',
          result['bytes']['before_ready'], 'bytes before READY')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('prepare').add_argument('output', type=Path)
    commands.add_parser('serve')
    commands.add_parser('check').add_argument('directory', type=Path)
    args = parser.parse_args()
    if args.command == 'prepare':
        prepare(args.output)
    elif args.command == 'check':
        check(args.directory)
    else:
        serve()
