"""Audit the actual release archives. A descriptor check cannot verify a native build."""
from hashlib import sha256
import json
from pathlib import Path, PurePosixPath
import zipfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'Artifacts'
VERSION = json.loads((ROOT / 'VaRest.uplugin').read_text())['VersionName']


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def check(name, base, web=True):
    path = OUT / ('VaRest2-' + name + '.zip')
    with zipfile.ZipFile(path) as archive:
        files = archive.namelist()
        require(archive.testzip() is None, 'ZIP integrity')
        require(len(files) == len(set(f.casefold() for f in files)), 'Duplicate archive entry')
        if name == 'Relay-source':
            relay = archive.read('Relay/relay.py').decode()
            lessons = archive.read('Relay/README.md').decode()
            code = archive.read('Relay/Plugins/RelayLab/Source/RelayLab/Private/RelaySockets.cpp').decode()
            require('RELAY COMPLETE 20/20' in relay and 'RELAY COMPLETE 20/20' in lessons, 'Relay lesson count')
            require('RunDiscovery()' in code and 'RunTelemetry()' in code, 'Relay native experiments')
        for f in files:
            parts = PurePosixPath(f).parts
            require(parts[0] == base.split('/')[0] and '..' not in parts and '\\' not in f, f)
            require(not set(parts) & {'Binaries', 'Saved', 'Intermediate', '.git', '__pycache__', 'VaRestTests', 'Tests', 'node_modules'}, f)
            require(not f.endswith(('.key', '.sdp', '.pyc', '.pdb')), f)
        plugin = {f[len(base):]: sha256(archive.read(f)).digest() for f in files if f.startswith(base) and not f.endswith('/')}
        desc = json.loads(archive.read(base + 'VaRest.uplugin'))
        require(desc['VersionName'] == VERSION, 'Plugin version')
        modules = {m['Name']: m for m in desc['Modules']}
        require(('VaRestBrowser' in modules) == web and 'VaRestTests' not in modules, 'Plugin module set')
        for m in modules:
            require(f'Source/{m}/{m}.Build.cs' in plugin, m)
        required = {'VaRestHttp', 'VaRestJson', 'VaRestGraphQL', 'VaRestWebSocket', 'VaRestSocketIO', 'VaRestWebRTC', 'VaRestNetDriver'}
        for os in ['Win64', 'Mac', 'Linux', 'IOS', 'Android'] + (['Wasm'] if web else []):
            present = {m for m, info in modules.items() if os in info.get('PlatformAllowList', [os])
                       and os not in info.get('PlatformDenyList', [])}
            expected = required if os in ('Win64', 'Mac', 'Linux', 'Wasm') else {'VaRestHttp', 'VaRestJson', 'VaRestGraphQL', 'VaRestNetDriver', 'VaRestWebRTC', 'VaRestWebSocket'}
            require(('VaRestSockets' in present) == (os != 'Wasm'), os + ' native sockets')
            require(expected <= present, os + ' ' + str(expected - present))
        for f in ['Resources/Icon128.png', 'Content/Python/varest_mcp.py', 'LICENSE', 'AI-Inspector.md', 'GraphQL.md', 'Replication.md', 'Sockets.md', 'Source/VaRestSockets/Public/VaRestSockets.h']:
            require(f in plugin, f)
        bridge = archive.read(base + 'Content/Python/varest_mcp.py').decode()
        require(f"'version': '{VERSION}'" in bridge, 'MCP version')
        if web:
            require('Web.md' in plugin, 'Browser guide')
        for doc in ['README.md', 'Replication.md', 'GraphQL.md', 'Sockets.md'] + (['Web.md'] if web else []):
            text = archive.read(base + doc).decode()
            require('../../Tools/' not in text, doc)
            if not VERSION.endswith('-dev'):
                require('/VaRest/tree/develop/' not in text and '/VaRest/blob/develop/' not in text, doc)
        if not web:
            require('Config/FilterPlugin.ini' in plugin, 'Fab layout')
        if base.startswith('Relay/'):
            for f in ['Relay/Relay.uproject', 'Relay/relay.py', 'Relay/Plugins/RelayLab/RelayLab.uplugin']:
                require(f in files, f)
        print(path.name, len(files), 'files')
        return plugin


