[![VaRest 2 / Networking for your game](docs/release/varest2.png)](https://varest.ufna.dev/)

# VaRest 2 for Unreal Engine

**Networking since [June 22, 2014](https://github.com/ufna/VaRest/commit/3eeb49abe5d3b9cdbd33142638653a2ae5d17c5e).** More than twelve years of VaRest across thousands of Unreal projects, according to the author.

[Setup](#enable-varest-in-unreal-editor) / [Play Relay](Demo/README.md) / [First request](docs/dev/first-look.md) / [Agent guide](docs/dev/using-varest.md) / [Network Inspector](docs/dev/inspector.md) / [Site](https://varest.ufna.dev/)

**AI-friendly C++ networking for Unreal Engine.** Give a coding agent a service description, example payloads or an API specification. The agent writes ordinary game code and verifies it against a local service. The game has no AI runtime dependency.

**2.0.0-preview.1 is a breaking release.** Projects use C++ callbacks and typed data. The plugin has no Blueprint nodes or events, 1.x compatibility layer, schema importer or code generator. Any game-specific visual scripting bridge lives in the game. See the [UE6 Verse experiment and its limits](docs/dev/verse-next.ru.md).

## Enable VaRest in Unreal Editor

1. Look for **VaRest2-plugin-source.zip** under 2.x in [GitHub Releases](https://github.com/ufna/VaRest/releases). Extract **VaRest** into your project’s **Plugins** folder. The developer preview ships as source and requires a UE 5.9 C++ toolchain.
2. Open **Edit → Plugins** in Unreal Editor. Find **VaRest**, enable it and allow Unreal to build the modules and restart when prompted.
3. Open **Edit → Project Settings → Plugins**. Choose [VaRest HTTP](site/settings/http.png), [VaRest WebSocket](site/settings/websocket.png), [VaRest Socket.IO](site/settings/socketio.png) [VaRest WebRTC](site/settings/webrtc.png) or [VaRest Inspector](site/settings/inspector.png).

Give your coding agent the [integration guide](docs/dev/using-varest.md) and a description of your service. The game owns each operation. The plugin handles transport and delivery. You can set project defaults directly in the editor.

## Debug traffic in Unreal

Choose **Tools → VaRest Network Inspector** and play. Compare HTTP attempts, inspect cache hits, follow offline writes through replay and browse [WebSocket frames](site/frames.png). Filter by Socket.IO to inspect events or [WebRTC](site/channel.png) to compare messages on both peers.

Select a request or connection and open **AI** to compare it with a baseline, review the sanitized JSON and copy it to your assistant. Replay complete HTTP status sequences locally with the fake transport.

[![VaRest Network Inspector inside Unreal Editor](site/inspector.png)](docs/dev/inspector.md)

[Play Relay in your browser](https://varest.ufna.dev/play/) to queue a score while offline, reconnect, trigger a 503 retry and ping a WebRTC peer. This is a UE 5.9 Shipping build. It requires WebGPU and browser storage. Save responses are simulated locally.

The [Relay demo](Demo/README.md) lives in `Demo/` alongside the plugin source. Run eleven experiments, from a failed request to an offline save or a [WebRTC exchange](site/peer.jpg). Start from a [2.x checkout](Demo/README.md#first-launch) or choose **VaRest2-Relay-source.zip** in a [2.x GitHub release](https://github.com/ufna/VaRest/releases). The sample archive includes the plugin and a local Python server. **VaRest2-plugin-source.zip** contains just the plugin. Your game needs no Python installation.

[![Relay running in Unreal Engine](docs/release/relay.jpg)](Demo/README.md)

## Platforms

Windows, macOS and Linux share the same C++ networking API, five settings pages and built-in Network Inspector. Android and iOS use the native networking modules. The experimental Wasm module links Fetch, WebSocket, Socket.IO, WebRTC data channels and WebTransport. The common client includes retries, typed JSON, caching and offline delivery using Unreal's Saved directory. The lower-level browser API also offers an independent IndexedDB queue.

**PlayStation, Xbox and Nintendo Switch support is available on request.** Console ports include HTTP, typed JSON, retries and memory caching. Disk cache and offline replay need platform storage. WebSocket, Socket.IO and WebRTC data channels depend on the target SDK and available transports. The public source archive covers desktop, mobile and Web.

See [DataChannels and browser setup](docs/dev/realtime.md) and [the browser check](Tools/browser/README.md). Relay experiment 11 connects two real WebRTC peers in one process.

## First request

Create and retain a client once per service on the game thread. The Hub belongs to the game instance. Here `this` is a live object in that world and `Api` is a member of type `FVaRestClient`.

```cpp
#include "VaRestHub.h"

if (UVaRestHub* Hub = UVaRestHub::Get(this))
{
    Api = Hub->MakeClient(TEXT("https://api.example.com"));
}
```

Start with [a typed profile request and a local match service](docs/dev/first-look.md). See [ownership, cancellation and connections](docs/dev/varest2.md), [cache and offline replay](docs/dev/cache-offline.md) and [the Network Inspector](docs/dev/inspector.md).

## Development

The checkout contains all modules and automation fixtures. Staged source packages omit the test module and module-local test suites. See [the development host and validation process](docs/dev/host-project.md). Pre-transition measurements and [the architecture review in Russian](docs/dev/varest2-ai-first-review.ru.md) describe earlier code. See the [Linux development results and remaining release limits](docs/release/validation.md). Packaged platform qualification is still open.

Open the [static website](https://varest.ufna.dev/) locally in a browser.

## License

See [LICENSE](LICENSE). Unreal and Unreal Engine are trademarks or registered trademarks of Epic Games, Inc.
