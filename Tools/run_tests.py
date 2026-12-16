#!/usr/bin/env python3
"""Run the VaRest Unreal Automation suite in a built Windows, Mac or Linux project."""
import argparse
from contextlib import contextmanager, redirect_stdout, redirect_stderr, ExitStack
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import threading

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE))
from desktop_editor import editor_binary

SMOKE = {
    "VaRest.Json.Bridge.RoundTrip",
    "VaRest.Integration.Http.ProfileMatch",
    "VaRest.Integration.Http.AuthRefresh",
    "VaRest.Integration.Http.Retry",
    "VaRest.Integration.Cache.Revalidate",
    "VaRest.Integration.Offline.RestartReplay",
    "VaRest.Integration.WebSocket.Transport.Connect.Open",
    "VaRest.SocketIO.Features.NativeSession",
    "VaRest.WebRTC.DataChannel.RoundTrip",
    "VaRest.Inspector.Redaction.Http",
}


@contextmanager
def fixtures(logs):
    if os.getenv("VAREST_NO_TESTSERVER") == "1":
        yield []
        return
    # In-process loopback listeners cannot outlive this runner, even on Windows.
    sys.path.insert(0, str(HERE / "testserver"))
    import server
    server.FIXTURES_DIR = str(logs.parent / "VaRestBench")
    server.load_plugins()
    args = []
    with ExitStack() as stack:
        output = stack.enter_context((logs / f"VaRestTestServer.{os.getpid()}.log").open("w", encoding="utf-8"))
        stack.enter_context(redirect_stdout(output))
        stack.enter_context(redirect_stderr(output))
        for factory, suffix, protocol in [(server.make_server, "", "http"),
                                          (server.make_tls_server, "Tls", "https"),
                                          (server.make_silent_server, "Silent", "tcp")]:
            listener = stack.enter_context(factory())
            worker = threading.Thread(target=listener.serve_forever, args=(0.1,), daemon=True)
            worker.start()
            stack.callback(worker.join)
            stack.callback(listener.shutdown)
            args.append(f"-VaRestTestServer{suffix}={protocol}://127.0.0.1:{listener.server_address[1]}")
        print(*args, flush=True)
        yield args


def editor_environment(selection):
    env = {key: value for key, value in os.environ.items()
           if key.lower() not in ("http_proxy", "https_proxy", "all_proxy", "no_proxy")}
    address = os.getenv("VAREST_LWS_PROXY_ENV", "")
    bypass = os.getenv("VAREST_LWS_PROXY_NO_PROXY", "")
    if address or bypass:
        match = re.fullmatch(r"127[.]0[.]0[.]1:([0-9]{1,5})", address)
        if (selection != "^Probe.VaRest.Lws.Proxy.Attempt" or os.getenv("VAREST_NO_TESTSERVER") != "1"
                or not match or not 1 <= int(match[1]) <= 65535 or bypass not in ("", "*")):
            raise ValueError("Proxy overrides require the isolated loopback proxy probe")
        env["http_proxy"] = f"http://{address}"
        if bypass:
            env["no_proxy"] = bypass
    return env


def results(log, status, smoke, summary):
    if not log.is_file():
        print(f"No editor log at {log}", file=sys.stderr)
        return 2
    text = log.read_text(encoding="utf-8", errors="replace")
    found = re.findall(r"Found (\d+) automation tests based on ", text)
    done = re.findall(r"TEST COMPLETE\. EXIT CODE: (-?\d+)", text)
    tests = re.findall(r"Test Completed\. Result=\{(Success|Fail)\}.*?Path=\{([^}]+)\}", text)
    paths = {name for _, name in tests}
    passed = sum(outcome == "Success" for outcome, _ in tests)
    complete = bool(done) and found == [str(len(tests))] and len(paths) == len(tests)
    if complete and paths:
        summary.update(completed=True, passed=passed, failed=len(tests) - passed)
    print(f"{passed} passed, {len(tests) - passed} failed, {len(paths)} unique. Log {log}", file=sys.stderr)
    if not paths and done:
        return 3
    if not complete or done != ["0"] or status or passed != len(tests) or (smoke and paths != SMOKE):
        print(f"Process {status}, automation {done}, discovered {found}", file=sys.stderr)
        for line in text.splitlines():
            if "LogAutomationController: Error" in line or "Test Completed. Result={Fail}" in line:
                print(line, file=sys.stderr)
        return 1
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, default=os.getenv("VAREST_ENGINE"),
                        help="UE installation, .app bundle or editor executable")
    parser.add_argument("--project", type=Path, default=os.getenv("VAREST_PROJECT"))
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("filter", nargs="?")
    args = parser.parse_args()
    if not args.project or not args.engine:
        parser.error("Provide --project and --engine or VAREST_PROJECT and VAREST_ENGINE")
    if args.smoke and args.filter:
        parser.error("Choose --smoke or a filter")
    selection = args.filter or "VaRest"
    if args.smoke:
        selection = "+".join(f"^{name}$" for name in sorted(SMOKE))
    else:
        # Unreal matches each '+' term separately. A bare Socket.IO term can
        # otherwise select Interop.VaRest.SocketIO, which needs a reference peer.
        terms = selection.split("+")
        if not all(terms):
            parser.error("Choose a nonempty filter for each term")
        selection = "+".join(term if term.startswith(("^", "StartsWith:", "Group:")) else "^" + term
                             for term in terms)
    project = args.project.expanduser().resolve()
    log = project.parent / "Saved/Logs/VaRestTests.log"
    summary = dict(exitCode=2, filter=selection, completed=False, passed=None, failed=None, log=str(log))
    try:
        if project.suffix != ".uproject" or not project.is_file():
            raise ValueError(f"Missing Unreal project {project}")
        editor = editor_binary(args.engine, headless=True)
        env = editor_environment(selection)
        timeout = int(os.getenv("VAREST_TEST_TIMEOUT", "1800"))
        log.parent.mkdir(exist_ok=True, parents=True)
        log.unlink(missing_ok=True)
        with fixtures(log.parent) as urls:
            cmd = [str(editor), str(project), f"-ExecCmds=Automation RunTests {selection}; Quit",
                   "-unattended", "-ForceDPCVars=HomeScreen.EnableHomeScreen=0", "-nullrhi",
                   "-nosplash", "-nopause", "-NoCompile", "-NoCompileEditor", f"-abslog={log}",
                   *urls, *os.getenv("VAREST_EXTRA_ARGS", "").split()]
            # subprocess.run terminates and waits for this child on timeout.
            run = subprocess.run(cmd, env=env, timeout=timeout, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
        summary["exitCode"] = results(log, run.returncode, args.smoke, summary)
    except subprocess.TimeoutExpired:
        print(f"Automation timed out after {timeout} seconds. See {log}", file=sys.stderr)
        summary["exitCode"] = 1
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
    if args.json:
        print(json.dumps(summary, separators=(",", ":")))
    return summary["exitCode"]


if __name__ == "__main__":
    sys.exit(main())
