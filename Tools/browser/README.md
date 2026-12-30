# Browser transport check

Use Emscripten 6.0.10 from the UE 5.9 Wasm SDK and a Chromium build with WebTransport. Install the local peer with `python3 -m pip install -r Tools/browser/requirements.txt` in a virtual environment. From the repository root in an activated emsdk shell, run the following in a subshell.

```sh
(
  set -eu
  build=$(mktemp -d)
  trap 'python3 -c "import shutil,sys; shutil.rmtree(sys.argv[1])" "$build"' EXIT
  em++ -O1 -m64 -pthread -sPTHREAD_POOL_SIZE=1 -sPROXY_TO_PTHREAD \
    -sEXIT_RUNTIME=1 -sASSERTIONS -ISource/VaRestBrowser/Public \
    --pre-js="$PWD/Source/VaRestBrowser/Web/socketio.js" \
    --pre-js="$PWD/Source/VaRestBrowser/Web/varest-browser.js" -sALLOW_MEMORY_GROWTH=1 \
    Tools/browser/Smoke.cpp -o "$build/probe.js"
  python3 -I -B Tools/browser/peer.py "$build"
)
```

Open [the loopback probe](http://127.0.0.1:18773/) and inspect the console. The page title becomes PASS when all checks finish. Failure codes 1–2 indicate Fetch, 3 WebSocket, 4 WebRTC, 5 a WebTransport datagram and 6 a bidirectional stream, 7 heap growth, 8 the Relay HTTP policy, 9 the offline queue and 10 a Socket.IO acknowledgement. The fixture binds loopback TCP 18773 and UDP 18774. It generates an ephemeral certificate in memory and pins its hash for the two HTTP/3 tests. Keep normal browser certificate checks enabled. Stop the fixture with Ctrl+C.

The WebRTC test uses two local browser peers. The Unreal Automation case runs two native peers separately. For a real browser-to-Linux session, run the separate [replication checks](../replication/README.md).

With Playwright and its Chromium installed, run `node Tools/browser/check-page.cjs` while the peer is listening. It checks a full page reload, account isolation, rejected delivery, credential handling, redirects and the payload limit. Add `--socketio` with the current reference peer on NODE_PATH to verify nested binary attachments and both acknowledgement directions against the official server. The lightweight admission and overflow checks in `node Tools/browser/test-adapter.cjs` require only Node.

The module embeds the official [Socket.IO 4.8.4 browser distribution](https://socket.io/docs/v4/client-installation/). The MIT license ships alongside it. `python3 -IB Tools/browser/vendor-socketio.py` reproduces the scoped bundle from its pinned npm SHA-512. This is a maintainer operation. Games require neither npm nor a CDN.

## Incremental HTTP

Run `node Tools/browser/test-stream.cjs` with Node 22 or later. This exercises the page adapter with a controlled Fetch body, including a stalled consumer, cancellation, timeout, HTTP error and the handoff of 64 KiB pieces. The Unreal client parses SSE after copying each piece into Wasm. See [the HTTP guide](../../docs/dev/using-varest.md#stream-an-http-response).

The Development game below also tests the full path from Fetch to C++ callbacks. For both an SSE POST and a binary GET, the loopback server holds the final bytes until the game thread acknowledges the first event or binary prefix in a separate request. A client that buffers until EOF cannot pass. The game checks multiline UTF-8 data, event IDs, binary bytes including NUL, an empty final response body and cancellation from the first of two events.

## Packaged UE 5.9 game

WebRelay is a Wasm-only C++ game. It runs one sequence on the game thread using the same typed HTTP, WebSocket, Socket.IO and WebRTC API as the desktop game. The last two exchanges use the browser WebTransport adapter. It checks worker dispatch and cross-origin isolation, fetches a profile, grows shared Wasm memory, then checks binary WebSocket echo, a Socket.IO join acknowledgement, a WebRTC round trip, and both WebTransport datagrams and bidirectional streams. The peers exchange SDP in memory. The game prints the outcome in its viewport and the browser console.

On Linux, point `UE` at a UE 5.9 source tree with a working editor, ShaderCompileWorker, UnrealPak, the Wasm platform and Emscripten 6.0.10. Set `RUN` to a new absolute directory outside the repository. Use a separate tree for this build. The engine's Wasm tools require Python with Brotli and Playwright installed.

```sh
python3 -IB Tools/browser/unreal.py prepare "$RUN/WebRelay"
project="$RUN/WebRelay/WebRelay.uproject"
tools="$UE/Engine/Platforms/Wasm/Build/Tools"
bash "$UE/Engine/Build/BatchFiles/Linux/Build.sh" WebRelay Wasm Development -Project="$project"
bash "$UE/Engine/Build/BatchFiles/RunUAT.sh" -nocompile -nocompileuat BuildCookRun \
  -project="$project" -platform=Wasm -clientconfig=Development -skipbuildeditor -nocompileeditor \
  -skipbuild -unrealexe="$UE/Engine/Binaries/Linux/UnrealEditor-Cmd" -cook -map=/Engine/Maps/Entry \
  -stage -pak -iostore -package -archive -archivedirectory="$RUN/archive" -unattended -utf8output \
  -AdditionalCookerOptions="-unattended -nopause -nosplash -nullrhi -NoSound -NoAnalytics"
python3 "$tools/deploy/check_stage.py" "$RUN/archive/Wasm"
```

In a second terminal with the [peer dependencies](requirements.txt) installed, run `python3 -IB Tools/browser/unreal.py serve` from the repository. The local profile response supplies a temporary certificate pin for the HTTP/3 fixture. This test shares TCP 18773 and UDP 18774 with the standalone probe. Run one at a time. For a manual run use `bash "$RUN/archive/play-webrelay.sh"`. For automation set `PROBE_CHROME` to the Chromium executable and run both checks below. A successful engine boot alone does not check the networking result.

```sh
python3 "$tools/web/webrun.py" run --stage "$RUN/archive/Wasm" --fixture boot --out "$RUN/boot" \
  --stop-after-ready 12 --chrome-arg=--enable-features=Vulkan --chrome-arg=--use-angle=vulkan
python3 -IB Tools/browser/unreal.py check "$RUN/boot"
```

## Public game

[Quick play](https://varest.ufna.dev/play/) uses the plugin’s [browser transport](../../Source/VaRestBrowser/Web/varest-browser.js) without starting Unreal. Its offline save uses a separate IndexedDB scope. Reload the page before reconnecting to recover the pending save. A successful PUT removes it. No WebGPU or Wasm download is required.

[Launch the UE 5.9 Shipping build](https://varest.ufna.dev/play/?mode=unreal) for the same four experiments through Unreal. The download is about 41 MB with gzip compression on the [VaRest host](../../site/README.md#production). The uncompressed cache entries total about 96 MB. The launcher chooses a render target at startup and keeps it stable during rotation and resize. Desktop renders at 1920 to 2880 pixels wide, depending on window size and pixel density. Phones use 1024 × 640. On narrow screens the large touch controls press the Slate buttons. If the [Slate layout](WebRelay/Source/WebRelay/WebRelayPlay.inl) changes, update the matching canvas coordinates in [play.html](play.html) and run the touch test.

Both modes run two WebRTC peers in one browser tab. The profile is a same-origin GET. The service worker for this game handles a synthetic 503, optional extra latency and the simulated score PUT. Nothing is written to a shared leaderboard.

### Package both GPU formats

Use a fresh project prepared as above. Build **Shipping** once. Cook the same entry map twice. The desktop cook supplies BC textures, while the ASTC cook covers phones and other adapters without BC. The loader selects one set before downloading game data. Both use the same executable.

```bash
bash "$UE/Engine/Build/BatchFiles/Linux/Build.sh" WebRelay Wasm Shipping -Project="$project"
package_webrelay() {
  bash "$UE/Engine/Build/BatchFiles/RunUAT.sh" -nocompile -nocompileuat BuildCookRun \
    -project="$project" -platform=Wasm -clientconfig=Shipping -skipbuildeditor -nocompileeditor \
    -skipbuild -unrealexe="$UE/Engine/Binaries/Linux/UnrealEditor-Cmd" -map=/Engine/Maps/Entry \
    -stage -pak -iostore -package -unattended -utf8output \
    -AdditionalCookerOptions="-unattended -nopause -nosplash -nullrhi -NoSound -NoAnalytics" "$@"
}
package_webrelay -cook -stagingdirectory="$RUN/Base"
package_webrelay -cook -cookflavor=ASTC -stagingdirectory="$RUN/Mobile"
package_webrelay -skipcook -stagingdirectory="$RUN/Base" -WasmAddTextureSet="$RUN/Mobile/Wasm_ASTC"
mkdir -p "$RUN/Public"
rsync -a --exclude=wasm-texture-sets.json "$RUN/Base/Wasm" "$RUN/Base/Wasm-Debug" "$RUN/Public/"
python3 "$tools/deploy/check_stage.py" "$RUN/Public/Wasm"
```

UE 5.9 writes its build record `wasm-texture-sets.json` outside the runtime manifests. Its stage checker rejects that extra file. Keep the original stage for repackaging. Check and publish a fresh copy without that record. The loader uses the tags in `index.html`, `wasm-manifest.json` and `wasm-cache.json`.

Pass the checked combined stage to the [site packager](../../site/README.md#publishing-the-browser-game). It checks both texture sets in the loader and manifests, excludes debug companions and adds the demo service routes. Never publish the Development harness. It connects to local fixtures.

### Verify the public game

Serve the unpacked site over localhost or HTTPS. Run `python3 -IB Tools/browser/test-play.py http://127.0.0.1:8000/play/ /tmp/relay-check` with Python Playwright, a graphical session and a WebGPU-capable Chromium. The test checks Quick play at five viewport sizes with WebGPU disabled. The desktop test checks render resolution on a 1711 × 1210 viewport. The touch test uses Chromium’s SwiftShader adapter with real ASTC support and masks BC. Both tests inspect package downloads, sample the rendered controls before and after a resize, check HTTP responses and verify both binary DataChannel deliveries. On Linux, run in a separate X display with `xvfb-run -a -s "-screen 0 2048x1450x24"` before the command to keep desktop mouse input out of the test. Use `--quick-only` to skip both WebGPU launches.

## TURN reliability check

`test-turn.py` opens two independent Chromium contexts per connection. It exchanges SDP through the test runner, rejects every non-relay candidate, and checks that binary messages return once and in order. The default `iceTransportPolicy` remains `all` for games. This test passes `relay` explicitly to the page adapter.

Use an isolated coturn UDP listener on 127.0.0.1 port 18776, with a temporary long-term credential for user `varest` and realm `localhost`. Bind the relay to loopback, restrict peers to loopback and turn off external listeners. Loopback peers must only be allowed in this isolated test. Set `VAREST_TURN_PASSWORD` through the process environment. Install Playwright for Python with Chromium or point `PROBE_CHROME` to an existing Chromium executable.

```sh
python3 -IB Tools/browser/test-turn.py --cycles 10 --packets 512
```

This checks TURN routing and repeated teardown inside one machine. Real mobile network changes, background suspension and credential rotation require device runs.
