# VaRest 2 developer preview for Unreal Engine

## Summary

This breaking revision moves service integrations into native C++ game code. A coding agent can work from a service description, examples or an API specification. The plugin handles network operations at runtime without a model dependency.

HTTP, JSON, memory and disk caching, and durable offline writes ship together. WebSocket, Socket.IO, WebRTC, the Wasm page adapter and the desktop Network Inspector can be added to the source package independently where their dependencies permit. The [website](../../site/index.html) pairs prompts with captures from Play in Editor. The complete desktop plugin installs via Edit → Plugins and exposes five pages in Project Settings.

The [Relay sample](../../Demo/README.md) lives in `Demo/` and demonstrates eleven local interactions, including two WebRTC peers. Its preparation script uses the repository's `Tools/desktop_editor.py`, `Tools/package_source.py` and `Tools/testserver/{server,ws}.py`. For GitHub Releases, `VaRest2-Relay-source.zip` bundles the desktop project, VaRest and its local Python service. `VaRest2-plugin-source.zip` excludes the sample and server.

## Migration impact

Version 1.x Blueprint projects require a deliberate C++ port. The old nodes, compatibility layer, schema tooling and editor wrappers are removed. A game can supply its own scripting bridge. The [Verse plan](../dev/verse-next.ru.md) starts with a separate binding experiment.

Port one operation at a time. Keep a client per service, define the callback owner and cancellation policy, and establish which writes the server can safely receive again. Review [the profile example](../dev/first-look.md) and [queue ownership](../dev/cache-offline.md) before migrating persistence.

## Reviewer guide

Start with the staged package in a clean project. Open the sample, simulate a lost connection, and follow the queued write through replay. Inspect the 503 retry in Timing and the socket restart in Frames. Open Project Settings → Plugins → VaRest WebRTC, then run Relay’s WebRTC example to follow four bytes over a data channel. Review the [Inspector findings](inspector-review.ru.md) and [validation record](validation.md) for screenshots, coverage and limits.

Development checks used Linux UE 5.9 editor libraries and standalone Wasm64 in Chromium. See [the transport guide](../dev/realtime.md) for signaling and browser restrictions. This change is intended for review as a developer preview.
