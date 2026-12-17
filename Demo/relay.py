"""Stage the playable project or run its loopback-only service. Python 3.9+."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parent / "Tools"


def prepare(output):
    output = output.expanduser().resolve()
    if output.exists() or HERE in output.parents:
        raise SystemExit("Choose a new project directory outside Demo.")
    shutil.copytree(HERE, output, ignore=shutil.ignore_patterns(
        "Intermediate", "Saved", "Binaries", "__pycache__", "DerivedDataCache"))
    (output / "Content").mkdir(exist_ok=True)
    (output / "fixture").mkdir()
    shutil.copy2(TOOLS / "desktop_editor.py", output / "fixture")
    for module in ("server.py", "ws.py"):
        shutil.copy2(TOOLS / "testserver" / module, output / "fixture")
    subprocess.run([sys.executable, str(TOOLS / "package_source.py"), str(output / "Plugins"),
                    "--socketio", "--inspector", "--webrtc", "--netdriver", "--browser"], check=True)
    print("Start the service with", sys.executable, output / "relay.py", "serve")
    print("Open", output / "Relay.uproject", "and press Play.")


def make_service(port=18772):
    sys.dont_write_bytecode = True
    fixture = HERE / "fixture"
    sys.path.insert(0, str(fixture if fixture.exists() else TOOLS / "testserver"))
    import server
    import ws

    attempts = set()

    def config(h, match):
        h.send_json(200, {"tickRate": 30}, [("Cache-Control", "public, max-age=60")])

    def status(h, match):
        key = match[1]
        with server.LOCK:
            first = key not in attempts
            if first:
                attempts.add(key)
            else:
                attempts.remove(key)
        h.send_json(503 if first else 200, {"status": not first})

    def slow(h, match):
        time.sleep(2)
        h.send_json(200, {"results": 40})

    def presence(h, match):
        # PUT of a fixed state is safe to repeat after a lost response.
        data = server.read_json(h)
        h.send_json(200 if data.get("open") is True else 422, data)

    def packet(conn, kind, data):
        if kind != "text":
            return
        if data.startswith(b"40"):
            conn.send_message("text", b'40{"sid":"loop"}')
        else:
            ack = re.fullmatch(rb'42([0-9]+)(\[.*\])', data)
            if ack and json.loads(ack[2]) == ["join", "lobby-02"]:
                conn.send_message("text", b'43' + ack[1] + b'["joined"]')

    def radio(conn, kind, data):
        if kind == "text" and data == b"drop":
            conn.send_close((1012).to_bytes(2, "big") + b"server restart")
        else:
            conn.send_message(kind, data)

    def upgrade(h):
        path = h.path.split("?")[0].rstrip("/")
        if path not in ("/socket.io", "/radio"):
            return ws.handle_upgrade(h)
        # One Engine.IO 4 WebSocket opening and one Socket.IO acknowledgement.
        h.close_connection = True
        journal = ws.Journal(None)
        try:
            conn = ws.accept(h, journal)
            if path == "/radio":
                return conn.serve(on_message=radio)
            conn.send_message("text", b'0{"sid":"relay","upgrades":[],"pingInterval":25000,'
                                 b'"pingTimeout":20000,"maxPayload":100000}')
            conn.serve(on_message=packet)
        finally:
            journal.end()

    server.register_upgrade("websocket", upgrade)
    server.register_route(("HEAD", "GET"), r"/health", lambda h, _: h.send_bytes(204, b""))
    server.register_route(("GET",), r"/config", config)
    server.register_route(("GET",), r"/status/([a-fA-F0-9]{32})", status)
    server.register_route(("GET",), r"/slow", slow)
    server.register_route(("PUT",), r"/presence", presence)
    return server.make_server(port=port)


def run(args):
    with make_service() as service:
        print("Relay ready at http://127.0.0.1:18772", flush=True)
        if args.command == "serve":
            try:
                service.serve_forever()
            except KeyboardInterrupt:
                pass
            return 0
        # The listener is already bound. Give it the same lifetime as this game session.
        thread = threading.Thread(target=service.serve_forever, daemon=True)
        thread.start()
        try:
            from desktop_editor import editor_binary
            cmd = [str(editor_binary(args.editor, args.smoke)), str(HERE / "Relay.uproject"), "-game", "-windowed"]
            if args.smoke:
                cmd.extend(["-RelaySmoke", "-ForceDPCVars=HomeScreen.EnableHomeScreen=0", "-unattended", "-nullrhi", "-nosound", "-nosplash", "-stdout"])
                # GUI editors on Windows and macOS may not inherit a console.
                with tempfile.TemporaryDirectory() as folder:
                    log_file = Path(folder) / "RelaySmoke.log"
                    result = subprocess.run([*cmd, f"-abslog={log_file}"], timeout=180, stdout=subprocess.DEVNULL,
                                            stderr=subprocess.STDOUT)
                    log = log_file.read_bytes() if log_file.exists() else b""
                sys.stdout.buffer.write(log)
                if result.returncode == 0 and b"RELAY COMPLETE 12/12" not in log:
                    raise SystemExit("Relay stopped before all twelve checks finished.")
                return result.returncode
            return subprocess.run(cmd).returncode
        finally:
            service.shutdown()
            thread.join()


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    commands.add_parser("serve")
    if not (HERE / "fixture").exists():
        commands.add_parser("prepare").add_argument("output", type=Path)
    else:
        play = commands.add_parser("play", help="launch an already built project with its local service")
        play.add_argument("editor", type=Path, help="UE installation, UnrealEditor.app or editor executable")
        play.add_argument("--smoke", action="store_true", help="automatically run all twelve actions headlessly")
    args = cli.parse_args()
    if args.command == "prepare":
        prepare(args.output)
    else:
        raise SystemExit(run(args))
