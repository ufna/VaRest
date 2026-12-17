# Signal Chase

[Quick play](https://varest.ufna.dev/play/duo/) | [Unreal Engine 5.9](https://varest.ufna.dev/play/duo/?engine=ue) | [NetDriver setup](../../docs/dev/replication.md)

Choose **WebSocket** or **WebRTC** under **Network**. Click **Copy link** and send it to a friend on another device. The link opens the same game and room. You can change the transport before the guest arrives without sending another link. For a local test, use **Open second window** in Unreal or **Open second tab** in Quick play.

A guest on another device can choose **Allow WebRTC** for a direct connection or **Use WebSocket** to play through the server. Share the link only with someone you trust. Anyone holding it can take a free seat.

Collect five sparks before the other pilot. Click, drag or use WASD or the arrow keys. The triangle marks your cat. Keep both windows visible to compare latency. Background tabs can pause the game loop.

[![Two pilots, a shared score and live traffic](../../site/duo.jpg)](https://varest.ufna.dev/play/duo/?engine=ue)

## What travels over the network

| Mode | First player | Second player | Bytes shown |
| --- | --- | --- | --- |
| Quick play | Runs the board and sends both scores | Sends movement and reads the board | 16 bytes per update, up to 20 updates per second |
| Unreal 5.9 | Runs a listen server and replicates an `ADuoFlight` actor | Joins via Unreal travel and calls the unreliable `ServerFly` RPC | Changes in `UNetConnection` byte counters |

Quick play uses a [JavaScript arena](web/arena.js) with local motion and host scoring. Unreal mode loads its own WebAssembly game instead. Both modes show a peer only after receiving game data.

**Game RTT** measures the time from sending a game timestamp to processing its echo from the other player. Both ends run game updates at up to 20 Hz. Waiting for the next update can add tens of milliseconds even on a local WebRTC connection. WebSocket goes through the room service on both legs. Neither measurement times the local prediction of your own ship. Rates exclude room signaling. They use decimal kB and measure data at different layers in the two modes.

**WebSocket** forwards each packet through the [room service](server/README.md). **WebRTC** uses the service to exchange an offer and answer, then uses a direct, unordered DataChannel with zero retransmissions. The WebSocket stays connected for room membership and transport changes. Direct connections may reveal network addresses. Another device must accept the request. This demo has no TURN relay. If your networks block direct traffic, select WebSocket.

A switch starts a new connection for both players. The host retains the board in the page while the room invalidates old packets and resets counters. Disconnecting a player resets the match. The remaining player takes the host seat. This is a cooperative demo with trusted invites. A production game needs authentication, server-side movement validation and its own authority model.

## How the Unreal version works

Each window needs WebGPU with BC or ASTC textures and browser storage. Both load the same Shipping build as [WebRelay](../browser/README.md). The room waits for both engines before starting Unreal admission. Each game window contains a live Unreal viewport. The arena uses a 3:2 aspect ratio to match the movement and collision calculations. A single scale fits the entire viewport to the available width without resizing live WebGPU targets.

- [DuoView.cpp](../browser/WebRelay/Source/WebRelay/DuoView.cpp) draws the ships, sky, effects and scoreboard with Slate on WebGPU. The widget handles keyboard, mouse and touch input.
- [DuoArena.cpp](../browser/WebRelay/Source/WebRelay/DuoArena.cpp) moves the guest’s ship locally on each Slate frame using the same speed limit as the listen server. Only the server checks collisions, awards points and resets the round after five sparks.
- [DuoFlight.cpp](../browser/WebRelay/Source/WebRelay/DuoFlight.cpp) sends the guest’s destination through an unreliable RPC at 20 Hz. The server replicates both positions, the score and the timestamp of the last input it processed. The guest replays newer input from the confirmed position and smooths the visual correction. The other ship follows replicated positions.
- The [page](web/duo.js) handles invites, transport selection, connection statistics and an accessible score readout. It carries an opaque round checkpoint across transport switches.

The first player starts Unreal on entering the room. The loading screen gives way to **Slate / WebGPU** once the C++ widget has painted and the engine loader has uncovered the viewport. The first connection reuses that world. While waiting for the other engine to finish loading, the ready instance temporarily limits rendering to five frames per second. It restores its previous limit before starting the NetDriver. The badge shows **Listen server** or **Game client** once the first replicated update arrives. Quick play skips the engine download.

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

With Python Playwright and Chromium installed, run from the repository root. The default checks a second window in the same browser. Add `--separate` to test an invite in an independent browser with explicit WebRTC consent. For a local test without a hardware GPU, add `--swiftshader` to use Chromium’s software Vulkan adapter. Use `--quick-only` to skip Unreal. On Linux the full test uses a separate X display.

```sh
xvfb-run -a -s "-screen 0 2048x1450x24" python3 -IB Tools/duo/test_duo.py \
  http://127.0.0.1:8123/play/duo/ "$REPORT_DIR"
```

The test fails if Unreal mode requests the Quick play renderer and samples the actual game pixels. It holds the guest’s outgoing WebSocket packets while server updates keep arriving. The guest must reach the spark locally before the host receives the input. Both scores must stay unchanged until the packets are released.

The test drives both players, checks synchronized points before and after each switch, checks that a WebRTC score changes without a binary WebSocket frame, plays through a round reset and tests touch input in both modes. It checks the copied link, transport selection before a guest joins, explicit WebRTC consent, the WebSocket fallback and viewport proportions on resize and rotation. The test captures `duo.jpg` from the Unreal match for the site preview.
