# Signal Chase

[Quick play](https://varest.ufna.dev/play/duo/) | [Unreal Engine 5.9](https://varest.ufna.dev/play/duo/?engine=ue) | [NetDriver setup](../../docs/dev/replication.md)

Collect five sparks before the other pilot. Click, drag or use WASD or the arrow keys. The triangle marks your cat. Open a second tab or send **Copy invite** to someone you trust. Keep both windows visible to compare latency. Background tabs can pause the game loop.

[![Two pilots, a shared score and live traffic](../../site/duo.jpg)](https://varest.ufna.dev/play/duo/)

## What travels over the network

| Mode | First player | Second player | Bytes shown |
| --- | --- | --- | --- |
| Quick play | Runs the board and sends both scores | Sends movement and reads the board | 16 bytes per update, up to 20 updates per second |
| Unreal 5.9 | Runs a listen server and replicates an `ADuoFlight` actor | Joins via Unreal travel and calls the unreliable `ServerFly` RPC | Changes in `UNetConnection` byte counters |

Both modes use the same [arena and input code](web/arena.js) in the browser. The first player computes spark collisions and owns the round. The browser displays locally predicted motion immediately. A peer appears only after receiving its game data. Ping times a local timestamp echoed by the other player. It includes game ticks and browser scheduling. Rates exclude room signaling. They use decimal kB and measure data at different layers in the two modes.

**WebSocket** forwards each packet through the [room service](server/README.md). **WebRTC** uses the service to exchange an offer and answer, then uses a direct, unordered DataChannel with zero retransmissions. The WebSocket stays connected for room membership and transport changes. Direct connections may reveal network addresses. Another device must accept the request. This demo has no TURN relay. If your networks block direct traffic, select WebSocket.

A switch starts a new connection for both players. The host retains the board in the page while the room invalidates old packets and resets counters. Disconnecting a player resets the match. The remaining player takes the host seat. This is a cooperative demo with trusted invites. A production game needs authentication, server-side movement validation and its own authority model.

## How the Unreal version works

Each window needs WebGPU with BC or ASTC textures and browser storage. Both load the same Shipping build as [WebRelay](../browser/README.md). The room waits for both engines before starting Unreal admission. The browser draws the field and the HUD. Unreal runs the multiplayer session.

The first player starts Unreal on entering the room. The logo switches from a loading screen to **Build running** when the C++ game reports a world and local controller. The first connection reuses that world. The badge shows **Listen server** or **Game client** once the first replicated update arrives. Quick play skips the engine download.

The [demo drivers](../browser/WebRelay/Source/WebRelay/DuoFlight.cpp) override `CreateWire` and `CreateListener`. Both peers can dial out, so the browser host never binds a TCP port. Unreal uses a local travel address to select the game driver. The room wire forwards packets on the existing secure outbound connection. WebRTC uses this wire for SDP, then VaRest switches the game path to its WebRTC peer. The default desktop listener and client endpoints remain unchanged.

## Local verification

For Quick play, copy `site/` to a staging directory. Copy `web/` to `play/duo/` under it and [the VaRest adapter](../../Source/VaRestBrowser/Web/varest-browser.js) to `play/varest-browser.js`. For both modes, unpack the [site archive with a Shipping stage](../../site/README.md) instead.

Run the room service from this directory with Node 22 or later. Serve the static directory in another terminal. Use the exact origin below. The local adapter selects loopback on 127.0.0.1.

```sh
npm ci --ignore-scripts --prefix server
npm test --prefix server
DUO_ORIGIN=http://127.0.0.1:8123 npm start --prefix server
```

```sh
python3 -m http.server 8123 --bind 127.0.0.1 --directory "$SITE_STAGE"
```

With Python Playwright and Chromium installed, run from the repository root. Add `--quick-only` on a machine without WebGPU. On Linux the full test uses a separate X display.

```sh
xvfb-run -a -s "-screen 0 2048x1450x24" python3 -IB Tools/duo/test_duo.py \
  http://127.0.0.1:8123/play/duo/ "$REPORT_DIR"
```

The test drives both players, checks synchronized points before and after each switch, checks that a WebRTC score changes without a binary WebSocket frame, plays through a round reset and tests touch input and explicit consent across separate browser contexts.
