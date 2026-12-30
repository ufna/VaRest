"""Build separate artifacts for the website and GitHub Releases."""
import argparse
import base64
import json
import mimetypes
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "Artifacts"
SITE = ROOT / "site"


def check_desktop_modules(plugin):
    """Keep the editor and networking features in both release archives in sync."""
    modules = json.loads((plugin / "VaRest.uplugin").read_text(encoding="utf-8"))["Modules"]
    required = {"VaRestJson", "VaRestHttp", "VaRestGraphQL", "VaRestWebSocket", "VaRestSocketIO",
                "VaRestWebRTC", "VaRestSockets", "VaRestNetDriver", "VaRestInspector", "VaRestInspectorUI"}
    for platform in ("Win64", "Mac", "Linux"):
        available = {m["Name"] for m in modules if platform in m.get("PlatformAllowList", [platform])
                     and platform not in m.get("PlatformDenyList", [])}
        missing = required - available
        if missing:
            raise ValueError(f"{plugin} missing {platform} modules: {sorted(missing)}")


def archive(name, directory, prefix="", public=False):
    target = OUT / f"VaRest2-{name}.zip"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as files:
        for path in sorted(directory.rglob("*")):
            relative = path.relative_to(directory)
            if path.is_symlink() or path.suffix in {".key", ".sdp", ".pyc"}:
                raise ValueError(f"Unexpected release file {relative}")
            if not path.is_file() and relative != Path("Content"):
                continue
            if public:
                if relative.parts[0] in {"downloads", "media", "play"}:
                    continue
                if relative.suffix not in {".css", ".svg", ".png", ".jpg", ".txt"} and relative.as_posix() not in {
                    "index.html", "app.js", "sitemap.xml"
                }:
                    continue
                with path.open('rb') as asset:
                    if asset.read(128).startswith(b'version https://git-lfs.github.com/spec/'):
                        raise ValueError(f'Git LFS pointer in {relative}')
            files.write(path, prefix + relative.as_posix())
    return target


def data(path):
    mime = mimetypes.guess_type(path)[0] or "application/octet-stream"
    return f"data:{mime};base64," + base64.b64encode(path.read_bytes()).decode("ascii")


def offline_page():
    html = (SITE / "index.html").read_text(encoding="utf-8")
    for name in ("fonts/type.css", "style.css"):
        style = (SITE / name).read_text(encoding="utf-8")
        html = html.replace(f'<link rel="stylesheet" href="{name}">', f"<style>{style}</style>")
    script = (SITE / "app.js").read_text(encoding="utf-8")
    html = html.replace('<script defer src="app.js"></script>', "")
    html = html.replace("</body>", f"<script>\n{script}\n</script></body>")
    # Include the gallery variants when the HTML is copied alone.
    return re.sub(r"""(["'])([\w/.-]+\.(?:png|svg|jpg))\1""",
                  lambda m: m[1] + data(SITE / m[2]) + m[1], html)


def package_web(play):
    site = archive("site", SITE, public=True)
    if play:
        subprocess.run([sys.executable, "-IB", ROOT / "Tools/browser/package_play.py",
                        play, site], check=True)
    subprocess.run([sys.executable, "-IB", ROOT / "Tools/web_release.py", site], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--site-only", action="store_true", help="build only the public website ZIP")
    parser.add_argument("--play", type=Path, help="scanned WebRelay Shipping Wasm stage for the public site")
    args = parser.parse_args()
    OUT.mkdir(exist_ok=True)
    if args.site_only:
        package_web(args.play)
        return
    with tempfile.TemporaryDirectory() as temp:
        stage = Path(temp)
        subprocess.run([sys.executable, "-I", ROOT / "Tools/package_source.py", stage,
                        "--graphql", "--socketio", "--webrtc", "--sockets", "--netdriver", "--inspector", "--browser", "--psdata"], check=True)
        subprocess.run([sys.executable, "-I", ROOT / "Demo/relay.py", "prepare", stage / "Relay"], check=True)
        check_desktop_modules(stage / "VaRest")
        check_desktop_modules(stage / "Relay/Plugins/VaRest")
        for folder, slug in (("VaRest", "plugin-source"), ("Relay", "Relay-source"),
                            ("VaRestPsData", "PsData-source")):
            archive(slug, stage / folder, folder + "/")
        # Keep Fab's native plugin separate from the complete GitHub Web preview.
        fab = stage / "Fab"
        subprocess.run([sys.executable, "-IB", ROOT / "Tools/package_source.py", fab,
                        "--graphql", "--socketio", "--webrtc", "--sockets", "--netdriver", "--inspector"], check=True)
        native = fab / "VaRest"
        check_desktop_modules(native)
        config = native / "Config"
        config.mkdir()
        (config / "FilterPlugin.ini").write_text(
            "[FilterPlugin]\n/AI-Inspector.md\n/Replication.md\n/Sockets.md\n/GraphQL.md\n/LICENSE\n/README.md\n/Content/Python/varest_mcp.py\n")
        archive("Fab-native", native, "VaRest/")
    archive("brand", ROOT / "docs/brand", "VaRest/")
    package_web(args.play)
    (OUT / "VaRest2-site.html").write_text(offline_page(), encoding="utf-8")


if __name__ == "__main__":
    main()
