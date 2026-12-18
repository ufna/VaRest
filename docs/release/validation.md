# VaRest 2 validation

## VaRest 2.2.0 / 19 December 2026

Linux x86-64, Unreal Engine 5.9 Development Editor. A separate project used the existing engine libraries. UBT graphs were checked before replaying plugin actions and project metadata. The test copies of the modules built without shared PCHs. Native results cover this toolchain. Windows, macOS, mobile, consoles, Wasm packaging and UE6 require separate qualification.

| Check | Result |
| --- | --- |
| Unreal Automation | 945 of 945 in one run. This covers 919 VaRest tests, one Relay session boundary test, five PsData adapter cases and 20 upstream PsData tests. The 919 core tests also passed independently. |
| [PsData 2.1](https://github.com/PushkinStudio/PsData/commit/832f25d9ad7effad281be7a9440dd3e81e81a1da) | All 20 upstream tests passed separately. The optional adapter leaves the main plugin independent of PsData. |
| Reference servers | 11 of 11. One GraphQL reference test, two PsData integrations and eight Socket.IO cases ran against GraphQL.js 17.1.0 and Socket.IO 4.8.4. |
| [Replication](../../Tools/psdata/#replication) | WebSocket and WebRTC NetDrivers each replicated a PsData snapshot, a delta and RPCs for two successive clients. Both also passed with 10% simulated packet loss and 35 ms packet lag. |
| [Relay](../../Demo/) | All 20 desktop experiments passed with and without PsData. The model version delivered one level event. The extracted Relay archive ran with the isolated plugin binaries. All 543 C++ source and header files matched their build inputs. |
| LAN discovery | On one Linux host, two isolated network namespaces shared a virtual Ethernet link. Relay ignored two invalid announcements and accepted room 42 with three seats. An independent UDP receiver verified all 20 advertisements from Relay. This covers multicast across the link, without testing a physical router or Wi-Fi. |
| [Socket benchmark](socket-performance.md) | 1,839,301 TCP echoes, 96 reconnects and 230,550 UDP echoes over 120 seconds per transport. Includes game-thread callbacks in both directions. |
| Browser | Chromium ran the page adapter against GraphQL.js for a partial query, a keyed mutation, SSE and WebSocket. The adapter and streaming checks also passed in Node. These checks cover the bridge independently of a Wasm game build. |
| Inspector | 35 Inspector automation cases in the main suite. The separate MCP stdio test passed. In a rendered game we inspected [30 TCP samples](../../site/tcp.jpg) and a [six-byte UDP announcement](../../site/udp.jpg). The native message view shows framing and size with no body action. |
| Source packaging | All 512 combinations of nine packaging flags were staged and checked for expected module selection, source files and platform exclusions. The ZIP audit compared VaRest in the standalone package and in Relay, checked the separate adapter, platform declarations, guides, release links and social cover. |
| Website | Chromium exercised TCP and UDP loss and recovery controls, reduced motion and mobile navigation. The packaged homepage and standalone HTML fit 27 viewport widths from 320 to 1920 pixels. Intercepted analytics requests verified Inspector and adapter events and no tracking with DNT or GPC. |

**Linux desktop startup.** In UE 5.9 with Vulkan, some launches stalled before the VaRest modules loaded. Stack samples showed the CascadeRuntime static sampler initializer waiting for the render command pipe while the render heartbeat waited for the dynamic loader. The graphical `relay.py play` launcher now supplies `-norenderthread` on Linux. Two consecutive runs from the extracted archive loaded a profile, completed experiments 17–20 and opened Inspector. The plugin and other projects retain their rendering settings. Build source distributions in place. Relocating prebuilt Linux editor modules can invalidate their library search paths.

The editor logs include engine startup warnings, deprecated file-system cache and PsData redirect warnings, plus expected failures from negative fixtures. The isolated test network permits loopback and virtual LAN traffic. `HomeScreen.EnableHomeScreen=0` was supplied to the editor runner and appeared in the startup log.

## [VaRest 2.2 development](../../Integrations/VaRestPsData/) / PsData / 18 December 2026

Linux x64, UE 5.9 Development Editor and [PsData 2.1 at 832f25d](https://github.com/PushkinStudio/PsData/commit/832f25d9ad7effad281be7a9440dd3e81e81a1da). An isolated project used the existing engine libraries. The plugin actions were checked against fresh UBT graphs and replayed without generating shared PCHs. This check covers editor modules and headless runtime behavior on Linux.

| Check | Result |
| --- | --- |
| Unreal Automation | 941 passed. 916 existing VaRest tests, five adapter tests and 20 upstream PsData tests. |
| Live reference servers | Three tests passed against GraphQL.js 17.1.0 and Socket.IO 4.8.4. The model tests include SSE, WebSocket, a queued mutation replay and a Socket.IO command and response. |
| [Relay](../../Tools/psdata/) | All 16 desktop experiments passed with PsData enabled and again with PsData absent. The model variant emitted one level change in experiment 01. |
| Replication | A dedicated server and two successive client sessions per driver verified a PsData snapshot, a server patch, a client event and matching RPCs on both VaRest NetDrivers. Repeated with simulated 10% loss and 35 ms lag. |
| Inspector | The stdio test exercised eight tools. A temporary editor fixture verified the four model tools over the real local MCP bridge. The level changed from 2 to 12. The supplied token, string value and hidden field were absent. |
| Packaging | 256 source option combinations passed descriptor and folder checks. The ZIP audit compared VaRest in the standalone package with the copy in Relay. The adapter ships separately. |

## [VaRest 2.1.0](2.1.0.md) / [GraphQL](../dev/graphql.md) / 18 December 2026

The [JSON benchmarks](json-performance.md) compare VaRest 2.1.0 with Unreal Engine 5.9’s built-in reader across four inventory responses. They include individual run medians, a separate retained-memory measurement and reproduction steps.

The release uses the C++ sources from [275c165](https://github.com/ufna/VaRest/commit/275c165012d47e078781531ff4c28934e3bec332). The Linux UE 5.9 run passed 916 of 916 VaRest tests. The isolated editor used plugin and Relay modules compiled and linked from the reviewed build actions against existing engine libraries. The run excluded engine PCH actions. The startup log confirmed `HomeScreen.EnableHomeScreen:0` and included the known LinuxDeviceProfileSelector warning. The Inspector test exercised retention and redaction with 300 operations and 40 updates to one subscription. The MCP stdio contract passed separately.

[Interop.VaRest.GraphQL.ReferencePeer](../../Tools/testserver/graphql/) passed twice against the same GraphQL.js server. It covered partial data, a cached read, an account change, no-store, a lost mutation acknowledgement, validation errors, SSE, two subscriptions on one socket, cancellation, re-subscription after close code 1012, a protocol error response, offline replay, a single unkeyed write on 503 and rejection of an empty 204. Desktop Relay completed all 16 lessons and flushed its queue. The extracted Relay archive repeated the run with the same locally compiled modules after matching their runtime sources.

Chromium used the browser adapter against the reference service for a Unicode query, a deduplicated write and both event transports. This check covers the JavaScript bridge. The Wasm project was staged without building a new game binary. Native execution covered Linux only. All 128 source packaging profiles passed. The two full archives contain identical plugin trees and the native Fab archive includes the GraphQL guide.

## [VaRest 2.0.0](2.0.0.md) / 17 December 2026

The source archives contain the same 544 plugin files, including the versioned integration guides. All 64 combinations of packaging options produced the expected module lists and platform settings. This checks package contents. It does not imply a native build of every combination.

The runtime and editor sources are unchanged from [the dependency cleanup](https://github.com/ufna/VaRest/commit/78bdcb928f7567b7d8d76c21692a8e317f13a155). The 914-test result below is from that commit.

On Linux, we compiled and linked the ten plugin and demo modules from the source bundle against the existing UE 5.9 editor libraries using the isolated build method below. The first run exposed missing renderer settings and compression assets. The final Relay project opts into Cascade and ACL for the editor only. We extracted the final ZIP, reused those binaries with identical C++ sources and ran `relay.py play --smoke` with the local service. All 12 experiments passed, including Live orders over SSE. The queue drained and the process exited successfully. The engine logged a LinuxDeviceProfileSelector warning. HTTP 422, 503 and 401 were intentional responses.

## Socket.IO dependency cleanup / 17 December 2026

The isolated UE 5.9 Linux editor run passed 914 of 914 VaRest tests. The 12 Socket.IO tests include rejection of an EIO 3 handshake and exact byte limits with and without a fallback override when OPEN omits `maxPayload`. The first run lacked the public test certificate in the temporary plugin directory. Restoring that fixture fixed the only failure. Startup warnings included a DDC fallback and missing optional ACL settings.

All eight separate loopback tests passed with the official Socket.IO 4.8.4 server. The two reconnect tests exercised recovery enabled and disabled. Older server binaries are no longer installed. The native WebSocket and WebRTC drivers each passed the replication and RPC check with two successive clients. These checks used the isolated plugin build method below.

## UE6 game world on varest-2 after Preview 1

The [Verse lab](../dev/verse-next.ru.md) now exercises an actual game world on Linux using ue6-main at `8c550612d0b4`. This addition is in the development branch after the preview tag. Two independent runs of `VerseRelayEditor -game` each loaded Entry twice. Both worlds fetched a profile, retried HTTP 503 to 200 and canceled a request. The client received a delayed HTTP 200 after travel without calling the destroyed actor's callback. In the new world, the PublicUser Verse function accepted the profile at level 27 and rejected level 0.

The public VNI and live VM checks passed again. Third-party `<native>` declarations still failed with V3593. The lab passes `verse.ForceCompileFramework=0` to load the public package. Two engine self-tests reported errors in `LogFilterScopeTest.cpp` and `TextPropertyTest.cpp` on startup, including a control run without the VaRest scenario. The separate Linux Development Server target built and linked. Launching it without cooked content stopped before BeginPlay at the default material.

## Developer Preview 1 / 17 December 2026

The isolated Linux run rebuilt the project plugins and Relay modules against the existing UE 5.9 editor libraries. The action graph was inspected before compiling. This used plugin-only compilation and linking, with PCH use replaced by ordinary header includes, followed by Unreal Automation without another build. Startup still reports unrelated engine warnings.

| Run | Result |
| --- | --- |
| VaRest automation | 909 passed, zero failures, including concurrent queue recovery and delayed cancellation |
| Integration repeat | 83 passed after moving the optional MCP process to Content/Python |
| Local MCP | All four tools returned live data. The local replay override returned HTTP 429. No service request was issued for that replay. |
| Wasm Development | Chromium booted on WebGPU, grew the heap, received typed data on retry, hit the cache and replayed the offline PUT. Socket, Socket.IO, WebRTC and WebTransport checks passed. |
| Wasm Shipping | The static site game made a real profile request, replayed a queued write to its local service worker, retried a synthetic 503 and received the four-byte packet in both directions. The resize test completed without WebGPU validation errors. The engine's release scan reported zero findings and one stock font path warning. |
| TURN | Ten connections between two local browser contexts with only relay candidates. All 5,120 binary echoes returned in order. |
| UE6 | Public VNI accepted, direct external native declaration rejected with V3593. The live VM received one callback from a game-thread ticker. No VM references crossed ticks. |

The browser queue check covers reconnection in a single session. Browser storage may be ephemeral or unavailable. The TURN fixture runs on loopback. Hardware handoff and sustained device testing remain separate. The archive checks verify module selection and identical plugin files in the two source downloads. They cannot establish binary compatibility with another native toolchain.

## Earlier development run

16 December 2026 / Linux x86-64 / local UE 5.9 editor libraries / 2.0.0-dev working tree

## Release check on 16 December

The full checkout run used the VaRest filter and a temporary Relay project linked to the local Linux editor libraries. The plugin and demo alone were compiled. An additional translation unit in the temporary Relay module included the public profile service header extracted from the packaged guide. This checks compilation with public module dependencies. Relay supplied the running game calls. Its standalone smoke also waited for a managed offline queue pause and verified the Flushed result. A separate Vulkan PIE walkthrough completed all eleven actions. After the full suite, only Inspector tab order, initial guidance and spacing changed in code. The resulting build passed all 33 Inspector tests. At 125% UI scale we repeated Profile, Retry and WebRTC and checked the floating and docked panels.

The late-validator case runs two conditional reads. A new 200 or no-store response completes before the old 304. A second client with a cold memory cache then reads the same disk directory. An Inspector test presents 5,200 messages, checks that the latest one is visible and finds an old message outside the default window. A separate HAR test exports one peer with zero and one approved message IDs. These are short regression tests. The larger throughput figures below refer to an earlier run.

The [production site](https://varest.ufna.dev/) serves the editor captures over HTTPS. Chromium checked all four views, the expanded Socket.IO image and suppression of the anonymous counter under privacy controls. The separate browser adapter check uses `node Tools/browser/test-adapter.cjs` for invalid options, overflow and terminal cleanup. Rows below for official interop, browser transport, source permutations, Python fixtures and alternate backends retain their earlier qualification results.

The updated isolated Linux editor build ran 907 tests, followed by the separate Socket.IO interop suite and the 11 Relay checks. A second build from the staged Relay source also completed all 11 checks. The new private LWS 5.1.0 SDK passed direct and authenticated proxy WSS with dual-stack address fallback. The SDK was rebuilt independently with the same archive SHA-256. A separate UE 5.9 source build compiled the Wasm game and UnrealPak, then used the stock editor to cook the Entry map.

## Results

| Surface | Result | What was exercised |
| --- | --- | --- |
| Unreal Automation | 907 / 907 | HTTP 606, JSON 114, integration 83, WebSocket 59, Inspector 34, Socket.IO 9, WebRTC 1, Relay session boundary 1 |
| Fast selection | 10 / 10 | Exact paths already included in the 907 |
| Inspector selection | 34 / 34 | Included in the 907. The socket history test checks local cancellation, the WebRTC filter and DataChannel HAR entries without an HTTP upgrade. |
| Source staging | 32 / 32 | All packaging flag combinations produced the expected module set, excluded test suites and refused an occupied destination. |
| Python fixtures | 109 / 109 | HTTP 50, WebSocket 45, proxy 6, route proxy 8 |
| Separate Socket.IO interop | 10 / 10 | Official peers over plain loopback. Seven cases on 4.8.4, recovery on 4.5.4, payload handling on 4.4.1 and **expected rejection** on 2.5.1 |
| Relay | 11 / 11 | Callback-driven game checks with the local service. Also exercised the controls in a Vulkan game window on a private X display. |
| [WebRelay](../../Tools/browser/README.md#packaged-ue-59-game) | Passed | UE 5.9 `3eff67728f3a`, Development Wasm64, Chromium 156 on Linux, forward WebGPU. READY in 2.915 s with 46,256,169 bytes transferred at the harness default of 300 Mbit/s. HTTP profile, binary WebSocket echo, Socket.IO acknowledgement, WebRTC echo, WebTransport stream and datagram all completed in the game. Shared worker memory grew from 512 to 608 MiB. No WebGPU errors. |
| Browser transports and HTTP policies | Passed | Standalone Wasm64 on a pthread, Emscripten 6.0.10 and Chromium at -O1 and -O3. Fetch, WebSocket, Socket.IO, WebRTC, WebTransport stream and datagram. Includes shared heap growth, cancellation, deadline, retry, public cache, IndexedDB across reload, isolation and rejected delivery. Verified nested binary events and acknowledgements in both directions with Socket.IO 4.8.4. |
| AI report | Passed | 503 → 200 replay on a fake transport, baseline timing, secret exclusion and 10,000 attempts with bounded output. Included in the Inspector selection. |
| [Verse on ue6-main](../dev/verse-next.ru.md) | Passed in VM | Linux `8c550612d0b4`, 58/58 stock cases from 42 VerseCmd scripts. A separate C++ host passed live VaRest HTTP results into Verse, including a retry after 503 and cancellation. Verse rejected an invalid profile. |
| UE6 third-party package | Partial | VNI generation and VerseRelayServer Development build and link succeeded. The compiler rejects a public plugin's `<native>` declaration with V3593 (`epic_internal`). No Editor or cooked server session was run. |
| Native to browser | Passed | A separate temporary UE test sent five binary bytes through the real native peer and verified the echo from the website adapter in Chromium. Local file signaling only. Excluded from the 905. |
| Website and standalone site HTML | Passed | Chromium at 320–1920 px. In-editor gallery, prompt copying, settings views, GitHub release links, reduced motion and keyboard navigation. |

The site map and game pulses are illustrations. The game requests and DataChannel echoes use real transports. The public homepage presents in-editor captures. Browser echo testing remains in Tools/browser. The measurements include application scheduling. Relay ran both in a development checkout and as a separate test-free source package. Browser persistence was exercised by the [standalone C++ probe](../../Tools/browser/README.md) and page script. The WebRelay stage passed the engine scanner with one stock font path warning. The repeated boot, including one run with audio disabled, logged a late callback after harness exit 0. An instrumented run traced it to Emscripten’s pthread `checkMailbox` calling `callUserCallback` after shutdown. With the Relay service stopped, Unreal reached READY and the game correctly reported failure on the profile GET. Restarting Relay restored all network checks. Shipping, TURN, remote signaling, wide-area behavior, TLS interop with the Node peers and platform parity require separate checks.

## Editor onboarding pass

The full source package was linked alongside RelayLab in a temporary UE 5.9 Linux project using the guarded method below. Project Settings → Plugins listed VaRest HTTP, WebSocket, Socket.IO, WebRTC and Inspector. Switching Capture Headers off and back on in the editor persisted bCaptureHeaders=False and True in the temporary project’s DefaultGame.ini. During Play in Editor we exercised retry, offline replay, WebSocket reconnect and WebRTC echo. The WebRTC filter showed both peers, opposite message directions and four payload bytes each way. The offerer reported a direct ICE path and RTT. The updated HTTP settings label and tooltip were checked in [Project Settings](json-naming.png). The site screenshots show the actual settings pages, the four scenarios and the Inspector timing, frame and WebRTC message views. Relay already opts in to VaRest in its project descriptor. This run does not qualify every project’s first compilation or a binary distribution.

Chromium reported zero cumulative layout shift in the homepage check at 1366 × 768, both on a cold HTTP load with a delayed type stylesheet and when opening the standalone HTML. The check covered the menu, all twelve gallery choices, enlarged views, clipboard, the reduced-motion preference and widths from 320 to 1920 px. All three release links point to GitHub Releases. The website archive and standalone HTML exclude the two source packages. These results cover Chromium on this Linux workstation.

## Desktop transport regression

The UE libwebsockets 3.0 path lost frame boundaries on repeated pauses during a packed read. Three of the five wire pressure cases exposed the problem. The engine-library path now pauses the socket after the service pass and retains the unread tail in bounded per-connection storage. The existing private Linux parser still pauses inside the callback.

A separate Linux x86-64 project selected UE’s library and excluded the Linux-only owner and private DNS hooks. All 123 WebSocket, Socket.IO and WebRTC checks passed in that configuration, including 65,536 ordered messages across 16 pauses, 48 consecutive single-message pauses and a 65,539-byte fragmented message. Relay completed 11 of 11. The Windows test peer also compiled to an x86-64 COFF object with MinGW using standalone type and include shims. That check covers only the fixture.

## Native build method

Used temporary projects with an unchanged engine and no build of the shared VaRestHost. Generated a fresh UnrealBuildTool `-WriteOutdatedActions` graph for each revised native input. Only the project plugin and demo actions were replayed. Inspected compile commands, response files, unity members, dependencies and outputs. The replay used Clang with the original PCH header as an ordinary include and debug information disabled. It wrote scratch object files, linked only plugin shared libraries against existing engine binaries, and supplied isolated editor module manifests. This exercises real loading, linking and gameplay. It is not a normal UBT end-to-end build, standalone non-unity qualification or a monolithic game link.

The full checkout and staged Relay project were built separately. The default two-module consumer and official Socket.IO interop results were obtained in the previous native pass, before adding the optional browser and peer modules. In the minimal game the log confirmed loading VaRestJson and VaRestHttp, completing initialization and exiting with status zero. The Relay package passed the scripted launch through its own Python wrapper. Checking undefined VaRest symbols before launch caught two missing Inspector helpers left by the visual scripting removal. The real-peer runner exposed an empty interop filter after the old editor module was removed. Its native tests now live in VaRestSocketIO.

The editor reported existing startup diagnostics including missing fx.GPUSimulationTextureSizeX/Y settings and unavailable ACL compression assets with optional engine plugins disabled. The automation log recorded `HomeScreen.EnableHomeScreen:0` from the forced device profile. This setting only addresses the editor Home Screen probe. Failure scenarios deliberately emit additional network diagnostics.

For the review of library behavior and developer-facing contracts see the [independent audit](../dev/varest2-independent-review.ru.md). The [Inspector walkthrough](inspector-review.ru.md) covers the editor workflows.

## Inspector under load

A temporary generator in the isolated Relay project fed the trace API while the real Slate window was open on a private Vulkan display. Editor capture used the default 64 MiB history, 16 MiB pending queue and 5,000 frames per socket. The generator reused one 16 KiB binary buffer and alternated directions. Binary excerpts stayed off. This measures capture and presentation of synthetic events. There was no network transfer, signaling or codec work. The probe and timing hooks were removed before the regular build.

| Input | Observation after draining |
| --- | --- |
| 500 editor ticks × 200 WebRTC messages | 50,000 each way, no queue drops. The last 5,000 remained, 95,000 rolled out, 13,481,600 bytes charged to the store. [Live view](inspector-load.png) |
| HAR of the same peer | One entry, 5,000 DataChannel messages with empty data, IDs 95,001 through 100,000. The file reported both totals and 95,000 evictions. |
| 20,000 HTTP start/completion pairs at 100 per tick | 3,089 records remained, including the last 200 OK. No queue drops. No intermediate dispatch events were generated. |
| 4,096 HTTP pairs at 32 per tick, each with a 64 KiB request excerpt | 256 MiB submitted over time. 706 records with excerpts remained, including the latest 200 OK. No queue drops. |
| 40,000 WebRTC messages in one tick | The queue reached 16,777,088 bytes. Capture counted 14,534 messages and dropped 25,466 events. [Overflow marker and counter](inspector-overflow.png). The next HTTP 200 and two messages appeared without a restart. Generating the burst itself took 74.7 ms on the game thread. |

Clear separated the phases. After the last clear, history returned to its initial allocation of 6,005,760 bytes. The highest store charge was 67,108,672 bytes. These counters do not bound process memory or frame time. No refusal of an entire row or trace contract violation was counted at the checkpoints. This was a short single-machine run. Long sessions, multiple concurrent peers, opt-in binary capture at this rate and sustained traffic above the drain rate remain unmeasured.

The original capture posted a second trace event even for a binary description with no bytes. After 90,000 generated messages that run already had 50,378 dropped **events**. Inlining the empty description removed the extra queue work. A separate slowdown remained as deleted slots accumulated in the retained-key lookup. Closing those gaps on removal restored short searches.

With inline descriptions in both runs, ticks 200–549 had a median capture service time of 10.08 ms before index compaction and 0.24 ms after it. The respective p95 values were 12.99 and 0.33 ms. The final view-model refresh had a median of 1.04 ms and p95 of 3.24 ms in that window. Timers covered the service tick and model refresh separately, excluding rendering. Only durations over 0.01 ms were logged. These are local observations, with no FPS guarantee.

For the updated capture views see [WebSocket](../../site/frames.png), [Socket.IO](../../site/socketio.png), [WebRTC](../../site/channel.png) and [HTTP](../../site/inspector.png). The editor and counters in these images are from a real PIE run of the eleven Relay actions.

## Suite size and scope

Against `e31d445`, C++ test sources fell from **206 files and 85,062 lines** to **156 files and 72,672 lines** across the native transition. Counted newline characters in .cpp, .h and .inl files below Source/VaRestTests or a Tests directory under Source. This includes the optional probes. The change removes 12,390 lines net, about 14.6%. The biggest suites are still HTTP and integration. Reducing the number of registered names alone would hide the cost of the same assertions.

The default run retains behavior checks for cache freshness, queue persistence, refresh, request ownership and transport behavior. Historical raw engine libwebsockets probes are now conditional on the qualification target. Neither those probes nor benchmarks were run for this review. A source package excludes the independent test module and module-local test directories. The default runtime install contains HTTP and JSON with cache and queue.

## Reproduction

[Browser automation](../../Tools/browser/README.md), [dependency inventory](../dev/network-dependencies.md) and [the separate Verse experiment](../dev/verse-next.ru.md) have their own prerequisites. The historical version matrix above records an earlier run. The current runner installs a single pinned Socket.IO version and tests both recovery modes. The default Unreal suite covers the missing payload limit and incompatible handshake.

See [host setup and fixture commands](../dev/host-project.md). Use a separately built development checkout for automation. The game archive excludes tests. Set VAREST_PROJECT and VAREST_ENGINE to match the editor you built. Choose an unused absolute directory for INTEROP_OUTPUT. The official peer requires Node and npm.

```sh
Tools/run_tests.sh --no-build --json --smoke
Tools/run_tests.sh --no-build --json VaRest
Tools/run_interop.sh --no-build \
  --editor "$VAREST_ENGINE/Engine/Binaries/Linux/UnrealEditor-Cmd" \
  --project "$VAREST_PROJECT" --output "$INTEROP_OUTPUT"
```

The runner rejects empty selections, incomplete or duplicated results, missing smoke cases and nonzero process or automation exit status. The reference runner independently checks expected names and peer completion. For the review, dependencies were installed with scripts disabled in scratch and supplied via `--no-install --modules-root`. See [Relay](../../Demo/README.md) for a separate game pass.
