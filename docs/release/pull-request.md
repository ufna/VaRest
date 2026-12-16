# VaRest 2 developer preview for Unreal Engine

[Play the Web demo](https://varest.ufna.dev/play/) / [Developer Preview 1](https://github.com/ufna/VaRest/releases/tag/v2.0.0-preview.1)

## Summary

This breaking revision moves service integrations into native C++ game code. A coding agent can work from a service description, examples or an API specification. The plugin handles network operations at runtime without a model dependency.

HTTP, JSON, memory and disk caching, and durable offline writes ship together. WebSocket, Socket.IO, WebRTC, the Wasm page adapter and the desktop Network Inspector can be added to the source package independently where their dependencies permit. The [website](https://varest.ufna.dev/) pairs prompts with captures from Play in Editor. The complete desktop plugin installs via Edit → Plugins and exposes five pages in Project Settings.

The [Relay sample](https://github.com/ufna/VaRest/blob/varest-2/Demo/README.md) lives in `Demo/` and demonstrates eleven local interactions, including two WebRTC peers. Its preparation script uses the repository's `Tools/desktop_editor.py`, `Tools/package_source.py` and `Tools/testserver/{server,ws}.py`. For GitHub Releases, `VaRest2-Relay-source.zip` bundles the desktop project, VaRest and its local Python service. `VaRest2-plugin-source.zip` excludes the sample and server.

## Migration impact

Projects that need VaRest 1.x Blueprints on UE5 can use [Vengaunt’s maintained fork](https://github.com/vengaunt/VaRest#engine-support). Moving to VaRest 2 requires a C++ port. The old nodes, compatibility layer, schema tooling and editor wrappers are removed. A game can supply its own scripting bridge. The [UE6 lab](https://github.com/ufna/VaRest/blob/varest-2/docs/dev/verse-next.ru.md) passes response values from C++ to a public Verse function. UE 5.9 has no Verse dependency.

Port one operation at a time. Keep a client per service, define the callback owner and cancellation policy, and establish which writes the server can safely receive again. Review [the profile example](https://github.com/ufna/VaRest/blob/varest-2/docs/dev/first-look.md) and [queue ownership](https://github.com/ufna/VaRest/blob/varest-2/docs/dev/cache-offline.md) before migrating persistence.

## Reviewer guide

Start with the staged package in a clean project. Open the sample, simulate a lost connection, and follow the queued write through replay. Inspect the 503 retry in Timing and the socket restart in Frames. Open Project Settings → Plugins → VaRest WebRTC, then run Relay’s WebRTC example to follow four bytes over a data channel. Review the [Inspector findings](https://github.com/ufna/VaRest/blob/varest-2/docs/release/inspector-review.ru.md) and [validation record](https://github.com/ufna/VaRest/blob/varest-2/docs/release/validation.md) for screenshots, coverage and limits.

## Verification

- UE 5.9 Linux Unreal Automation passed 909 tests. A repeat with opt-in local MCP passed all 83 integration cases. All four MCP tools completed against live editor data.
- The Development Web build completed typed HTTP, 503 retry, cache hit, offline PUT and replay within the same tab, WebSocket, Socket.IO, WebRTC and WebTransport in Chromium.
- The Shipping demo passed interaction and window resize checks on the [live site](https://varest.ufna.dev/play/). A separate local TURN test delivered 5,120 ordered binary echoes.
- An isolated UE6 VM ran the public Verse contract with live VaRest results on the game thread. After the Preview 1 tag, two Linux Editor game runs also verified map travel, a delayed HTTP 200 without a callback to the destroyed actor and profile validation in the new world. The compiler rejects third-party native declarations with V3593.

The source preview targets UE 5.9. The UE6 experiment lives in the repository. Native platform qualification continues separately.
