# Unreal replication over WebSocket and WebRTC

Experimental on `develop` after preview.2. Both drivers carry Unreal packets. Actors, replicated properties, RPCs, connection challenges and reliable bunches use the game's Unreal networking code. Both ends need the same driver, project and compatible network versions. A regular UDP game server, a Socket.IO endpoint or a generic WebSocket echo server cannot join this session.

| Choose | Game traffic | Useful when |
| --- | --- | --- |
| `VaRestWebRTCNetDriver` | One Unreal packet per unordered binary DataChannel message, with zero SCTP retransmissions | Movement and other frequent state updates need to arrive without waiting for older packets |
| `VaRestWebSocketNetDriver` | One Unreal packet per binary WebSocket message, in order over TCP | A game can tolerate stalls during packet loss or requires a WebSocket proxy |

[Play Signal Chase in two WebGPU windows](https://varest.ufna.dev/play/duo/?engine=ue) to see both drivers in a live UE 5.9 match. The [browser sample](../../Tools/duo/README.md) supplies a room connection through the protected `CreateWire` and `CreateListener` hooks. An `IWire` preserves complete binary messages on the game thread. An `IListener` returns at most the requested number of new wires. Both use the same admission and replication code as the default transports.

## Start a session

Use the full source plugin from `develop` or include `--netdriver` when assembling a source bundle. Include `--browser` for Wasm. Enabling the plugin alone leaves your project's existing driver in place.

For a Development test, pass the **same** option to the server and each client.

```text
-NetDriverOverrides=/Script/VaRestNetDriver.VaRestWebRTCNetDriver
```

For WebSocket, substitute `VaRestWebSocketNetDriver`. Launch a desktop server with your map and `-port=7777`. From a local client use `open 127.0.0.1:7777`. To make a driver permanent, replace the existing `GameNetDriver` entry in `Config/DefaultEngine.ini`. This example removes the stock IP definition and preserves the beacon and replay drivers. Remove your own definition instead if you already use a custom driver.

```ini
[/Script/Engine.Engine]
-NetDriverDefinitions=(DefName="GameNetDriver",DriverClassName="/Script/OnlineSubsystemUtils.IpNetDriver",DriverClassNameFallback="/Script/OnlineSubsystemUtils.IpNetDriver")
+NetDriverDefinitions=(DefName="GameNetDriver",DriverClassName="/Script/VaRestNetDriver.VaRestWebRTCNetDriver",DriverClassNameFallback="/Script/VaRestNetDriver.VaRestWebRTCNetDriver")

[/Script/VaRestNetDriver.VaRestNetDriver]
MaxPeers=32
```

Use the same driver for the fallback class to prevent an accidental UDP session. A switch between transports requires a fresh connection. Do not send queued game packets to a new session. For an automated example, run [NetProbe](https://github.com/ufna/VaRest/tree/develop/Tools/replication).

## Connect from a browser or another device

The desktop listener binds **127.0.0.1 only**. Native clients and UE Wasm use `ws` for `localhost` and `127.0.0.1`, and `wss` for other hostnames and IPv4 addresses. IPv6 literals are unsupported. For a remote game at `game.example.org`, terminate TLS in a reverse proxy on that server, forward WebSocket upgrades unchanged to the listener, and use `open game.example.org:443`. Allow the endpoint in the page's `connect-src` policy.

| Driver | Path to forward | Connection lifetime |
| --- | --- | --- |
| WebRTC | `/varest/rtc` | Exchanges one offer and answer over WebSocket. The socket closes once the DataChannel opens. |
| WebSocket | `/varest/ws` | Remains open for the game session. |

With no configured origins the listener accepts local HTTP browser origins. Set the exact browser origins you want to allow, including scheme and any non-default port. Adding a list replaces the loopback browser defaults.

```ini
[/Script/VaRestNetDriver.VaRestNetDriver]
+AllowedOrigins=https://play.example.org
```

Native clients can omit Origin. Treat Origin as a browser check only. Authenticate and rate-limit upgrades at the proxy, preserve Origin, and validate player identity during Unreal login. The handshake uses synthetic per-link addresses. Never use these for identity, IP bans or trust decisions.

WebRTC needs a reachable ICE route in addition to the signaling proxy. Configure STUN in **Project Settings → Plugins → VaRest WebRTC**. For TURN, subclass `UVaRestWebRTCNetDriver` and override `CreateReplicationPeer()` on each side to call `IVaRestPeer::Create(Servers, 0, EVaRestPeerDelivery::UnreliableUnordered)` with short-lived credentials. Keep secrets out of configuration and URLs. The ordinary `IVaRestPeer::Create()` API remains reliable and ordered.

## Limits

- The transport accepts packets up to 1024 bytes. Keep the WebRTC message limit at least that large. WebSocket queues are bounded. Congestion can drop DataChannel packets. Unreal handles reliable retransmission.
- Pending connections count toward the peer limit. A connection has 30 seconds to complete transport setup and Unreal admission. A disconnect requires fresh travel. There is no automatic switch or session resumption.
- The example exercises UE 5.9 generic replication with Linux server and native or Wasm clients. Android and iOS are client targets. Test actual devices, network transitions, ICE traversal, TLS proxy policy and your replication configuration before deployment.
