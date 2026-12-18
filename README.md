<p align="center">
  <a href="https://varest.ufna.dev/"><img src="docs/release/varest2.png" alt="VaRest 2.2 — AI-first networking for Unreal Engine. Designed for Unreal Engine 6 and Verse. C++ plugin for UE 5.9." width="100%" /></a>
</p>

<p align="center">
  <strong>VaRest 2.2 connects Unreal games to HTTP and GraphQL APIs, live services and other players.</strong><br />
  Build your integration with an AI coding agent. Trace every request and connection in Unreal Editor.
</p>

<p align="center">
  <a href="https://varest.ufna.dev/play/duo/"><strong>Play multiplayer</strong></a> &nbsp;|&nbsp;
  <a href="#enable-varest-in-unreal-editor">Get started</a> &nbsp;|&nbsp;
  <a href="#native-tcp-and-udp">TCP &amp; UDP</a> &nbsp;|&nbsp;
  <a href="#psdata-models">PsData</a> &nbsp;|&nbsp;
  <a href="#graphql-in-unreal">GraphQL</a> &nbsp;|&nbsp;
  <a href="docs/dev/using-varest.md">Agent guide</a> &nbsp;|&nbsp;
  <a href="#json-performance">Performance</a> &nbsp;|&nbsp;
  <a href="#debug-traffic-in-unreal">Inspector</a> &nbsp;|&nbsp;
  <a href="#unreal-engine-6-and-verse">UE6 &amp; Verse</a> &nbsp;|&nbsp;
  <a href="https://github.com/ufna/VaRest/discussions">Discussions</a> &nbsp;|&nbsp;
  <a href="https://varest.ufna.dev/">Website</a> &nbsp;|&nbsp;
  <a href="https://github.com/ufna/VaRest/releases/tag/v2.2.0"><strong>Download</strong></a>
</p>

<p align="center">
  <a href="https://github.com/ufna/VaRest/releases"><img src="https://img.shields.io/github/v/release/ufna/VaRest?style=flat-square&amp;label=release&amp;labelColor=101c30&amp;color=ffda23" alt="Latest release" /></a>
  <a href="#enable-varest-in-unreal-editor"><img src="https://img.shields.io/badge/Unreal%20Engine-5.9%20C%2B%2B-fafaff?style=flat-square&amp;logo=unrealengine&amp;labelColor=101c30" alt="Unreal Engine 5.9 C++" /></a>
  <a href="#unreal-engine-6-and-verse"><img src="https://img.shields.io/badge/UE6%20%2B%20Verse-experimental-79e5fa?style=flat-square&amp;labelColor=101c30" alt="UE6 and Verse experiment" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-bca7ff?style=flat-square&amp;labelColor=101c30" alt="MIT license" /></a>
</p>

