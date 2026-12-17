# Peer data and browser networking

Use these APIs for application messages. For Unreal actor replication and RPCs, see the optional [WebRTC and WebSocket NetDrivers](replication.md). They handle their own signaling. Standalone peers still need your signaling service. VaRest does not supply voice, video or a TURN service.

## Native DataChannel

The full plugin includes WebRTC. Depend on `VaRestWebRTC` and include `VaRestPeer.h`. The module uses the WebRTC library bundled with UE 5.9. Keep an `IVaRestPeer` per remote endpoint on the game thread. Check every return value. The complete loop is in [RelayGameMode.cpp](../../Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayGameMode.cpp), lesson 11 and PumpPeers.

1. Both endpoints call `IVaRestPeer::Create()`. New peers take a snapshot of **Project Settings → Plugins → VaRest WebRTC**. The optional STUN list accepts addresses such as `stun:stun.example.org:3478`. `Create(Servers)` replaces the project list with runtime `FVaRestIceServer` values, including short-lived TURN credentials. `Create({})` skips external ICE servers. Relay passes the game instance scope as the second argument with `Create({}, Hub->GetScopeId())`. Check for null on invalid settings or initialization failure.
2. One side calls `StartOffer()`. Both call `Poll(Event)` each frame. Signaling is non-trickle. The Offer and Answer events contain SDP after ICE gathering. Exchange them over an authenticated game service. The answering side calls `AcceptOffer`, the caller calls `AcceptAnswer`. Pass the description unchanged. Treat SDP as sensitive and keep it out of logs. Each peer supports one negotiation.
3. On Open, call `Send` with a nonempty binary packet up to the configured message limit (default and maximum 16 KiB). Both peers negotiate an ordered reliable channel named `varest` with ID 0. Check for backpressure (default 256 KiB buffered limit) before deciding whether to defer or discard. Incoming Message events own their bytes. Overrunning the event limit (default 128) closes the peer with an error. Set matching message limits on both ends. The browser adapter has its own bounds.
4. Treat Closed and Error as terminal. Bound the total handshake and message wait in game code. On timeout, scene exit or logout, close and release the peer before module shutdown.

Open **Tools → VaRest Network Inspector → WebRTC** to compare [DataChannel messages](../../site/channel.png) by peer. **Connection** shows the ICE route and RTT when available. The [capture guide](inspector.md) covers scope, payload limits and export.

## Wasm in UE 5.9

