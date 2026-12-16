"""Print the network dependency evidence from a UE Linux source tree and this checkout."""
import argparse
import hashlib
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def engine_selection(engine):
    third = engine / 'Source/ThirdParty'
    rules = {
        'libcurl': r'libcurl/([0-9.]+)/',
        'OpenSSL': r'OpenSSLVersion\s*=\s*"([^"]+)"',
        'zlib': r'Version\s*=\s*"([^"]+)"',
        'nghttp2': r'Version\s*=\s*"([^"]+)"',
        'RapidJSON': r'"RapidJSON",\s*"([0-9.]+)"',
        'WebRTC': r'Path.Join\("WebRTC",\s*"(\d+)"\)',
        'libWebSockets': r'#define LWS_LIBRARY_VERSION "([^"]+)"',
    }
    result = {}
    for name, match in rules.items():
        path = third / name / (name + '.Build.cs')
        if name == 'libWebSockets':
            path = third / name / 'libwebsockets/include/Unix/x86_64-unknown-linux-gnu/lws_config.h'
        text = path.read_text(encoding='utf-8-sig')
        versions = re.findall(match, text)
        if name == 'WebRTC' and not re.search(r'bShouldUse5414WebRTC\s*{\s*get\s*=>\s*true;', text):
            raise ValueError('WebRTC selection changed. Verify the target rules.')
        if not versions:
            raise ValueError('Inspect ' + name + ' version selection manually')
        result[name] = dict(version=versions[0], source=path.relative_to(engine).as_posix(), sha256=digest(path))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine', type=Path, help='Engine directory')
    args = parser.parse_args()
    sdk = ROOT / 'Source/ThirdParty/VaRestLws5'
    manifest = json.loads((sdk / 'provenance.json').read_text())
    archive = 'libvarest_lws5.a'
    if digest(sdk / archive) != manifest['sha256'][archive]:
        raise ValueError('Unexpected Linux WebSocket archive')
    js = ROOT / 'Source/VaRestBrowser/Web/socketio.js'
    peer = ROOT / 'Tools/testserver/sio-interop'
    current = json.loads((peer / 'package-lock.json').read_text())['packages']
    legacy = json.loads((peer / 'compatibility/package.json').read_text())['dependencies']
    browser = (ROOT / 'Tools/browser/requirements.txt').read_text().splitlines()
    report = {
        'scope': 'Linux x86_64 source rules and vendor inputs. Runtime patch coverage requires vendor confirmation.',
        'engine': engine_selection(args.engine),
        'plugin': {
            'libwebsockets': dict(version=manifest['version'], revision=manifest['revision'], sha256=digest(sdk / archive),
                                  patch_sha256=digest(ROOT / 'Tools/lws5-route.patch')),
            'socket.io-client': dict(version=re.search(r'Socket.IO v([0-9.]+)', js.read_text())[1], sha256=digest(js)),
        },
        'test_only': {
            'current': {name: current['node_modules/' + name]['version'] for name in ['socket.io', 'socket.io-parser', 'engine.io', 'ws']},
            'compatibility_opt_in': legacy,
            'webtransport_fixture': browser,
        },
    }
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()
