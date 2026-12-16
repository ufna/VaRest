"""Run VaRest's public contract in the stock UE6 Verse VM or the isolated live probe."""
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
def fixture():
    sys.path.insert(0, str(HERE.parents[1] / 'Demo'))
    import relay
    with relay.make_service() as service:
        thread = threading.Thread(target=service.serve_forever, daemon=True)
        thread.start()
        try:
            yield
        finally:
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


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine', type=Path, help='UE6 Engine directory')
    parser.add_argument('--live', action='store_true', help='start Relay and run VaRestVerseProbe')
    parser.add_argument('--vni', type=Path, help='also test native access with a Server VNI.vproject')
    args = parser.parse_args()
    if args.vni:
        native_access(args.engine, args.vni)
    run(args.engine, args.live)
