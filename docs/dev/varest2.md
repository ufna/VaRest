# Native networking

See [WebRTC and browser transports](realtime.md) for optional peer data, WebTransport and the Wasm page contract.

## Ownership

Create `FVaRestClient` on the game thread. Reuse it for requests to one service. A copy shares its session, concurrency limiter and configuration. Store one client per service in a subsystem or a game-owned service object.

| Entry point | Lifetime and reachability |
| --- | --- |
| `UVaRestHub::Get(WorldContext)` | Game instance when available, otherwise the engine fallback. Check for null during startup and teardown. |
| `Hub->MakeClient(BaseUrl)` | Every call creates a client retained until Hub teardown. Each client starts with separate reachability. |
| `FVaRestClient::Make(BaseUrl)` | Standalone client with process scope 0 and shared default reachability. The caller manages its lifetime. |
| `Client.GetConnectivity()` | Observe or signal this service. A successful connection can call `ReportOnline()` on the game thread. |
| `Client.WithConnectivity(Group)` | Explicitly group services. The Hub's own group also drives its sockets and `OnConnectivityChanged`. |

Use `Owner()` to suppress delivery after the recipient dies. Keep cancellation handles for pending requests. `OnComplete` receives the response, optional typed value and error. The default completion thread is the game thread. See [HTTP thread details](http-thread-completion.md) for the opt-in worker path.

Use `Hub->MakeClient(BaseUrl, Error)` for a diagnostic on startup refusal. Invalid storage paths block disk operations. Memory and network calls can still run. Keep one client per origin. Configure a same-origin HEAD endpoint with `WithHealthUrl` if requests should recover without an explicit online signal.

## Retry and identity

A successful `QueueWhenOffline` admission calls only `OnQueued`. Observe the replay separately on `OnQueuedResult`. See the [game integration guide](using-varest.md) for identity restoration and the asynchronous pause result. Worker callbacks selected by `OnHttpThread` must be safe to run on a worker and release on either the worker or the game thread.

Mark protected requests with `RequireAuth()` to fail before transport if the service lacks an auth provider. `SetSession` and `SetBearerToken` return false on invalid input and do not install a provider. Set `bSameIdentity` only for verified token rotation. A changed login invalidates outstanding authenticated deliveries and retries.

The HTTP pipeline runs offline admission, cache, retry, authentication, limiter, per-attempt stages and transport. Reads can retry under a bounded policy. A 401 can trigger a single replay after credential refresh for GET, HEAD, OPTIONS, PUT, DELETE and explicitly idempotent operations. A plain POST returns its 401 to the caller. A proactive refresh before the first send is separate.

`NoRetry()` preserves the total deadline and disables both VaRest retries and replay after 401. Use `Deadline(5.f)` to override the total budget, or `Deadline(0.f)` to remove it. Use `Retry(FVaRestRetryPolicy::Disabled())` to allow eligible auth replay alone. Lower-level transport behavior can also affect the number of wire sends.

Use `Idempotent()` for writes only when the server enforces deduplication. VaRest preserves an explicit `Idempotency-Key` or creates one for a logical send. Reuse an application operation key across distinct sends if they represent the same business action. See [cache and offline replay](cache-offline.md) for persistence and account separation.

## Long-lived connections

For WebSocket link `VaRestWebSocket` and include `VaRestSocketHub.h`. Create a named socket with `UVaRestSocketHub::Get(WorldContext)->Make(Name, Url)` after checking the Hub. Keep the handle, register `OnReady` and `OnDisconnected`, then call `Connect()`. Use `Find(Name)` for a previously registered socket. `WithClient(Api)` binds session changes. Close it before discarding the owning service.

For Socket.IO link `VaRestSocketIO` and include `VaRestSioSocket.h`. Use `FVaRestSio::Make(WorldContext, Name, Url)`, bind namespace handlers, then connect. Both protocols have native callbacks. Translate those callbacks to game-specific events in the game if needed.

[First operation](first-look.md) / [Diagnostics](inspector.md) / [Validation](host-project.md)
