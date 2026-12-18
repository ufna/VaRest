# VaRest Network Inspector

[AI preview, baseline comparison and offline HTTP replay](ai-inspector.md) are available from the selected operation. Select **AI** to review exactly what **Copy for AI** will copy.


Inspector captures VaRest HTTP requests, GraphQL operations, WebSocket connections, Socket.IO activity, native WebRTC DataChannels and native TCP and UDP sockets. `VaRestInspector` supplies runtime capture. `VaRestInspectorUI` provides the desktop panel. See the [interactive sample](../../Demo/README.md), [screenshots and review](../release/inspector-review.ru.md) and [validation limits](../release/validation.md).

![Captured traffic in Relay](../../site/inspector.png)

## Open and capture

Open **Tools → VaRest Network Inspector** or run `VaRest.Inspector.Open`. Desktop Development games open their own window. Null rendering, unattended execution and unavailable Slate do not create a live panel.

**Record/Pause** changes capture, not network operations. **Clear** clears records/statistics and may reattach live work as partial records. **Preserve log** keeps closed PIE scopes across the next PIE session. The selector distinguishes game/editor scopes from process scope 0; unknown context stays unknown.

Project Settings → Plugins → VaRest Inspector controls capture, headers/bodies and limits. Packaged capture defaults off; `-VaRestInspector` enables the development capture route. Shipping compiles capture/export out: the compiled-in query returns false, capture toggle does nothing and export fails. UI is excluded from Shipping/Test.

| Default | Editor | Packaged development |
| --- | --- | --- |
| Store budget | 64 MiB | 8 MiB |
| Records | 10000 | 2000 |
| HTTP excerpt | 65536 bytes | 16384 bytes |
| Text frame excerpt | 4096 bytes | 1024 bytes |
| Frames per socket | 5000 | 1000 |
| Binary excerpt | disabled | disabled |

The editor queues up to 65,536 trace events or 16 MiB, whichever fills first. The service processes up to 256 events per normal tick. One operation can generate multiple events. Filters change the view and do not slow capture. If the inspector falls behind, disable body capture or narrow what the application traces.

* **Dropped events** means the capture missed information. The overflow marker and counter describe the inspector. They cannot establish whether a packet was lost on the network.
* **Evicted** counts history that was recorded and later removed to make room. Totals can outlive individual frames.
* **Omitted by view limits** means Slate reached its own budget. A connection view admits up to 5,000 frames within 8 MiB even when the configured history is larger.

