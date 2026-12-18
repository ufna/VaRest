# VaRest Network Inspector for AI-assisted debugging

In Unreal Editor, open **Tools → VaRest Network Inspector**, select an operation, then choose **AI**. Capture and comparison stay on your machine. VaRest has no model account or API key. Clicking **Copy for AI** puts the preview on the clipboard. Sharing it with an assistant is a separate action.

1. Select a successful request and click **Set baseline**. Select a failure. The preview includes both snapshots and a duration difference when both totals are known. Clear the baseline when done.
2. Check the operation, attempt sequence and policy flags. A zero status indicates no observed HTTP response. Timing values use milliseconds. A missing duration is unknown. A route like `/api/players/{id}/*` preserves only a small vocabulary of known segments and the shape of the developer-supplied template. Use **Initiator** locally for the original file.
3. For a complete HTTP history choose **Replay locally**. The inspector sends the recorded status sequence to a fresh `FVaRestFakeTransport` with synthetic empty JSON on a virtual clock. It never uses the original URL, game client, auth provider or write body. This confirms the transport sequence. A game-level regression test must independently apply the retry and authentication policy.
4. Review the report and use **Copy for AI**. For a failing retry, a useful prompt is below.

> Use this VaRest trace to write a minimal Unreal Automation regression test. Script the observed HTTP statuses in FVaRestFakeTransport. Use a virtual clock and isolated connectivity. Assert the dispatch count, the one terminal result and cancellation during backoff. Explain which inputs the report leaves unknown.

The JSON schema is `varest.inspector/1`. It includes at most 32 attempts per record. Partial, truncated and unfinished HTTP sequences cannot be replayed. Replay requires a build with development automation. WebSocket, Socket.IO and WebRTC reports use counters, state and timing only. There is no replay of messages or signaling.

Raw URLs, query strings, headers, payloads, user labels, arbitrary error text, file paths and SDP never enter this report. Source line numbers, timing, protocol and sizes can still reveal implementation details. Other export actions such as HAR and cURL have their own content and disclosure rules.

## Connect a local coding agent

1. Enable **Project Settings → Plugins → VaRest Inspector → AI → Enable local MCP**. Capture must also be on. Both controls can be turned off while the editor is running.
2. Open **Tools → VaRest Network Inspector**, select the AI view and click **Copy MCP config**. Add the copied entry to your agent's MCP settings. The agent starts the included Python 3.9+ process over stdio. No server setup or Python packages are needed.
3. Reproduce the problem in Play. Try asking “Inspect recent HTTP failures, identify retries following a token refresh and replay the final response as a 429 with a latency of 500 ms.”

| Tool | Scope |
|---|---|
| `varest_recent` | Newest 1–64 sanitized reports. Filter by HTTP, WebSocket, Socket.IO, WebRTC, TCP, UDP or GraphQL. |
| `varest_stats` | Last 64 matching operations, status counts, retries, frame pressure and p95 of available durations. |
| `varest_diagnose` | One record ID, observed attempts and troubleshooting suggestions. |
| `varest_replay` | Complete HTTP history on the editor's fake transport with an optional replacement final status and latency. It does not execute game code or send traffic. |
| `varest_bindings` | Captured model bindings, labels, classes, source and outcome, newest first. |
| `varest_schema` | Public root field names, types, strictness and change event flags. |
| `varest_model` | Last shared boolean and numeric fields for one binding. |
| `varest_diff` | Shared values before and after the last delivery. |

Set `protocol` to `GraphQL` on `varest_recent` or `varest_stats` to group by logical operation instead of reading individual transport records. Statistics include outcomes, GraphQL error count, events and reconnects. Pass an operation ID to `varest_diagnose` for field paths and checks about partial results, duplicate writes or missed events. The agent can see operation and field names. Keep player information in variables. The GraphQL report excludes documents, variable values, results and error messages. These IDs cannot be replayed.

The editor handles one local request at a time through the project's Saved/VaRest/MCP directory. Anyone with local write access to that directory can request these reports while enabled. Raw credentials, message contents, URLs and SDP are excluded. Grant access only in a trusted workspace. The agent can forward reports to its own model provider. A stale record ID, disabled capture or closed editor returns an error.

## Inspect binary protocols

Run `varest_recent` or `varest_stats` with `{"protocol":"TCP"}` or `{"protocol":"UDP"}`. Use a returned record ID with `varest_diagnose`. Native reports use `attemptCount`, `queuedBytes`, `receivedBytes` and local drop counts. A successful enqueue cannot prove delivery. TCP diagnostics explain stream boundaries and outstanding writes after reconnect. UDP diagnostics point to datagram and queue limits. The tools cannot send or replay native messages.

## Inspect PsData updates

The [optional adapter](https://github.com/ufna/VaRest/tree/develop/Integrations/VaRestPsData) exposes a **Models** view. Add `.Inspect(TEXT("Pilot"), {TEXT("level")}, ScopeId)` to the binding, enable capture and run the operation. Only use constant non-sensitive labels. The adapter excludes hidden fields and sensitive names, including project redaction keys. A schema may disclose the structure of your model. Body capture is required for values. Opt in only non-sensitive numbers and flags. No live object access or arbitrary expression evaluation is available through MCP.

Ask your agent to list `varest_bindings` and pass a returned string such as `{"binding":"23"}` to each model tool. Binding IDs and transport record IDs are separate. A model snapshot represents the last observed delivery. A rejected patch has an empty diff. A later delivery replaces the previous snapshot and diff. Scope clearing, target expiry or eviction invalidates the ID.

## Simulate network faults

The **Network** menu in the editor toolbar affects VaRest in this editor process until PIE ends or you select **Normal network**. Try a 400 ms pre-dispatch delay, a dropped third HTTP attempt, a 503 on each first HTTP attempt or the offline override. HTTP loss is deterministic at request level. The offline mode tells existing reachability scopes to pause, cuts active VaRest WebSocket connections and holds new connections until restoration. It leaves WebRTC and unrelated engine traffic alone. Synthetic outcomes do not replace observed reachability. Normal retries can still reach your service after a simulated failure. Use a test account.
