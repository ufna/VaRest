# VaRest Network Inspector for AI-assisted debugging

In Unreal Editor, open **Tools → VaRest Network Inspector**, select an operation, then choose **AI**. Capture and comparison stay on your machine. VaRest has no model account or API key. Clicking **Copy for AI** puts the preview on the clipboard. Sharing it with an assistant is a separate action.

1. Select a successful request and click **Set baseline**. Select a failure. The preview includes both snapshots and a duration difference when both totals are known. Clear the baseline when done.
2. Check the operation, attempt sequence and policy flags. A zero status indicates no observed HTTP response. Timing values use milliseconds. A missing duration is unknown. A route like `/api/players/{id}/*` preserves only a small vocabulary of known segments and the shape of the developer-supplied template. Use **Initiator** locally for the original file.
3. For a complete HTTP history choose **Replay locally**. The inspector sends the recorded status sequence to a fresh `FVaRestFakeTransport` with synthetic empty JSON on a virtual clock. It never uses the original URL, game client, auth provider or write body. This confirms the transport sequence. A game-level regression test must independently apply the retry and authentication policy.
4. Review the report and use **Copy for AI**. For a failing retry, a useful prompt is below.

> Use this VaRest trace to write a minimal Unreal Automation regression test. Script the observed HTTP statuses in FVaRestFakeTransport. Use a virtual clock and isolated connectivity. Assert the dispatch count, the one terminal result and cancellation during backoff. Explain which inputs the report leaves unknown.

The JSON schema is `varest.inspector/1`. It includes at most 32 attempts per record. Partial, truncated and unfinished HTTP sequences cannot be replayed. Replay requires a build with development automation. WebSocket, Socket.IO and WebRTC reports use counters, state and timing only. There is no replay of messages or signaling.

Raw URLs, query strings, headers, payloads, user labels, arbitrary error text, file paths and SDP never enter this report. Source line numbers, timing, protocol and sizes can still reveal implementation details. Other export actions such as HAR and cURL have their own content and disclosure rules.