The budget covers the store. Pending events, views, snapshots and exports take additional memory. See the [load measurements](../release/validation.md#inspector-under-load).

`MaxBinaryExcerptBytes` defaults to 0: binary bodies and frames have descriptions without captured content. A positive value opts into a capped binary prefix; HTTP uses this cap independently of the text body cap, while frames also obey the frame cap. Known secret values are removed before capture. Binary field names cannot be interpreted as redaction keys, so unknown secrets may remain in opted-in content.

## Find a request

Select **GraphQL** for the [operation list](graphql.md). It groups subscriptions by operation ID even when several share one socket. Search by name, operation kind, transport or outcome. The 128 most recently updated operations each retain up to eight events. The details show a masked document excerpt, shapes, error paths and the last result when body capture is enabled. Value previews are opt-in and editor-only. Ordinary HTTP and socket captures have their own detail policies.

Kind buttons select HTTP, WebSocket, Socket.IO, WebRTC, TCP, UDP, errors or markers. The shared filter supports AND, quoted terms and `-` negation:

```text
status:4xx method:POST -is:cached
scope:"Client 1" slower-than:500ms
is:socket larger-than:10k
is:webrtc
is:tcp is:retried
is:udp
```

Other terms include `id:`, `client:`, `endpoint:`, `initiator:`, `tag:` and `is:running/queued/retried/auth/sio`. Header sorting uses numeric counters/time. Columns can be hidden, resized and reordered through Columns. Live tail resumes arrival order and stops on upward scrolling or another sort.

Editor preferences use per-project user configuration under `[VaRest.Inspector.UI]`. Desktop games use defaults without writing editor preferences.

## HTTP details

Overview shows outcome, identity, initiator, context, timing and policy metadata. Request shows captured URL/query and the selected physical attempt's redacted headers; **As built** selects the earlier builder headers. Response separates delivered result from the selected network attempt. Missing delivered preview stays unavailable; a 304 or cache path does not borrow another body.

Timing shows captured phases/gaps; unknown timings stay unknown. Auth and queue replay links open related requests. Temporary reveal can show a linked request outside filters; changing filter/scope/kind ends it. Missing, cross-process and evicted targets have labels.

Body provides Raw, Pretty JSON, Hex and a lazy JSON tree. Pretty uses native colored text runs up to 64 KiB, with plain text beyond that, without interpreting captured text as markup. Copy tree paths/values or excerpts; truncated JSON cannot become a complete tree. **Save excerpt** writes captured bytes only. Native requests carry the C++ source location for diagnostics.

Hex and binary **Save excerpt** require an actually captured binary prefix. A description never becomes file content or a hex dump of its label. HAR keeps opted-in binary in explicit Base64 fields; it does not decode those bytes as text.

## Connections and frames

Use **TCP** or **UDP** for [native sockets](sockets.md). The connection view shows role, framing, open time, retry history and drops. **Messages** counts inbound payloads and accepted outbound writes. The **Framing** column identifies the TCP framing or UDP datagram. The **Body** tab and **Inspect body** action are hidden for metadata-only native traffic. TCP raw reads may combine or split writes. Native captures always omit addresses and payload bytes, including when binary excerpts are enabled. HAR uses resource types `tcp` and `udp`, status zero and `_socketMessages` with sizes.

Compare [the six-byte UDP room announcement](../../site/udp.jpg) with [30 TCP flight samples](../../site/tcp.jpg) in Relay lessons 19 and 20.

Use the **WebSocket** filter for WebSockets and **Socket.IO** for Socket.IO sessions. Choose **WebRTC** or search for `is:webrtc` to see native VaRest peers. **All** shows every transport. Relay experiment 11 creates two rows in the same game instance.

**WebRTC → Connection** shows the peer role, time from starting negotiation to polling Open, signaling milestones, selected ICE path and round-trip time when reported, plus rejected sends and the close reason. While recording, VaRest requests connection stats at most once per second as the game polls. Short connections can finish before a sample arrives. Late capture starts with a partial snapshot.

**WebRTC → Messages** shows binary DataChannel messages at successful send and receive delivery. Byte counts exclude transport overhead. Binary excerpts use the same opt-in and limits as WebSocket frames. Trace metadata excludes SDP, ICE addresses and discovery credentials. HAR uses a synthetic `webrtc://peer/` URL, `_resourceType: webrtc` and `_dataChannelMessages`. Browser adapter traffic stays in browser developer tools.

For WebSocket and Socket.IO, **Connection** shows attempts, upgrade headers, protocols, close/failure/reconnect, flow/backpressure and current Socket.IO namespace state. Namespace public id/recovery/reason is a census separate from bounded recent notes.

For these protocols, **Frames** shows direction, kind, channel/namespace, route, message id, protocol, byte count, lane and attachment sizes. Synthetic rows mark attempts, open/close, drops and request completion. Select a frame for its body or follow a retained request/reply or event/ack peer.

```text
dir:in kind:text route:orders ns:/game
-is:control id:42
is:autopong
```

Frame filtering also supports quoted/free text and negation. Engine.IO traffic is hidden by default; toggle it and other controls explicitly. **Follow** stops on upward scrolling. Pending, skipped, stopped, timed-out and evicted excerpt states stay distinct.

## Statistics

Stats follows scope independently of list text filters. The sortable table combines HTTP scope/client/endpoint groups and scope/socket groups. **Copy table (TSV)** preserves displayed order, sanitizes cell separators and marks truncation.

HTTP groups expose outcomes, attempts, retries, auth, cache, wire bytes and log-bucket percentile intervals. Socket groups expose attempts/reconnects, opens/closes/failures, frames/bytes, drops and average observed RTT. Counters survive row/frame eviction. Socket identities are bounded to 256 groups, or fewer in a reduced store, plus unattributed overflow. Recent duplicate windows are bounded. Partial capture excludes unseen history; overflow is excluded from a selected scope.

## Reading high-volume captures

Follow tracks the newest matching rows. Scrolling up or selecting a message stops follow. Filters search retained history before the 5,000 message and 8 MiB view budgets apply. Lifecycle events are counted separately. Time is relative to connection start. A binary descriptor carries a byte count even when content recording was disabled.

Socket size filters and sorting include both bytes sent and received. HTTP uses response bytes. A warning about skipped Inspector events describes incomplete capture. It cannot establish whether the network lost any packets.

## Export and copy

**Export HAR** lists the scope explicitly. All scopes, visible records and selected records include all saved messages on the matching connections. **Selected connection / shown messages only** applies the message filter, hidden control and Engine.IO rules, and the current view limit. It includes connection metadata, events and only the message IDs shown at the time of selection. An empty subset exports no messages. Confirm the scope, then inspect headers and excerpts before sharing. An owned native copy is made on the game thread and written by a worker; completion offers **Show in folder**. Admission can fail under snapshot/copy budgets. At most two exports run concurrently; default logical DTO limit is 32 MiB and output limit is 64 MiB.

HAR has one entry per HTTP/network attempt, synthetic no-dispatch entries, and Chrome WebSocket entries per retained connection attempt. Orphan frames keep their attempt identity. `_varest` carries partial/timing/availability, close fields, frame descriptors and namespace state. Binary messages have empty data by default; captured opt-in bytes use annotated base64. Missing UTC is marked; status phrases are synthesized. Chrome import still needs manual qualification.

**Copy as cURL** generates Bash text for a captured HTTP attempt without executing it. Comments describe unavailable/truncated bodies and earlier request excerpts. Socket copy offers URL, socket id and selected frame excerpt.

Core applies redaction at capture; export/clipboard use that view. Review captures before sharing. Binary capture requires explicit opt-in.

## Console

```text
VaRest.Inspector.Capture 0|1
VaRest.Inspector.Clear [-all]
VaRest.Inspector.List [count] [filter] [-all]
VaRest.Inspector.Show <id|http:id|socket:id> [-all]
VaRest.Inspector.Stats [-all]
VaRest.Inspector.Export [path] [-all]
```

World console commands refuse a missing game context and otherwise use the current scope unless `-all` is supplied. Bare Show ids can match both identity namespaces; prefixes disambiguate. Show bounds frame output; HAR includes all retained frames within export limits. Default exports go to `Saved/VaRest/Inspector/`.
