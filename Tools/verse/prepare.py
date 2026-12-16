"""Stage the public Verse package and optionally a Linux test program in a disposable UE6 checkout."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LAB = 'VaRestVerseLab'
PROBE = 'VaRestVerseProbe'
SESSION = ROOT / 'Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayOperations.h'


def replace_one(path, before, after):
    text = path.read_text()
    if text.count(before) != 1:
        raise ValueError(f'UE6 layout changed at {path.name}. Review the probe before staging.')
    path.write_text(text.replace(before, after))


def stage_host(engine, plugins, native=False):
    # Reuse the local Epic CLI implementation. Only a new sibling program is written.
    programs = engine / 'Source/Programs'
    cli = programs / 'VerseCmd'
    destination = programs / 'VaRestLabHost'
    if destination.exists():
        raise FileExistsError(destination)
    with tempfile.TemporaryDirectory(dir=programs) as scratch:
        stage = Path(scratch) / 'VaRestLabHost'
        host = stage / PROBE
        shutil.copytree(HERE / 'Host', host)
        for folder in ('Private', 'Verse'):
            shutil.copytree(cli / folder, host / folder)
        source = host / 'Private'
        shutil.copy2(SESSION, source)
        (host / 'VaRestLabProbe.h').rename(source / 'VaRestLabProbe.h')
        main = source / 'VerseCmd.cpp'
        include = 'VaRestNativeSession.h' if native else 'VaRestLabProbe.h'
        replace_one(main, 'IMPLEMENT_PROGRAM_MODULE(VerseCmd, "verse")',
                    f'#include "{include}"\nIMPLEMENT_PROGRAM_MODULE(VaRestVerseProbe, "VaRestVerseProbe")')
        start = 'VaRestNativeSession::Start()' if native else 'ExecuteRelay()'
        replace_one(main, 'TArray<verse::string> CombinedScriptArguments;',
                    f'if (!{start}) return 3;\n    TArray<verse::string> CombinedScriptArguments;')
        if native:
            bridge = stage / 'VaRestNativeLab'
            shutil.copytree(HERE / 'Native/VaRestNativeLab', bridge)
            shutil.copy2(SESSION, bridge / 'Private/RelayOperations.h')
            replace_one(host / f'{PROBE}.Build.cs', '"VaRestHttp",', '"VaRestNativeLab", "VaRestHttp",')
            replace_one(main, 'if (Exit.Reason ==', 'VaRestNativeSession::Stop();\n    if (Exit.Reason ==')
            loop = source / 'EventLoop.cpp'
            replace_one(loop, '#include "EventLoop.h"', '#include "EventLoop.h"\n#include "VaRestNativeSession.h"')
            replace_one(loop, 'JobThunk(ExecContext);', 'VaRestNativeSession::Tick();\n            JobThunk(ExecContext);')
        replace_one(source / 'Script.cpp', 'TEXT("VerseCmd")', 'TEXT("VaRestVerseProbe")')
        for ext in ('h', 'ipp'):
            replace_one(source / 'IO.cpp', f'"VerseCmd.gen.{ext}"', f'"{PROBE}.gen.{ext}"')
        # CLI programs have CoreUObject but no Engine, GameInstance or hub subsystems.
        for module in ('VaRestHttp', 'VaRestJson'):
            shutil.copytree(plugins / 'VaRest/Source' / module, stage / module,
                            ignore=shutil.ignore_patterns('VaRestHub*', 'VaRestEngineSubsystem.*',
                                                         'VaRestGameInstanceSubsystem.*'))
        replace_one(stage / 'VaRestHttp/VaRestHttp.Build.cs', '"Engine",', '')
        stage.rename(destination)
    print(destination)


def stage(output, engine, with_host, with_server, native=False):
    if engine:
        platform = {'win32': 'Win64', 'darwin': 'Mac'}.get(sys.platform, 'Linux')
        executable = 'VerseCompilerCmd.exe' if sys.platform == 'win32' else 'VerseCompilerCmd'
        compiler = engine / 'Binaries' / platform / executable
        if not compiler.is_file():
            raise FileNotFoundError(compiler)
    if (with_host or native) and not engine:
        raise ValueError('Host staging needs --engine pointing to a disposable checkout')
    output = output.expanduser().resolve()
    if ROOT in output.parents or output.exists():
        raise ValueError('Choose a new directory outside the repository')
    if with_server:
        shutil.copytree(HERE / 'VerseRelay', output, ignore=shutil.ignore_patterns(
            'Binaries', 'DerivedDataCache', 'Intermediate', 'Saved', 'Plugins'))
        (output / 'Content').mkdir(exist_ok=True)
        shutil.copy2(SESSION, output / 'Source/VerseRelay/RelayOperations.h')
        output = output / 'Plugins'
    output.mkdir(parents=True)
    subprocess.run([sys.executable, '-IB', ROOT / 'Tools/package_source.py', output], check=True)
    shutil.copytree(HERE / LAB, output / LAB)
    if with_host or native:
        stage_host(engine, output, native)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new directory for both plugin folders')
    parser.add_argument('--engine', type=Path, help='UE6 Engine directory')
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--host', action='store_true', help='also create Engine/Source/Programs/VaRestLabHost')
    modes.add_argument('--native-host', action='store_true', help='stage the isolated UE6 InternalUser experiment')
    modes.add_argument('--server', action='store_true', help='stage the VerseRelay Editor and Server project')
    args = parser.parse_args()
    print(stage(args.output, args.engine, args.host, args.server, args.native_host))