> [!IMPORTANT]
> **Using VaRest 1.x Blueprints on Unreal Engine 5.x?** See [Vengaunt’s maintained fork](https://github.com/vengaunt/VaRest#engine-support) and choose the branch for your engine version. Thank you to Ziya Bahçeci for keeping the original Blueprint API available.
>
> **VaRest 2 requires a C++ integration.** Existing Blueprint nodes and events have no automatic upgrade path. Keep your 1.x project on the fork until you have ported its calls.

VaRest has connected Unreal games to the web [since June 2014](https://github.com/ufna/VaRest/commit/3eeb49abe5d3b9cdbd33142638653a2ae5d17c5e). Version 2 builds on twelve years of experience across thousands of projects.

| In your game | What VaRest handles |
| --- | --- |
| Load a player profile | [Typed JSON over HTTP](docs/dev/first-look.md), token refresh, cancellation and bounded retries |
| Update an existing model | [PsData 2.1 adapter](Integrations/VaRestPsData/) with field events and model change reports |
| Follow a live scoreboard | [Typed GraphQL queries, mutations and subscriptions](docs/dev/graphql.md) over HTTP, WebSocket and SSE |
| Keep playing through a disconnect | [Memory and disk caching](docs/dev/cache-offline.md), offline writes and replay on reconnect |
| Run a live lobby | [WebSocket and Socket.IO](docs/dev/realtime.md) connections, reconnects and acknowledgements |
| Exchange binary messages with a device or custom server | [Native TCP and UDP](docs/dev/sockets.md) with listeners, message framing, reconnects and LAN discovery |
| Connect two players | [WebRTC data channels](docs/dev/realtime.md) for ordered binary or text messages |
| Replicate actors and RPCs | [Experimental WebRTC and WebSocket NetDrivers](docs/dev/replication.md) for Unreal clients and servers |
| Investigate a failed call | [Network Inspector](docs/dev/inspector.md), fault simulation and [local MCP tools](docs/dev/ai-inspector.md) for coding agents |

## Enable VaRest in Unreal Editor

1. Download **VaRest2-plugin-source.zip** from [VaRest 2.2.0](https://github.com/ufna/VaRest/releases/tag/v2.2.0). Extract the **VaRest** folder into your project’s **Plugins** directory. This source release requires the **Unreal Engine 5.9 C++ toolchain**.
2. Open **Edit → Plugins**, enable **VaRest** and let Unreal build the modules and restart.
3. In **Edit → Project Settings → Plugins**, configure [HTTP](site/settings/http.png), [WebSocket](site/settings/websocket.png), [Socket.IO](site/settings/socketio.png), [WebRTC](site/settings/webrtc.png) and the [Inspector](site/settings/inspector.png).

## Native TCP and UDP

**New in 2.2.** Add `VaRestSockets` to your native game module. Send arbitrary bytes to an IPv4 endpoint, accept TCP clients or exchange UDP datagrams. Choose a raw stream, length prefix or delimiter for each TCP connection. The game receives callbacks on the game thread.

[Run Relay experiments 17–20](Demo/README.md#experiments) to compare the same four bytes over TCP and UDP, discover a LAN game and plot flight data. The [C++ guide](docs/dev/sockets.md) covers queue limits, multicast and shutdown. Filter Inspector by **TCP** or **UDP** to see message sizes, attempts and drops. Payloads and addresses stay private. This transport is plaintext and unavailable in browsers.

[![Relay in Unreal Engine showing live speed samples received over TCP](docs/release/relay-flight.jpg)](Demo/README.md#experiments)

In the [UE 5.9 loopback benchmark](docs/release/socket-performance.md), 32 TCP clients completed **1.84 million echoes** and **96 reconnects** in two minutes. The test measures round trips through Unreal callbacks. See [the interactive loss simulation](https://varest.ufna.dev/#sockets) for a comparison of TCP and UDP delivery.

## PsData models

**New in 2.2.** The optional [VaRestPsData adapter](Integrations/VaRestPsData/) connects HTTP, GraphQL and realtime messages to [PsData](https://github.com/PushkinStudio/PsData) models. Your HUD keeps its existing field listeners. Open **Network Inspector → Models** to see how a delivery changed the fields you chose to share.

```cpp
using namespace VaRest::PsData;
Api.Get(TEXT("/me")).Owner(this)
    .OnComplete(PatchInto(Profile).Field(TEXT("player"))
        .Only({TEXT("level")}).Inspect(TEXT("LocalPlayer"), {TEXT("level")})).Send();
```

[Run the Relay model lab](Tools/psdata/) or [test a replicated subtree](Tools/psdata/#replication) over the WebSocket and WebRTC NetDrivers. Install **VaRest2-PsData-source.zip** alongside VaRest and [PsData 2.1](https://github.com/PushkinStudio/PsData). The main plugin works independently.

## GraphQL in Unreal

A player’s profile can load even when the inventory service fails. VaRest returns the usable data and the field errors together. Open **Tools → VaRest Network Inspector → GraphQL** to see which field failed, even on HTTP 200.

| In [desktop Relay](Demo/README.md#experiments) | What to try |
| --- | --- |
| 13 / Query | Read a pilot into a `USTRUCT` and display the profile while inventory is unavailable. Opt into caching for complete queries. |
| 14 / Mutation | Lose the first response and retry with the same key. Two attempts grant one reward. Offline replay also requires server-side deduplication. |
| 15–16 / Subscription | Watch the same three scores arrive over SSE and WebSocket. Share one socket across subscriptions and cancel each independently. |

Give your agent the [GraphQL guide](docs/dev/graphql.md) and a sample response. The `VaRestGraphQL` module uses your existing HTTP client. Your game owns the documents and result types. No schema generator or additional GraphQL SDK is required.

## First request

Give your coding agent the [integration guide](docs/dev/using-varest.md) and a service description, example response or API specification. Try a request from the [Relay sample](Demo/README.md).

> Add GET /profile to my game service. Require a display name, level and online flag. Cancel the request when the profile screen closes. Show me a successful request and a failed one in the Inspector.

Your agent writes ordinary C++ in your game module. VaRest needs no AI service at runtime. Start with [the complete profile service](docs/dev/using-varest.md#a-game-owned-profile-service) for client lifetime, field validation and error handling.

[Stream an HTTP response](docs/dev/using-varest.md#stream-an-http-response) with `OnChunk` for raw bytes or `OnSseEvent` for Server-Sent Events.

## JSON performance

VaRest 2.1 parsed four inventory responses **5.2–5.5× faster** than Unreal Engine 5.9’s built-in UTF-8 reader. Both parsers started with the same bytes in memory.

| Inventory response | Unreal Engine | VaRest |
| --- | ---: | ---: |
| 223 items / 59 kB | 1.52 ms | 0.29 ms |
| 890 items / 236 kB | 6.33 ms | 1.15 ms |
| 3,527 items / 944 kB | 25.51 ms | 4.69 ms |
| 35,074 items / 9.45 MB | 253.22 ms | 46.60 ms |

These are median parse times on a Ryzen 9 7950X3D running Linux Development Editor. A separate memory test on the largest response measured **43.0 MiB** retained by VaRest versus **78.4 MiB** with Unreal’s FString reader, about **45% less**.

[Explore the chart](https://varest.ufna.dev/#performance) or [see the individual runs and reproduce the test](docs/release/json-performance.md).

## Debug traffic in Unreal

Open **Tools → VaRest Network Inspector** and press Play. Select an HTTP call to see each attempt, cache hits and timing. For a live connection, follow [WebSocket frames](site/frames.png), [Socket.IO events](site/socketio.png) or [WebRTC traffic](site/channel.png).

[![VaRest Network Inspector showing captured traffic inside Unreal Editor](site/inspector.png)](docs/dev/inspector.md)

For GraphQL, ask your agent to run `varest_recent` with `protocol: GraphQL` and diagnose the operation by ID. Reports include error paths and reconnect counts. Documents, variable values and response bodies stay out of MCP reports.

Use **Network** to inject latency, an offline period or a 503. In **AI**, compare against a successful baseline. [Enable local MCP](docs/dev/ai-inspector.md#connect-a-local-coding-agent) to let your agent inspect sanitized reports and replay a recorded HTTP sequence locally without contacting the backend.

In an [Inspector load test](docs/release/validation.md#inspector-under-load), the open editor captured **100,000 synthetic WebRTC messages** at 200 per tick with zero queue drops. The rolling history kept the latest 5,000. The capture service took **0.24 ms per tick** at the median, excluding the view update and rendering.

## Play Signal Chase

[**Start a room**](https://varest.ufna.dev/play/duo/), choose WebSocket or WebRTC and use **Copy link** to invite a friend on another device. Race to five sparks. Switch transports mid-match to compare the route, ping and traffic.

[![Two players racing for a spark with live VaRest network statistics](site/duo.jpg)](https://varest.ufna.dev/play/duo/?engine=ue)

Quick play uses the browser adapter. [**Play the Unreal 5.9 build**](https://varest.ufna.dev/play/duo/?engine=ue) to see the arena drawn by Slate on WebGPU. The listen server simulates both ships in C++, awards points and replicates the match through VaRest. See the [game, room server and tests](Tools/duo/README.md).

## Play Relay

[**Play in your browser**](https://varest.ufna.dev/play/) on a phone or desktop. Disconnect the game, save a point and reconnect. Watch VaRest deliver the queued score, retry a 503, measure latency and ping a WebRTC peer. Saves use a local test service.

Quick play uses the VaRest browser transport and works without WebGPU. [**Launch the UE 5.9 Shipping game**](https://varest.ufna.dev/play/?mode=unreal) for the full Unreal runtime. It requires WebGPU and browser storage.

[![Relay shows the route between an Unreal game and a service](docs/release/relay.jpg)](Demo/README.md)

Download **VaRest2-Relay-source.zip** from [VaRest 2.2.0](https://github.com/ufna/VaRest/releases/tag/v2.2.0) and [start the desktop project](Demo/README.md#first-launch). It includes VaRest, a local Python server and **[20 experiments](Demo/README.md#experiments)**, including LAN discovery, a live flight recorder, four GraphQL lessons and mission orders over SSE. Python is only needed for the demo service and optional MCP tools.

## Unreal Engine 6 and Verse

**Designed for Unreal Engine 6 and Verse.** The current download targets UE 5.9. The [UE6 experiment](Tools/verse/) lives separately in this repository and requires access to Epic’s engine source.

| Direction | Status on [ue6-main at 8c550612d0b4](https://github.com/EpicGames/UnrealEngine/commit/8c550612d0b46732436a612bab768486ff220838) |
| --- | --- |
| C++ → Verse | In a Linux game session, VaRest fetched a profile and called a public Verse function with the response values. After map travel, a late HTTP 200 reached the client without calling the destroyed actor’s handler. |
| Verse → C++ | The isolated lab can call C++ from Verse. A public plugin cannot declare its own native request function on this revision. The compiler rejects `<native>` with **V3593** because the attribute has `epic_internal` visibility. |

Keep HTTP requests, retries and cancellation in C++ and pass completed results to Verse. The experiment uses the standard `PublicUser` scope. It does not provide a standalone Verse client or a UEFN device. See [Epic’s UE6 roadmap](https://www.unrealengine.com/news/the-road-to-ue-6), [the test record](docs/release/validation.md) and [reproduction steps in Russian](docs/dev/verse-next.ru.md).

## Platforms

- **Windows, macOS and Linux** share the desktop C++ API, project settings and Network Inspector.
- **Android and iOS** use the native runtime modules.
- **Web** uses the experimental Wasm module with Fetch, WebSocket, Socket.IO, WebRTC and WebTransport. The common API supports GraphQL, typed responses, cache and offline replay. Native TCP and UDP require a desktop or mobile build. Persistence depends on [browser storage](Tools/browser/README.md).
- **PlayStation, Xbox and Nintendo Switch** are available on request. Storage and real-time transports depend on the target SDK.

See [platform coverage](https://varest.ufna.dev/#platforms) and [what we tested](docs/release/validation.md). Validation covers Linux and Chromium. Other native toolchains require separate qualification.

## Community

[Start here](https://github.com/ufna/VaRest/discussions/436) to meet the community. [Ask a question](https://github.com/ufna/VaRest/discussions/new?category=q-a), [suggest an idea](https://github.com/ufna/VaRest/discussions/new?category=ideas) or [show what you built](https://github.com/ufna/VaRest/discussions/new?category=show-and-tell).

Found a reproducible problem? [Report a bug](https://github.com/ufna/VaRest/issues/new?template=bug.yml) with the Unreal version, platform and smallest failing example. Remove secrets and personal data from captures before sharing. See [Contributing](.github/CONTRIBUTING.md) for patches and documentation changes.

## Development

[VaRest 2.2.0 passed 945 of 945 Unreal Automation checks including Relay and PsData](docs/release/validation.md) on Linux with UE 5.9. The checkout includes automation fixtures and the test module. Source releases omit both. See the [development host](docs/dev/host-project.md), [client ownership and cancellation](docs/dev/varest2.md) and [cache and offline contracts](docs/dev/cache-offline.md).

[MIT license](LICENSE) / [Vladimir Alyamkin](https://ufna.dev/). Unreal Engine and Verse are trademarks of Epic Games, Inc.
