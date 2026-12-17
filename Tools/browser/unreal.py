"""Stage the WebRelay game or start its loopback fixtures, independent of the UE web server."""
import argparse
import asyncio
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def prepare(output, replication=False):
    output = output.expanduser().resolve()
    if output.exists() or ROOT in output.parents:
        raise SystemExit('Choose a new project directory outside the repository.')
    shutil.copytree(HERE / 'WebRelay', output, ignore=shutil.ignore_patterns(
        'Intermediate', 'Saved', 'Binaries', 'DerivedDataCache', 'Plugins'))
    (output / 'Content').mkdir(exist_ok=True)
    subprocess.run([sys.executable, '-IB', ROOT / 'Tools/package_source.py',
                    output / 'Plugins', '--browser', '--socketio', '--webrtc', '--inspector',
                    *(['--netdriver'] if replication else [])], check=True)
    if replication:
        shutil.copytree(ROOT / 'Tools/replication/NetProbe', output / 'Plugins/NetProbe',
                        ignore=shutil.ignore_patterns('Binaries', 'Intermediate'))
        project = output / 'WebRelay.uproject'
        data = json.loads(project.read_text())
        data['Plugins'].append({'Name': 'NetProbe', 'Enabled': True, 'PlatformAllowList': ['Wasm']})
        project.write_text(json.dumps(data, indent=4) + '\n')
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

    seen = set()

    def cors(handler):
        origin = handler.headers.get('Origin', '')
        if not GameEcho.allowed_origin(origin.encode()):
            handler.send_json(403, {})
            return
        headers = [('Access-Control-Allow-Origin', origin), ('Cross-Origin-Resource-Policy', 'cross-origin')]
        if handler.command == 'OPTIONS':
            handler.send_json(200, {}, headers + [('Access-Control-Allow-Methods', 'GET, PUT, POST'),
                ('Access-Control-Allow-Headers', 'Content-Type, Idempotency-Key, X-VaRest-Version')])
            return
        return headers

    def profile(handler, match):
        headers = cors(handler)
        if not headers:
            return
        if handler.command == 'PUT':
            ok = json.loads(handler.body) == {'open': True}
            handler.send_json(200 if ok else 422, {'ok': ok}, headers)
        elif match[1] not in seen:
            if len(seen) >= 128:
                seen.clear()
            seen.add(match[1])
            handler.send_json(503, {}, headers)
        else:
            handler.send_json(200, {'online': True, 'certificateHash': pin},
                              headers + [('Cache-Control', 'public, max-age=60')])

    pending = {}
    lock = threading.Lock()

    def stream(handler, match):
        headers = cors(handler)
        if not headers:
            return
        headers.append(('Cache-Control', 'no-store'))
        if handler.path == '/web-stream/cancel':
            return handler.send_bytes(200, b'data: first\n\ndata: second\n\n', 'text/event-stream', headers)

        key, kind = match.groups()
        if kind == 'ack':
            with lock:
                ack = pending.get(key)
                if ack:
                    ack.set()
            return handler.send_json(200 if ack else 404, {}, headers)

        if kind == 'events':
            if handler.command != 'POST' or handler.headers.get('Accept') != 'text/event-stream':
                return handler.send_json(400, {}, headers)
            mime = 'text/event-stream; charset=utf-8'
            prefix = (b'id: 1\r\nevent: order\r\ndata: Caf\xc3', b'\xa9\r\ndata: Dock 7\r', b'\n\r\n')
            tail = b'id: 2\nevent: order\ndata: Launch\n\n'
        else:
            mime, prefix, tail = 'application/octet-stream', (b'\x2a\x00',), b'\xff\x07'

        # A buffered implementation cannot acknowledge the prefix. Never send
        # the tail on timeout, so even a client ignoring truncation fails.
        with lock:
            if key in pending or len(pending) >= 32:
                return handler.send_json(409, {}, headers)
            pending[key] = ack = threading.Event()
        try:
            handler.send_response(200)
            for name, value in headers:
                handler.send_header(name, value)
            handler.send_header('Content-Type', mime)
            handler.send_header('Content-Length', str(sum(map(len, prefix)) + len(tail)))
            handler.end_headers()
            for part in prefix:
                handler.wfile.write(part)
                handler.wfile.flush()
            if ack.wait(8):
                handler.wfile.write(tail)
            else:
                handler.close_connection = True
        finally:
            with lock:
                del pending[key]

    peer.server.register_route(('GET', 'OPTIONS'), r'/web-stream/cancel', stream)
    peer.server.register_route(('GET', 'POST', 'OPTIONS'), r'/web-stream/([a-fA-F0-9]{32})/(events|bytes|ack)', stream)
    peer.server.register_route(('GET', 'OPTIONS'), r'/web-profile/([a-fA-F0-9]{32})', profile)
    peer.server.register_route(('PUT', 'OPTIONS'), r'/web-presence', profile)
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
    for marker in ('HTTP retry=2', 'HTTP cache=hit', 'HTTP offline=queued', 'HTTP replay=delivered',
                   'HTTP sse=early', 'HTTP bytes=early', 'HTTP stream=canceled',
                   'WORKER isolated=1 grew=1', 'SOCKET echo', 'SIO joined'):
        if console.count('VAREST_WEB_' + marker) != 1:
            raise SystemExit('Expected one WebRelay check: ' + marker)
    print('WebRelay PASS', result['tier']['ran'], result['markers_s']['ready'], 's to READY,',
          result['bytes']['before_ready'], 'bytes before READY')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    stage = commands.add_parser('prepare')
    stage.add_argument('output', type=Path)
    stage.add_argument('--replication', action='store_true')
    commands.add_parser('serve')
    commands.add_parser('check').add_argument('directory', type=Path)
    args = parser.parse_args()
    if args.command == 'prepare':
        prepare(args.output, args.replication)
    elif args.command == 'check':
        check(args.directory)
    else:
        serve()
