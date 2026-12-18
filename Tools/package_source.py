#!/usr/bin/env python3
# Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
"""Stage a VaRest source plugin in a new directory. No build, edits to the checkout or API generation."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil

ROOT = Path(__file__).resolve().parents[1]


def copy_websocket_sdk(output):
    third_party = Path("Source/ThirdParty")
    current = third_party / "VaRestLws5"
    sdk = ROOT / current
    manifest = json.loads((sdk / "provenance.json").read_text(encoding="utf-8"))
    for name, key in (("build_lws5.sh", "recipe_sha256"), ("lws5-route.patch", "patch_sha256")):
        if hashlib.sha256((ROOT / "Tools" / name).read_bytes()).hexdigest() != manifest[key]:
            raise ValueError(f"{name} differs from the SDK build manifest")
    expected = manifest["sha256"]
    actual = {}
    for path in sdk.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"Unexpected symlink in VaRestLws5: {path.name}")
        if path.is_file() and path != sdk / "provenance.json":
            actual[path.relative_to(sdk).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    if actual != expected or "libvarest_lws5.a" not in actual:
        raise ValueError("VaRestLws5 differs from its build manifest")
    shutil.copytree(sdk, output / current)
    # UBT reads the selector even when the checkout-only qualification path
    # is off. Its old Linux and Android libraries are not runtime inputs.
    selector = third_party / "VaRestPrivateLws/VaRestPrivateLws.Build.cs"
    (output / selector.parent).mkdir()
    shutil.copy2(ROOT / selector, output / selector)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plugins", type=Path, help="parent Plugins directory for a new VaRest folder")
    parser.add_argument("--websocket", action="store_true")
    parser.add_argument("--socketio", action="store_true", help="includes WebSocket")
    parser.add_argument("--inspector", action="store_true", help="includes the developer UI")
    parser.add_argument("--graphql", action="store_true", help="GraphQL over HTTP, SSE and WebSocket")
    parser.add_argument("--sockets", action="store_true", help="native IPv4 TCP and UDP via Unreal Sockets")
    parser.add_argument("--webrtc", action="store_true", help="native peer data channels")
    parser.add_argument("--netdriver", action="store_true", help="Unreal replication over WebSocket and WebRTC")
    parser.add_argument("--browser", action="store_true", help="Wasm page adapter and browser networking script")
    parser.add_argument("--psdata", action="store_true", help="stage the optional adapter next to VaRest, requires external PsData 2.1")
    args = parser.parse_args()
    adapter = args.plugins.resolve() / "VaRestPsData"
    if args.psdata:
        if adapter.exists() or adapter.is_symlink() or adapter.is_relative_to(ROOT / "Integrations/VaRestPsData"):
            parser.error(f"refusing unsafe adapter destination {adapter}")
        args.graphql = args.inspector = True
    output = args.plugins.resolve() / "VaRest"
    if output.exists() or output.is_symlink() or output.is_relative_to(ROOT / "Source"):
        parser.error(f"choose a new destination outside Source, refusing {output}")

    modules = {"VaRestJson", "VaRestHttp"}
    if args.graphql:
        modules.add("VaRestGraphQL")
    if args.websocket or args.socketio or args.graphql:
        modules.update(("VaRestWebSocket", "VaRestNativeOwner"))
    if args.socketio:
        modules.add("VaRestSocketIO")
    if args.sockets:
        modules.add("VaRestSockets")
    if args.webrtc:
        modules.add("VaRestWebRTC")
    if args.netdriver:
        modules.update(("VaRestNetDriver", "VaRestWebRTC", "VaRestWebSocket", "VaRestNativeOwner"))
    if args.browser:
        bundle = ROOT / "Source/VaRestBrowser/Web/socketio.js"
        if hashlib.sha256(bundle.read_bytes()).hexdigest() != "ef3d0a953fb8a2d41750794fd14d51f39a69a76d13bebfc9205cf6c237c940b6":
            raise ValueError("Unexpected Socket.IO browser bundle. Reproduce with Tools/browser/vendor-socketio.py")
        modules.add("VaRestBrowser")
    if args.inspector:
        modules.update(("VaRestInspector", "VaRestInspectorUI"))

    descriptor = json.loads((ROOT / "VaRest.uplugin").read_text(encoding="utf-8"))
    descriptor["Modules"] = [m for m in descriptor["Modules"] if m["Name"] in modules]
    if modules != {m["Name"] for m in descriptor["Modules"]}:
        parser.error("module list does not match VaRest.uplugin")
    # Source bundles without the page adapter are native-only.
    if not args.browser:
        for module in descriptor["Modules"]:
            if "Wasm" in module["PlatformAllowList"]:
                module["PlatformAllowList"].remove("Wasm")
    descriptor["Description"] = "Native Unreal networking. " + ", ".join(sorted(modules))
    output.mkdir(parents=True)
    for module in sorted(modules):
        shutil.copytree(ROOT / "Source" / module, output / "Source" / module,
                        ignore=shutil.ignore_patterns("Tests", "__pycache__"))
    if "VaRestWebSocket" in modules:
        copy_websocket_sdk(output)
    shutil.copytree(ROOT / "Resources", output / "Resources")
    # Packaged guides live outside the repository. Keep examples on the matching tag.
    def versioned(text):
        version = descriptor["VersionName"]
        tag = "develop" if version.endswith("-dev") else "v" + version
        return (text.replace("../../Tools/", "https://github.com/ufna/VaRest/blob/develop/Tools/")
                    .replace("https://github.com/ufna/VaRest/tree/develop/", f"https://github.com/ufna/VaRest/tree/{tag}/")
                    .replace("https://github.com/ufna/VaRest/blob/develop/", f"https://github.com/ufna/VaRest/blob/{tag}/"))

    def guide(name):
        return versioned((ROOT / "docs/dev" / name).read_text(encoding="utf-8"))

    if args.browser:
        web = guide("realtime.md").split("## Wasm in UE 5.9", 1)[1]
        (output / "Web.md").write_text("# Wasm in UE 5.9" + web, encoding="utf-8")
    if args.graphql:
        (output / "GraphQL.md").write_text(guide("graphql.md"), encoding="utf-8")
    if args.sockets:
        (output / "Sockets.md").write_text(guide("sockets.md"), encoding="utf-8")
    if args.netdriver:
        (output / "Replication.md").write_text(guide("replication.md"), encoding="utf-8")
    if args.inspector:
        scripts = output / "Content/Python"
        scripts.mkdir(parents=True)
        shutil.copy2(ROOT / "Content/Python/varest_mcp.py", scripts)
        (output / "AI-Inspector.md").write_text(guide("ai-inspector.md"), encoding="utf-8")
    shutil.copy2(ROOT / "LICENSE", output)
    (output / "README.md").write_text(guide("using-varest.md"), encoding="utf-8")
    (output / "VaRest.uplugin").write_text(json.dumps(descriptor, indent="\t") + "\n", encoding="utf-8")
    if args.psdata:
        source = ROOT / "Integrations/VaRestPsData"
        shutil.copytree(source / "Source", adapter / "Source")
        spec = json.loads((source / "VaRestPsData.uplugin").read_text(encoding="utf-8"))
        if not args.browser:
            spec["Modules"][0]["PlatformAllowList"].remove("Wasm")
        spec["DocsURL"] = versioned(spec["DocsURL"])
        (adapter / "VaRestPsData.uplugin").write_text(json.dumps(spec, indent=4) + "\n", encoding="utf-8")
        readme = (source / "README.md").read_text(encoding="utf-8")
        (adapter / "README.md").write_text(versioned(readme), encoding="utf-8")
        shutil.copy2(ROOT / "LICENSE", adapter)
    print(output, *sorted(modules))


if __name__ == "__main__":
    main()