[Unreal Engine 5.9 web support](https://www.unrealengine.com/news/unreal-engine-5-9-is-now-available?lang=en) is experimental and needs a C++ source project. Use the same game modules and request builders on desktop and Wasm. Select the full source bundle with the browser adapter. UBT links the browser scripts into Wasm without a CDN. Keep cross-origin isolation enabled and permit the game service in both CSP and CORS.

```csharp
PrivateDependencyModuleNames.AddRange(new[] {
    "VaRestHttp", "VaRestJson", "VaRestWebSocket", "VaRestSocketIO", "VaRestWebRTC"
});
```

Use `FVaRestClient` for typed requests, `UVaRestSocketHub` for sockets, `FVaRestSio` for events and `IVaRestPeer` for DataChannels. HTTP stages own retry policy across platforms. The browser sends one Fetch per attempt, omits ambient credentials, rejects redirects and requires HTTPS except on loopback. Browser requests support in-memory bodies. Streamed files and direct SaveTo fail before dispatch. A browser WebSocket cannot set custom upgrade headers or control ping frames. The page adapter caps messages at 64 KiB, and WebRTC DataChannels use at most 16 KiB.

### Browser-only transports and low-level probes

Only depend on `VaRestBrowser` directly for WebTransport or low-level browser integration. The packaged WebRelay game uses the common API up to the WebTransport step.

Include `VaRestBrowser.h` under `#if defined(__EMSCRIPTEN__)`. Keep one `FVaRestBrowser` instance per operation. The bridge copies input on the browser main thread and can be called from the Unreal game thread on a worker. For the same retry flow as Relay, start once with a unique 32-digit hexadecimal suffix.

```cpp
// Request and Bytes are long-lived members of the game service.
FVaRestBrowser Request;
uint8_t Bytes[FVaRestBrowser::Capacity + 1];

// Start once. The result indicates admission. Check the events for the outcome.
bool Begin()
{
    return Request.Get("/status/0123456789abcdef0123456789abcdef",
        R"({"retries":1,"retryDelay":250,"timeout":5000})");
}

void TickNetwork()
{
    int32_t Size, Status;
    const auto Event = Request.Poll(Bytes, sizeof Bytes, Size, Status);
    if (Event == FVaRestBrowser::EEvent::Response)
    {
        // Decode Size bytes and check Status. A 4xx or 5xx is a response too.
    }
    else if (Event == FVaRestBrowser::EEvent::Error)
    {
        // Surface a terminal failure. Bytes contains a short diagnostic.
    }
}
```

Poll until `Closed` or `Error`. `None` means no event is available. `Cancel()` or destruction stops delivery, clears timers and aborts active Fetch work. Neither undoes a server write. Use `Snapshot(Buffer, Capacity)` before consuming a terminal event to read counters as UTF-8 JSON. Snapshots omit URLs, bodies, headers, signaling, and identifiers. The browser has its own cache, queue and diagnostics. The Slate inspector runs on desktop.

| Connect kind | Contract |
| --- | --- |
| `get`, `fetch` | `Get` accepts GET only. For other methods use `Connect("fetch", url, options)` with a string body and optional headers. Fetch omits cookies and refuses redirects. |
| `ws` | WSS or loopback WS. Wait for Open, then use Send for bytes or SendText for UTF-8. Receive Message or UTF-8 Text. |
| `sio` | Socket.IO client 4.8.4 with Engine.IO WebSocket transport. The URL selects the namespace. Options include `auth`, `path` and `ackMs`. After Open, send UTF-8 JSON such as `{"name":"join","args":["lobby-02"],"ack":true}`. Receive Ack or Text with name and args. Binary attachments use the reserved object `{"$bytes":"base64"}` in the envelope. Reconnect explicitly after closure. |
| `rtc` | Empty URL. Supply `iceServers` when needed. Use `Signal` with start, offer or answer. The negotiated ordered channel uses ID 0, with up to 16 KiB per send. |
| `datagram` | HTTPS [WebTransport](https://developer.mozilla.org/en-US/docs/Web/API/WebTransport). Observe maxDatagramSize. Delivery and ordering are best effort. |
| `stream` | One WebTransport bidirectional exchange at a time. FIN delimits the reply. |

Use `SendText` for Socket.IO envelopes. To correlate acknowledgements of parallel emits add an ASCII `id` to each event. Its Ack carries that identifier in `replyTo`. When the server requests an acknowledgement, the inbound Text event contains a numeric `replyTo`. Send `{"replyTo":1,"args":[true]}` with the received number exactly once before `ackMs` expires. At most 32 acknowledgements per direction can be outstanding.

### HTTP policy

The `timeout` in milliseconds covers the whole Fetch operation, including backoff. Zero selects the 15 second default. Set `retries` from 0 to 5. Network failures and 408, 429, 500, 502, 503 and 504 are eligible. Delays double from `retryDelay` and respect Retry-After. A write with retries requires `key`. The server must deduplicate that Idempotency-Key. Use HTTPS for credentials and writes. The local demo uses loopback HTTP.

`cacheMs` opts a headerless, same-origin GET without a query into a 32-entry memory cache. Only HTTP 200 responses marked public with max-age and no Vary are eligible. The shorter of the client and server budgets wins. A successful write clears entries. Use `FVaRestBrowser::ClearCache()` when switching accounts. Keep personal data out of this cache.

### Offline PUT across a page reload

The caller selects a non-secret stable scope per service and account. Use a unique operation key, never a token. Both values accept up to 96 ASCII letters, digits, underscores or hyphens. The example uses Relay's same-origin route. Use your own trusted fixed path in the game.

| Operation | Arguments to Connect | Result |
| --- | --- | --- |
| Save locally | `"enqueue", "/presence", R"({"scope":"a","key":"save-1","body":"{\"open\":true}"})"` | Queued after IndexedDB commits |
| Restore after signing in | `"pending", "/presence", R"({"scope":"a"})"` | Pending carries a JSON array of keys for this account and route |
| Deliver | `"deliver", "/presence", R"({"scope":"a","key":"save-1"})"` | Response. Only 2xx removes the matching entry |
| Forget | `"discard", "/presence", R"({"scope":"a","key":"save-1"})"` | Discarded |

Inject current headers at delivery only. The caller chooses when to drain the queue, serializes writes that must stay ordered, and checks that the account is still active. A crash or two tabs can cause duplicate delivery. The server must enforce idempotency across attempts. Browser storage is readable by other scripts on the origin and can be evicted. Store non-sensitive JSON only. Query strings, fragments, cross-origin queue destinations and persisted headers are refused.

The limits are 128 sessions, 128 pending events per session, 128 queued writes per origin and 64 KiB per payload. [Run the browser checks](../../Tools/browser/README.md) to exercise worker dispatch, heap growth, cancellation, reload and account isolation.
