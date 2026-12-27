# VaRest 2 network dependencies

Linux x86-64 source review on 16 December 2026. Run `python3 -IB Tools/network_inventory.py /path/to/Engine` for the local JSON inventory. It records version evidence from Unreal rules and headers, artifact hashes and separate test dependencies. A version match alone does not establish vendor security coverage.

| Component | Selection | Maintenance |
| --- | --- | --- |
| VaRest WebSocket and native Socket.IO | [libwebsockets 5.1.0](https://github.com/warmcat/libwebsockets/commit/5f39aa483715b813f4d85a692fcb361b5d8d0c1b), private Linux x64 build | VaRest owns the [recipe](../../Tools/build_lws5.sh), [route patch](../../Tools/lws5-route.patch) and [manifest](../../Source/ThirdParty/VaRestLws5/provenance.json) |
| Browser Socket.IO | [4.8.4](https://socket.io/docs/v4/client-installation/) | VaRest pins the npm SHA-512 and checks the scoped bundle before staging. The MIT notice ships with the script |
| Native HTTP and TLS | libcurl 8.17.0, nghttp2 1.64.0, OpenSSL 1.1.1t, zlib 1.3 | UE build owner. The private WebSocket client still uses engine TLS |
| Native serialization | RapidJSON 1.1.0 plus UE JSON | UE build owner |
| Native DataChannel | WebRTC 5414 / M109 | UE build owner. Verify Chromium security backports and the supported upgrade path with the vendor |
| Wasm | UE SDK Emscripten 6.0.10 | UE build owner. Browsers supply Fetch, WebSocket, WebTransport and RTCPeerConnection |
| Socket.IO interop only | Socket.IO 4.8.4, socket.io-parser 4.2.7, engine.io 6.6.13 and ws 8.23.4 | [Test lock](../../Tools/testserver/sio-interop/package-lock.json) |
| HTTP/3 fixture only | aioquic 1.10.0 and cryptography 51.0.1 | [Pinned requirements](../../Tools/browser/requirements.txt) |

## Scope of the WebSocket update

[Module rules](../../Source/VaRestWebSocket/VaRestWebSocket.Build.cs) select the private SDK on non-merged Linux x64 Development Editor modular builds and Development or Shipping Game monolithic builds. Only the Editor configuration was executed in this pass. The stock UE fallback still uses its bundled LWS, 3.0.0 on this host. Legacy native-owner qualification requires the explicit checkout-only probe switch. The source package omits the historical private archives.

The private client resolves the physical TCP destination off the service thread. Each connection uses an approved numeric candidate, retaining the original Host and TLS name. For a proxy the physical endpoint is its host without the port. The proxy fixture checks the original CONNECT target, Host and proxy credentials. Redirects are rejected before a second handshake on this path.

Reproduce with `bash Tools/build_lws5.sh /path/to/Engine /tmp/new-varest-sdk` using the pinned UE Linux SDK. The recipe checks the upstream archive, prefixes all externally defined C symbols and removes temporary build paths. Two builds produced SHA-256 `bdac2654e2a035f455f5bfb31ab818479424c4ee1a88baf76b87e5f0cc200212` for the static library. Packaging verifies the file set, hashes, patch and recipe. The manifest is a reproducibility check. Authenticate releases separately.

## Risk boundaries

[Public OpenSSL 1.1.1 support ended in 2023](https://openssl-library.org/post/2023-09-11-eol-111/). Epic or the downstream engine maintainer must supply evidence of backported fixes for the exact engine revision. The same applies to the networking and media stack. Switching one static library cannot update all instances in an Unreal process. The [original audit](varest2-release-audit.ru.md) records upstream comparisons.

Use HTTPS or WSS for sessions. VaRest rejects known credential headers and applied client credentials over cleartext outside exact loopback hosts. Custom payloads, redirects inside the UE HTTP backend and arbitrary game-defined query fields require service-level controls. Do not send secrets to redirecting routes. The Web adapter disables Fetch redirects.

## Test and demo dependencies

The [Socket.IO test server](../../Tools/testserver/sio-interop/) runs one pinned official version on loopback. Recovery is enabled and disabled on separate ports. Unreal Automation checks EIO 3 rejection and missing `maxPayload` with scripted frames on the existing fake socket transport. These are behavior checks. They do not certify specific historical server builds.

The [Duo service](../../Tools/duo/server/package-lock.json), [GraphQL reference server](../../Tools/testserver/graphql/package-lock.json) and Socket.IO test server each pin [ws 8.23.4](https://github.com/websockets/ws/releases/tag/8.23.4) as of 27 December 2026. The explicit Socket.IO pin makes the shared Engine.IO and Socket.IO adapter dependency visible to Dependabot version updates. Run `npm ls ws --all` after `npm ci` in each directory to check for older nested copies. The Unreal plugin ships without these Node packages.

[Dependabot](../../.github/dependabot.yml) proposes weekly updates for all three npm projects, the WebTransport Python requirements and GitHub Actions. Compatible `ws` version updates share one pull request. After merging a Duo dependency change, [redeploy the room service](../../Tools/duo/server/README.md#deploy) to update the running process.

[Dependency checks](../../.github/workflows/dependencies.yml) run on pull requests, pushes to develop and a weekly schedule. They audit the tracked npm locks and the Python fixture, then exercise the GraphQL browser adapter and Duo rooms. Unreal's third-party libraries and the vendored browser bundle still require separate review.
