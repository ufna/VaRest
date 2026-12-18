# Native TCP and UDP

Use `VaRestSockets` for custom binary protocols over Unreal's `FSocket`. The plugin owns nonblocking sockets on one worker thread. Call the C++ API on the game thread. All callbacks run there too.

Add `"VaRestSockets"` to your game module's dependencies on Win64, Mac, Linux, Android or iOS. The module uses IPv4 endpoints and plaintext traffic. It provides no TLS, authentication, DNS lookup, NAT traversal or Unreal replication. Keep local services on loopback unless you intend to expose them. Browser builds use WebSocket or WebRTC instead.

## Try it in Relay

Build the [Relay desktop sample](https://github.com/ufna/VaRest/tree/develop/Demo). Open **Tools → VaRest Network Inspector**, enable capture and start Play.

1. Choose **17 Binary stream**. Relay binds an ephemeral TCP port, connects a client and echoes `56 41 00 FF`. Compare the listener, accepted peer and client. Each TCP write adds a four-byte length. Only the four payload bytes contribute to the Inspector counters.
2. Choose **18 Datagram**. Relay binds two UDP sockets and replies to the sender of the same four bytes. Look for two sockets with one incoming and one outgoing message each. No setup handshake runs.
3. Choose **19 Find a room**. **Try locally** joins a multicast group on loopback with TTL zero. For two computers on a trusted LAN, select **Listen on LAN** on one and **Advertise on LAN** on the other. The sender emits 20 six-byte datagrams to `239.255.42.62:38772` over ten seconds. The listener checks the magic bytes, protocol version, room number and seat counts. Treat advertisements as untrusted hints. Joining a game needs a separate authenticated connection.
4. Choose **20 Flight telemetry**. Launch the ship and follow 30 ordered speed and fuel samples at 10 Hz. Each three-byte message has a four-byte length prefix. The chart reflects received samples. Compare the receiver’s 90 payload bytes with the 210 bytes in the TCP stream.

The main actions stay on the local machine and close their sockets on completion or timeout. The [game code](https://github.com/ufna/VaRest/blob/develop/Demo/Plugins/RelayLab/Source/RelayLab/Private/RelaySockets.cpp) shows both ends. The separate Web demo cannot open native sockets.

## Connect a TCP client

Include `VaRestSockets.h`. Store a `VaRest::Sockets::FHandle` member named `Client` on your actor. Call this code from `BeginPlay` and `Client.Close()` from `EndPlay`. The peer must implement the same framing.

```cpp
namespace Net = VaRest::Sockets;
Net::FTcpOptions Options;
Options.Framing = Net::EFraming::Length32;
Options.MaxRetries = 2;
Options.Limits.MaxMessageBytes = 64 * 1024;

Client = Net::Connect(this, {FIPv4Address::InternalLoopback, 7778},
    [](Net::FHandle Socket, const Net::FNotice& Event)
    {
        if (Event.Kind == Net::EEvent::Ready && Event.Attempt == 1)
        {
            const uint8 Command[] = {0x56, 0x41, 0, 0xff};
            if (Socket.Send(Command) != Net::ESend::Queued) Socket.Close();
        }
        else if (Event.Kind == Net::EEvent::Message)
        {
            UE_LOG(LogTemp, Display, TEXT("Received %d bytes"), Event.Bytes.Num());
        }
        else if (Event.Kind == Net::EEvent::Closed || Event.Kind == Net::EEvent::Retrying)
        {
            UE_LOG(LogTemp, Display, TEXT("%s, abandoned %llu writes"),
                Net::Describe(Event.Error), Event.Dropped);
        }
    }, Options);
if (!Client.IsValid()) UE_LOG(LogTemp, Warning, TEXT("TCP client was not admitted"));
```

`Ready` fires on every successful attempt. Establish the application session again if required. The initial command above runs once. Retry only when your application can handle an uncertain delivery outcome.

| Framing | What the receiver gets |
| --- | --- |
| `Raw` (default) | A chunk of the TCP byte stream. One read may span multiple writes or part of one write. Empty sends are invalid. |
| `Length32` | One message per unsigned 32-bit big-endian payload length. The prefix excludes its own four bytes. Empty messages are valid. |
| `Delimited` | One message per delimiter. The default is LF. Set `Options.Delimiter = {'\r', '\n'};` for CRLF. Delimiters can contain 1–16 bytes. Sends that would introduce an early boundary are rejected. |

A prefix or delimiter may span reads. An oversized framed message, an incomplete frame at disconnect or exhausted receive queue ends the TCP attempt. The application sees the reason in `FNotice::Error`.

## Accept TCP connections

Use the same options on the server. Store `Server` as a second handle. Port zero requests an available local port, reported in `FNotice::Local` on `Ready`.

```cpp
namespace Net = VaRest::Sockets;
Net::FTcpOptions Options;
Options.Framing = Net::EFraming::Length32;
Options.MaxClients = 8;
Server = Net::Listen(this, {FIPv4Address::InternalLoopback, 7778},
    [](Net::FHandle Socket, const Net::FNotice& Event)
    {
        if (Event.Kind == Net::EEvent::Message &&
            Socket.Send(Event.Bytes) != Net::ESend::Queued)
        {
            Socket.Close();
        }
    }, Options);
```

Check the returned handle. The listener receives `Ready`. Each `Accepted` supplies the new peer handle. Subsequent `Message` and `Closed` events identify that peer by the same handle. Closing the listener also cancels all accepted peers. Refused clients count toward `Dropped` on the listener.

## Exchange UDP datagrams

Store `Datagram` as a handle. Each `Message` represents one datagram, including an empty one. The destination must have a nonzero port. Validate the sender and your application header before processing a packet.

```cpp
namespace Net = VaRest::Sockets;
Datagram = Net::BindUdp(this, {FIPv4Address::InternalLoopback, 0},
    [](Net::FHandle Socket, const Net::FNotice& Event)
    {
        const FIPv4Endpoint Service(FIPv4Address::InternalLoopback, 7779);
        if (Event.Kind == Net::EEvent::Ready)
        {
            const uint8 Ping[] = {1, 0, 2};
            if (Socket.SendTo(Service, Ping) != Net::ESend::Queued) Socket.Close();
        }
        else if (Event.Kind == Net::EEvent::Message && Event.Remote == Service)
        {
            UE_LOG(LogTemp, Display, TEXT("Reply size %d"), Event.Bytes.Num());
        }
    });
```

Check the returned handle and handle `Closed` for bind or transport errors. For LAN discovery, pass `FUdpOptions` as the fourth argument.

- Enable `bBroadcast` before sending to `FIPv4Address::LanBroadcast`. Select a suitable local interface. Broadcast is off by default.
- To receive multicast, set `MulticastGroup` to a group such as `FIPv4Address(239, 255, 40, 1)` and bind to `{FIPv4Address::Any, GroupPort}`. Set `MulticastInterface` to the local IPv4 address when the default route is unsuitable. `bReuseAddress` is opt-in. The default TTL is 1 and local multicast loopback is enabled.
- Send to the group with `SendTo({Group, GroupPort}, Bytes)`. Delivery depends on OS permissions, routing and interface capabilities. A local drop counter cannot detect packets lost elsewhere.

## Ownership and limits

- Handles are copyable identities. Discarding the last copy leaves the operation running. `Close()` invalidates every copy immediately, suppresses remaining callbacks and cancels pending writes. The worker releases the OS socket asynchronously. The same cancellation applies when the weak owner expires or its world is cleaned up.
- A valid handle means the open request was admitted. Wait for readiness before sending. Setup errors arrive via `Closed`. The terminal handle is already invalid. Callback data belongs to the event, so copy anything you retain.
- `Queued` means an owned byte copy entered a bounded queue. Check every send result. A full outbound queue returns `QueueFull`. UDP receive overflow or an oversized datagram raises a coalesced `Dropped` event with a count and the latest reason. TCP cannot drop arbitrary stream bytes and resume decoding.
- TCP defaults to 1 MiB per message, 4 MiB per direction, 256 messages and 32 clients per listener. UDP defaults to 65,507 bytes per datagram, 1 MiB per direction and 256 messages. Prefer small datagrams to avoid fragmentation. The hard limits are 16 MiB per queue, 4,096 messages and 128 live or retiring sockets across the module, including listeners and accepted peers. Outbound framing counts against the queue byte budget.
- TCP clients default to one 10-second attempt. `MaxRetries` allows up to 16 further attempts over the handle's lifetime. Connection failures and disconnects use exponential backoff from `RetryDelay` (default 250 ms) up to 30 seconds. Disconnect discards outstanding writes. Handle acknowledgements, deduplication and replay at the application level.
- Set `Limits.ScopeId` to your HTTP client's `GetScopeId()` to group activity in Inspector. Native records contain metadata only. Use `is:tcp`, `is:udp` or MCP protocol filters `TCP` and `UDP`. Local queue admission and receipt are the two measurement points.

For a minimal source package, use `python3 Tools/package_source.py /path/to/Plugins --sockets` from the repository. Add `--inspector` for the developer tools. The module needs no WebSocket SDK.
