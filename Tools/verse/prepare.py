"""Stage the isolated VaRest VNI experiment in a new directory without changing the engine."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LAB = 'VaRestVerseLab'
SESSION = ROOT / 'Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayOperations.h'


def inspect():
    source = HERE / LAB / 'Source' / LAB
    descriptor = json.loads((HERE / LAB / (LAB + '.uplugin')).read_text())
    if not descriptor['CanContainVerse'] or descriptor['Modules'][0]['LoadingPhase'] != 'Default':
        raise ValueError('VNI requires the default loading phase for this lab')
    verse = (source / 'Verse/VaRestLab/Relay.native.verse').read_text()
    cpp = (source / 'Private/VaRestVerseLab.cpp').read_text()
    # Source-level consistency only. The VNI generator remains authoritative.
    types = {'int': 'int64', 'logic': 'bool', 'string': 'string', 'void': 'void'}
    for line in verse.splitlines():
        if not line or line.startswith('#'):
            continue
        decl = re.fullmatch(r'(\w+)<native><public>\((\w+:int)?\)(?:<computes>)?:(\w+)', line)
        if not decl:
            raise ValueError('Unsupported lab declaration ' + line)
        name, param, result = decl.groups()
        signature = types[result] + ' ' + name + '(' + ('int64 ' + param.split(':')[0] if param else '') + ')'
        if signature not in cpp:
            raise ValueError('Missing native entry ' + signature)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new directory for both plugin folders')
    parser.add_argument('--engine', type=Path, help='optional UE6 Engine directory to check for VNI tools')
    args = parser.parse_args()
    inspect()
    if args.engine:
        compiler = args.engine / 'Binaries' / {'win32': 'Win64', 'darwin': 'Mac'}.get(sys.platform, 'Linux')
        compiler /= 'VerseCompilerCmd.exe' if sys.platform == 'win32' else 'VerseCompilerCmd'
        if not compiler.is_file():
            parser.error(f'Missing VNI host tool {compiler}')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    subprocess.run([sys.executable, '-IB', ROOT / 'Tools/package_source.py', output], check=True)
    target = output / LAB
    shutil.copytree(HERE / LAB, target)
    shutil.copy2(SESSION, target / 'Source' / LAB / 'Private')
    print('Staged VaRest and VaRestVerseLab. VNI generation and a server runtime check are separate.')


if __name__ == '__main__':
    main()
