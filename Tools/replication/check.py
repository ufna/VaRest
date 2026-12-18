"""Run stock Unreal travel, actor replication and RPCs on each VaRest driver."""
import argparse
import json
import os
import socket
import sys
from contextlib import contextmanager
from pathlib import Path
import re
import subprocess
import time


@contextmanager
def unreal(args, name, *options):
    log = args.out / (name + '.log')
    env = os.environ.copy()
    if sys.platform.startswith('linux'):
        source = args.editor.parents[2] / 'Source'
        paths = [source / 'ThirdParty/astcenc/Thunks', *sorted((source / 'Developer/TextureFormatOodle/Sdks').glob('*/redist/Linux'))]
        env['LD_LIBRARY_PATH'] = os.pathsep.join([str(p) for p in paths if p.is_dir()] +
                                                  list(filter(None, env.get('LD_LIBRARY_PATH', '').split(os.pathsep))))
    with log.open('w') as stream:
        process = subprocess.Popen([args.editor, args.project, *options, '-nullrhi', '-nosound', '-unattended',
                                    '-nopause', '-nosplash', '-NoAnalytics', '-NoCrashDialog', '-NoSteam',
                                    '-stdout', '-FullStdOutLogOutput', '-NoLogTimes', '-MULTIHOME=127.0.0.1'],
                                   cwd=args.editor.parent, env=env, stdout=stream, stderr=subprocess.STDOUT)
        try:
            yield process, log
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(12)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def wait_for(running, pattern, timeout=60):
    process, log = running
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        text = log.read_text(errors='replace')
        if match := re.search(pattern, text):
            return match
        if process.poll() is not None or any(x in text for x in ('Fatal error:', 'Assertion failed:', 'Network Failure:')):
            break
        time.sleep(0.2)
    raise RuntimeError(f'Missing {pattern} in {log}')


def check_admission(port, path):
    """Reject the wrong transport and nonlocal browser origins before Unreal admission."""
    for endpoint, origin, allowed in ((path + '-other', 'http://localhost', False),
                                      (path, 'http://localhost.invalid', False),
                                      (path, 'http://127.0.0.1:8080', True)):
        request = (f'GET {endpoint} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nOrigin: {origin}\r\n'
                   'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n'
                   'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n')
        with socket.create_connection(('127.0.0.1', port), timeout=5) as conn:
            conn.sendall(request.encode('ascii'))
            with conn.makefile('rb') as reply:
                try:
                    accepted = reply.readline(1024).startswith(b'HTTP/1.1 101 ')
                except ConnectionResetError:
                    accepted = False
            if accepted != allowed:
                raise RuntimeError(f'Unexpected WebSocket admission for {endpoint} from {origin}')


def run(args, kind, port):
    driver = f'VaRest{kind}NetDriver'
    override = '-NetDriverOverrides=/Script/VaRestNetDriver.' + driver
    target = f'127.0.0.1:{port}'
    simulation = ['-PktLoss=10', '-PktLag=35'] if args.emulate else []
    mode = "VaRestPsDataLab.RelayModelMode" if args.psdata else "NetProbe.NetProbeMode"
    marker = "VAREST_MODEL" if args.psdata else "VAREST_NET"
    with unreal(args, kind + '-server', '/Engine/Maps/Entry?game=/Script/' + mode,
                '-server', f'-port={port}', override, *simulation) as server:
        wait_for(server, rf'Listening on 127\.0\.0\.1:{port}/varest/')
        if args.emulate:
            wait_for(server, 'PktLoss set to 10')
            wait_for(server, 'PktLag set to 35')
        check_admission(port, '/varest/rtc' if kind == 'WebRTC' else '/varest/ws')
        pattern = rf'{marker}_CLIENT {driver} ([1-9][0-9]*)'
        if args.stage:
            folder = args.out / (kind + '-web')
            runner = args.editor.parents[2] / 'Platforms/Wasm/Build/Tools/web/webrun.py'
            subprocess.run([sys.executable, runner, 'run', '--stage', args.stage, '--fixture', 'boot',
                            '--out', folder, '--stop-after-ready', '14', '--chrome-arg=--enable-features=Vulkan',
                            '--chrome-arg=--use-angle=vulkan', f'--args={override} -VaRestNetProbe={port}'], check=True)
            result = json.loads((folder / 'result.json').read_text())
            codes = re.findall(pattern, (folder / 'console.log').read_text(errors='replace'))
            if not result.get('pass') or result['counters']['webgpu_errors'] or len(codes) != 1:
                raise RuntimeError(f'Expected one browser confirmation for {driver}, got {codes}')
            code = codes[0]
        else:
            for attempt in range(2):
                with unreal(args, f'{kind}-client-{attempt}', target, '-game', override, *simulation) as client:
                    code = wait_for(client, pattern)[1]
                    wait_for(server, rf'{marker}_SERVER {driver} {code}\b')
        wait_for(server, rf'{marker}_SERVER {driver} {code}\b')
        payload = 'PsData snapshot and delta' if args.psdata else 'challenge'
        print(f'{driver} replicated {payload} {code}, server and client RPCs passed', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('editor', 'project', 'out'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--stage', type=Path, help='Packaged WebRelay Wasm folder to run instead of a native client')
    parser.add_argument('--emulate', action='store_true', help='Simulate 10%% loss and 35 ms packet lag on native processes')
    parser.add_argument('--port', type=int, default=18782)
    parser.add_argument('--only', choices=('WebSocket', 'WebRTC'))
    parser.add_argument('--psdata', action='store_true', help='verify a UPsNetworkData snapshot and a model delta in the Relay lab')
    options = parser.parse_args()
    if options.psdata and options.stage:
        parser.error('Build the PsData lab for both peers. WebRelay does not include that module.')
    options.editor = options.editor.resolve()
    options.project = options.project.resolve()
    options.out.mkdir(parents=True, exist_ok=True)
    for index, name in enumerate(('WebSocket', 'WebRTC')):
        if options.only in (None, name):
            run(options, name, options.port + index)