def check_site():
    with zipfile.ZipFile(OUT / 'VaRest2-site.zip') as archive:
        homepage = archive.read('index.html').decode()
        if not VERSION.endswith('-dev'):
            require(f'"softwareVersion":"{VERSION}"' in homepage, 'Site version')
            require(f'/blob/v{VERSION}/docs/dev/graphql.md' in homepage, 'GraphQL guide tag')
            require(f'/blob/v{VERSION}/docs/dev/sockets.md' in homepage, 'Native socket guide tag')
            require(f'/blob/v{VERSION}/docs/release/socket-performance.md' in homepage, 'Socket benchmark tag')
            require(f'/tree/v{VERSION}/Tools/psdata' in homepage, 'PsData example tag')
            require(f'/releases/tag/v{VERSION}' in homepage, 'Site download tag')
            require(f'VaRest {VERSION}' in homepage, 'Visible release version')
        require(archive.read('preview.png') == (ROOT / 'docs/release/varest2.png').read_bytes(), 'Social cover')
        for protocol in ('tcp', 'udp'):
            require(f'data-packet="{protocol}"' in homepage, protocol + ' simulation')
            require(archive.read(protocol + '.jpg') == (ROOT / 'site' / (protocol + '.jpg')).read_bytes(),
                    protocol + ' Inspector capture')
        pages = {'': 'app.js'}
        if 'play/game.html' in archive.namelist():
            pages.update({'play/': 'play.js', 'play/duo/': 'duo.js'})
            game = archive.read('play/game.html')
            for name in ('wasm-loader.js', 'wasm-play.js'):
                token = sha256(archive.read('play/' + name)).hexdigest()[:20]
                require(f'{name}?v={token}'.encode() in game, name)
        for folder, script in pages.items():
            html = archive.read(folder + 'index.html').decode()
            release = json.loads(archive.read(folder + 'version.json'))['release']
            require(len(release) == 20 and f'data-release="{release}"' in html, folder + 'version.json')
            token = sha256(archive.read(folder + script)).hexdigest()[:20]
            require(f'{script}?v={token}' in html, folder + script)


def main():
    check_site()
    with zipfile.ZipFile(OUT / 'VaRest2-PsData-source.zip') as archive:
        files = set(archive.namelist())
        require(archive.testzip() is None, 'PsData ZIP integrity')
        require(all(name.startswith('VaRestPsData/') and '..' not in PurePosixPath(name).parts for name in files),
                'PsData adapter must remain separate')
        desc = json.loads(archive.read('VaRestPsData/VaRestPsData.uplugin'))
        require({item['Name'] for item in desc['Plugins']} == {'VaRest', 'PsData'}, 'Adapter dependencies')
        require('VaRestPsData/Source/VaRestPsData/Public/VaRestPsData.h' in files, 'Adapter header')
        require(desc['VersionName'] == VERSION, 'Adapter version')
        if not VERSION.endswith('-dev'):
            require(f'/tree/v{VERSION}/' in desc['DocsURL'], 'Adapter docs tag')
            require(b'/VaRest/tree/develop/' not in archive.read('VaRestPsData/README.md'), 'Adapter guide tag')
    plugin = check('plugin-source', 'VaRest/')
    relay = check('Relay-source', 'Relay/Plugins/VaRest/')
    require(plugin == relay, 'Relay must embed the exact same plugin')
    check('Fab-native', 'VaRest/', web=False)
    files = [OUT / ('VaRest2-' + slug + '.zip') for slug in ['plugin-source', 'Relay-source', 'PsData-source', 'brand']]
    (OUT / 'SHA256SUMS').write_text(''.join(f'{sha256(f.read_bytes()).hexdigest()}  {f.name}\n' for f in files))
    print(VERSION, 'PASS')


if __name__ == '__main__':
    main()
