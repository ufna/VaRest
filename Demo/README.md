# Relay / VaRest 2 playable sample

Trace a request from your game to a local service. Pick any of twenty experiments, run the action and watch the result. The graph shows the active route, connection state and total operation time, including manual pauses. The moving pulses illustrate traffic at a readable speed. Actual checks come from VaRest callbacks or peer events.

**New in VaRest 2.2.** [Experiments 17–20](#experiments) let you compare TCP and UDP, discover a game on your LAN and watch an Unreal flight recorder plot incoming data. The desktop sample runs all twenty experiments on one machine.

[Experiments 13–16](#experiments) cover GraphQL. Load a partial profile, retry a reward without granting it twice and follow a score over SSE or WebSocket. The [desktop source download](https://github.com/ufna/VaRest/releases/tag/v2.2.0) includes the plugin and local service.

**Optional PsData lab.** [Prepare Relay with PsData 2.1](https://github.com/ufna/VaRest/tree/v2.2.0/Tools/psdata) to run experiment 01 with a reactive model. See its level event in the game and compare the old and new values in **Inspector → Models**.

## First launch

Relay is a source project for UE 5.9 desktop. Have a C++ toolchain and Python 3.9+ available. Choose the instructions that match your copy.

| Starting point | How to get the project ready |
| --- | --- |
| VaRest 2 repository | From the repository root, run `python3 Demo/relay.py prepare ../Relay` once. Choose a new output directory. The command copies the local plugin, game module and test server into that directory. |
| **VaRest2-Relay-source.zip** from a [2.x release](https://github.com/ufna/VaRest/releases) | Extract the archive and open the `Relay` directory. It already contains the plugin, game module and server. |

In the directory containing `Relay.uproject`, start the local test service and leave it running.

```sh
python3 relay.py serve
```

Open the prepared `Relay.uproject` with the matching editor, allow it to build the project plugins, then press **Play** with a single local player. The game uses the engine Entry map. Start with **Player profile** and find `GET /profile` in the Network Inspector. For the implementation, open `Plugins/RelayLab/Source/RelayLab/Private/RelayGameMode.cpp`. The archive contains no editor or prebuilt game modules.

When you have built the project once, stop the separate server with Ctrl+C. This optional launch mode starts and stops the server with the game. Pass your engine installation, the editor executable, or the macOS app bundle.

```sh
# Windows
py -3 relay.py play "C:/Program Files/Epic Games/UE_5.9"
# macOS
python3 relay.py play "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor.app"
# Linux
python3 relay.py play /path/to/UE_5.9
```

On Linux, this launcher passes `-norenderthread` for the graphical sample. It avoids a startup lock between UE 5.9’s Cascade module and render heartbeat. The game still uses Vulkan and VaRest’s networking workers. If the editor itself stalls during Cascade startup, launch it with the same flag for this project. The plugin does not change rendering settings.

## Experiments

| Check | Action and result | Why it matters |
| --- | --- | --- |
| 01 Player profile | Load the profile. GET /profile maps JSON to FRelayPilot. | Verify required fields after strict decoding. |
| 02 Input errors | Submit zero players. The server rejects the POST with 422. | The player can correct input. A retry would repeat the mistake. |
| 03 Retry policy | Check /status/:id. Each new operation gets 503 then 200. | Bound exponential retries with a five-second deadline. |
| 04 Response cache | Read the tick rate twice. The second answer must come from the cache. | A 60-second response can also survive a restart on disk. |
| 05 Cancellation | Start, then cancel within two seconds. | Cancel a low-priority request to release the service's single slot. |
| 06 Offline queue | Go offline, save, wait for the disk acknowledgement, then reconnect. | A persistent queue replays a safe PUT. A local commit and a server reply are distinct. |
| 07 Session refresh | Expire the local test login. Watch 401, token refresh and successful replay. | The client owns the session. The card never displays its tokens. |
| 08 File transfer | Save the profile to Saved/RelayProfile.json and upload it again. | Check that the local file and returned body agree. |
| 09 WebSocket | Drop the link. The service closes the first call with 1012. | Observe WebSocket reconnect, a text echo and a three-byte binary echo. |
| 10 Socket.IO | Emit join for lobby-02. | Wait up to four seconds for a Socket.IO acknowledgement tied to this event. |
| 11 WebRTC | Connect two peers and send four bytes. | Negotiate an ordered DataChannel, verify a binary echo including a zero byte and close both peers. |
| 12 Live orders | Receive three orders over one HTTP stream. | React to each Server-Sent Event as it arrives, before the final completion callback. |
| 13 Partial profile | Query pilot and inventory at once. | Keep the typed pilot when the inventory field fails. Inspect the error path. |
| 14 One reward | Lose a confirmation and repeat the same keyed mutation. | Check that two attempts award ten points once. |
| 15 Live score SSE | Subscribe to scores over HTTP. | Receive three events followed by a terminal event with no data line. |
| 16 Live score WS | Use the same subscription over a socket. | Compare the GraphQL handshake and ordered messages with SSE. |
| 17 Binary stream | Connect to a temporary TCP listener and echo `56 41 00 FF`. | A length prefix preserves one binary message across stream reads. |
| 18 Datagram | Echo the same bytes from a UDP socket and check the source. | One datagram preserves its boundary and carries the sender address. |
| 19 Find a room | Choose **Try locally** to discover a room and its free seats. | A short multicast announcement lets players find a game without entering its IP. |
| 20 Flight telemetry | Choose **Launch flight** and follow the speed chart for three seconds. | The receiver plots each of the 30 samples only after it arrives over TCP. |

Experiments 17–20 use native IPv4 sockets. Their main actions stay on loopback. Compare the **TCP** and **UDP** filters in Inspector. Open `Plugins/RelayLab/Source/RelayLab/Private/RelaySockets.cpp` to follow the client and server callbacks.

**Try two devices.** Open experiment 19 on two computers on the same trusted LAN. Choose **Listen on LAN** on one and **Advertise on LAN** on the other within a few seconds. Match the room number and free seats. The sender announces the room twice per second for ten seconds on `239.255.42.62:38772`. Discovery never joins a session. If the listener times out, check multicast support, firewall rules and Wi-Fi client isolation. **Try locally** needs no second device.

**Read the flight trace.** In experiment 20, open the receiving TCP connection in Inspector. Look for 30 messages and 90 payload bytes. Each sample carries the sequence number, speed in m/s and fuel percentage. Four length bytes per sample travel separately from that payload.

![UE 5.9 plotting received TCP telemetry during experiment 20](https://raw.githubusercontent.com/ufna/VaRest/v2.2.0/docs/release/relay-flight.jpg)

For experiments 13–16, open **Tools → VaRest Network Inspector → GraphQL** before starting. Select a row to see the operation, variable and data shapes, field errors and recent events. The local service recognizes only these demo operations. The separate GraphQL.js reference tests exercise a real schema.

Click **Network Inspector** in a desktop development session. Select **Retry policy** traffic and open **Timing** to compare attempts. Try the **Errors** filter, then **WebSocket → Frames**. Use **All** to return. Clear between experiments or pause capture before comparing two calls. Review any exported HAR before sharing. In experiment 11, select **WebRTC** and open either peer. **Connection** shows the peer role, ICE path and timing when available. **Messages** shows four bytes in each direction. The two local peers pass descriptions in memory, then use an actual WebRTC channel. A remote game would exchange descriptions using its own authenticated service.

## Reproduce the checks

After building, run an unattended pass through the same actions. The final game log line should include `RELAY COMPLETE 20/20`. A failure requests a nonzero exit. The headless pass skips the visual review.

```sh
python3 relay.py play /path/to/UE_5.9 --smoke
```

In an isolated test network, give WebRTC an active non-loopback interface for ICE. The TCP and UDP lessons use only loopback.

The service binds only to 127.0.0.1 on port 18772. Run one copy at a time. If the port is in use, close your existing Relay service before starting another. Use only the bundled fictional account. The Socket.IO endpoint implements just the handshake and event needed here. Full reference-peer checks run separately.

The lesson code lives in [RelayGameMode.cpp](Plugins/RelayLab/Source/RelayLab/Private/RelayGameMode.cpp). [RelayPanel.cpp](Plugins/RelayLab/Source/RelayLab/Private/RelayPanel.cpp) supplies the player interface. [relay.py](relay.py) contains the failure scenarios. Advanced transport settings, custom stages, real TLS, cross-platform builds and every possible protocol error are outside this guided sample.
