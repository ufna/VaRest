"""Verify VaRest's public contract in the UE6 CLI, live VM probe or game world."""
import argparse
import json
from contextlib import contextmanager, nullcontext
from pathlib import Path
import subprocess
import sys
import tempfile
import threading

HERE = Path(__file__).resolve().parent
LAB = 'VaRestVerseLab'
CONTRACT = HERE / LAB / 'Source' / LAB / 'Verse/VaRestLab/Relay.native.verse'


@contextmanager
def fixture(travel=False):
    sys.path.insert(0, str(HERE.parents[1] / 'Demo'))
    import relay
    with relay.make_service() as service:
        release = threading.Event()
        if travel:
            import server
            waiting = threading.Event()
            finished = threading.Event()

            def held(handler, _):
                waiting.set()
                if not release.wait(15):
                    return
                try:
                    handler.send_json(200, {'late': True})
                except (BrokenPipeError, ConnectionResetError):
                    return  # A canceled request cannot prove late delivery.
                finished.set()

            def resume(handler, _):
                if not waiting.is_set():
                    handler.send_json(409, {})
                    return
                release.set()
                handler.send_json(200 if finished.wait(5) else 504, {})

            server.register_route(('GET',), r'/handoff', held)
            server.register_route(('GET',), r'/release', resume)
        thread = threading.Thread(target=service.serve_forever, daemon=True)
        thread.start()
        try:
            yield
        finally:
            release.set()
            service.shutdown()
            thread.join()


def native_access(engine, project):
    """Check a public package first, then isolate the single native declaration."""
    packages = json.loads(project.read_text(encoding='utf-8-sig'))['packages']
    compiler = engine.resolve() / 'Binaries/Linux/VerseCompilerCmd'
    with tempfile.TemporaryDirectory() as work:
        base = Path(work)
        source = base / 'Verse/VaRestLab'
        source.mkdir(parents=True)
        for index, package in enumerate(packages):
            settings = package['desc']['settings']
            dest = base / f'out{index}'
            dest.mkdir()
            settings['vniDestDir'] = str(dest)
        lab, = [pkg['desc'] for pkg in packages if pkg['desc']['name'] == f'{LAB}/{LAB}']
        if lab['settings']['verseScope'] != 'PublicUser' or lab['settings']['versePath'] != '/ufna.dev':
            raise ValueError('Expected the VaRest PublicUser package at /ufna.dev')
        lab['dirPath'] = str(source.parent)
        test = base / 'VNI.vproject'
        test.write_text(json.dumps({'packages': packages}))
        command = [compiler, test, '-module=VerseNativeInterfaceGen', f'-basedir={base}', '-log']
        (source / CONTRACT.name).write_bytes(CONTRACT.read_bytes())
        subprocess.run(command, cwd=base, timeout=60, check=True)
        print('VAREST_VERSE_PUBLIC PASS', flush=True)
        (source / 'Probe.native.verse').write_text('Echo<native><public>(Value:int)<computes>:int\n')
        result = subprocess.run(command, cwd=base, timeout=60, encoding='utf-8',
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        errors = [line for line in result.stdout.splitlines() if 'Verse compiler error' in line]
        if result.returncode == 0:
            print('Native declaration accepted. Verify the generated binding before using it.')
        elif result.returncode == 1 and errors and all(
                'Probe.native.verse(' in line and 'V3593' in line and 'epic_internal' in line
                for line in errors):
            print('Native declaration rejected with V3593 (epic_internal).')
        else:
            print(result.stdout)
            result.check_returncode()


def run(engine, live):
    binary = engine.resolve() / 'Binaries/Linux' / ('VaRestVerseProbe' if live else 'verse')
    module = 'VaRestLabHost/VaRestVerseProbe' if live else 'VerseCmd'
    sources = engine / 'Source/Programs' / module / 'Verse'
    if not any(sources.rglob('*.verse')):
        raise SystemExit(f'{binary.name} loads Verse sources at runtime. Missing sources in {sources}')
    with tempfile.TemporaryDirectory() as work, (fixture() if live else nullcontext()):
        script = Path(work) / 'VaRest.verse'
        script.write_text(CONTRACT.read_text() + '\n' + (HERE / 'Smoke.verse').read_text())
        result = subprocess.run([binary, script], cwd=work, timeout=60, encoding='utf-8',
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(result.stdout, end='')
        result.check_returncode()
        required = ['VAREST_VERSE_RESULT PASS']
        if live:
            required.extend(['VAREST_VERSE_LIVE PASS', 'VAREST_VERSE_TICK PASS'])
        if any(result.stdout.splitlines().count(line) != 1 for line in required):
            raise SystemExit('Missing or repeated probe result')


def game_world(project):
    """Run the map transition in the dedicated lab Editor target, without a cooked server."""
    project = project.resolve(strict=True)
    binary = project.parent / 'Binaries/Linux/VerseRelayEditor'
    if project.name != 'VerseRelay.uproject' or not binary.is_file():
        raise FileNotFoundError('Build VerseRelayEditor for the staged Linux project first')
    command = [binary, project, '/Engine/Maps/Entry', '-game', '-VaRestVerseWorld', '-unattended',
               '-nullrhi', '-NoSound', '-NoAnalytics', '-NoSteam', '-NoSplash', '-NoTrace',
               '-stdout', '-FullStdOutLogOutput', '-log', '-NoShaderWorker', '-NoCompileShaders',
               '-ForceDPCVars=HomeScreen.EnableHomeScreen=0,verse.ForceCompileFramework=0']
    # Editor helper processes can inherit stdout and keep a pipe open after exit.
    with fixture(travel=True), tempfile.TemporaryFile() as logs:
        result = subprocess.run(command, cwd=project.parent, timeout=140, stdout=logs, stderr=subprocess.STDOUT)
        logs.seek(0)
        output = logs.read().decode('utf-8', errors='replace')
    print(output, end='')
    result.check_returncode()
    expected = {'VAREST_WORLD_BEGIN Entry': 2, 'VAREST_WORLD_TRAVEL PASS': 1,
                'VAREST_WORLD_HTTP PASS': 1, 'VAREST_VERSE_WORLD PASS Accept': 1}
    if any(output.count(k) != n for k, n in expected.items()) or 'VAREST_VERSE_WORLD FAIL' in output:
        raise SystemExit('Missing, failed or repeated game-world result')
    # A canceled transport can also leave the old callback silent. Require
    # an actual response on the client after the second world has started.
    after_travel = output.rsplit('VAREST_WORLD_BEGIN Entry', 1)[1]
    if after_travel.count('GET http://127.0.0.1:18772/handoff -> 200 ') != 1:
        raise SystemExit('No unique late HTTP 200 after map travel')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine', type=Path, help='UE6 Engine directory')
    parser.add_argument('--live', action='store_true', help='start Relay and run VaRestVerseProbe')
    parser.add_argument('--vni', type=Path, help='also test native access with a Server VNI.vproject')
    parser.add_argument('--world', type=Path, help='run a staged VerseRelay.uproject using its own Linux editor')
    args = parser.parse_args()
    if args.world and args.live:
        parser.error('Run the CLI and game world separately')
    if args.vni:
        native_access(args.engine, args.vni)
    if args.world:
        game_world(args.world)
    else:
        run(args.engine, args.live)
