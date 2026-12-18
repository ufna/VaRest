# GraphQL in an Unreal game

Add `VaRestGraphQL` to the game module's dependencies. Include `VaRestGraphQL.h` and `VaRestSocketHub.h`. The plugin provides the client, the service owns the schema, and game code owns the operation documents and result types. No schema generator or GraphQL SDK runs in your game.

Create one `FVaRestGraphQL` per service using an existing VaRest HTTP client. Keep it with your game subsystem. Call the API and cancel handles on the game thread. The examples below assume a valid `Api`, a UObject owner and a USTRUCT named `FPilot` with `DisplayName` and `Level` fields.

## Read the data that survived a field failure

```cpp
FVaRestGraphQL Graph(Api, TEXT("/graphql"));
auto Profile = Graph.Query<FPilot>(TEXT(
    "query Pilot($id: ID!) { pilot(id: $id) { displayName level } inventory }"))
    .Owner(this).Variable(TEXT("id"), PlayerId)
    .Field(TEXT("pilot")).CacheFor(15)
    .OnComplete([this](const TVaRestGraphQLResult<FPilot>& Reply)
    {
        if (Reply.Error.IsError()) { ReportFailure(Reply.Error); return; }
        if (Reply.Value) ShowPilot(*Reply.Value);
        if (Reply.Errors.Num()) ShowFieldErrors(Reply.Errors);
    }).Send();
```

- Send values through `Variable` or `Variables`. The latter accepts an object or a USTRUCT. `Extensions` takes an optional object. Set `Conversion` before converting a struct. Decode uses strict field types by default. Check required fields explicitly.
- Use `Operation(TEXT("Pilot"))` to select an operation from a multi-operation document. The builder checks the selected operation kind before applying retries or caching. Use `Query` for reads and `Mutation` for writes. The server validates the selection set and schema.
- `Field` selects a path relative to `data`. Omit it to decode the entire data object. Use `Query<int32>` for a score, `Query<TArray<FPilot>>` for a list of pilots, or `Query<>` for raw JSON. A failed list conversion returns the offending index. The list count and element storage are checked against configured limits. Struct conversion limits apply to each item separately. The original `Data`, `Errors` and `Extensions` are available independently of the projection. Errors include the server's paths, locations and extensions. `IsPartial()` indicates both an object and errors. A successful HTTP exchange alone cannot verify a GraphQL operation.
- HTTP POST advertises `application/graphql-response+json` and legacy `application/json`. Authentication, response limits and retry policy come from the HTTP client. A non-2xx GraphQL media response retains both HTTP error information and the GraphQL errors.

## Cache queries, deduplicate writes

`CacheFor(seconds)` opts into a per-client memory cache. It keys the request document, operation name, variables and extensions by encoded bytes and partitions them by the HTTP service's identity and headers. A different JSON key order can cause a cache miss. The cache keeps up to 128 complete replies, with 512 KiB per entry and 4 MiB total encoded data. Partial replies and responses with no-store, no-cache, Vary or Set-Cookie bypass storage. A mutation invalidates this client's cached queries. Call `ClearCache()` for writes made elsewhere or for subscription-driven invalidation.

```cpp
auto Award = Graph.Mutation(TEXT("mutation Award($n: Int!) { award(points: $n) }"))
    .Owner(this).Variable(TEXT("n"), 10)
    .IdempotencyKey(OrderId).Retry(FVaRestRetryPolicy::Exponential(2))
    .QueueWhenOffline()
    .OnQueued([this](const FString& QueueId) { SaveReceipt(QueueId); })
    .OnComplete([this](const TVaRestGraphQLResult<FVaRestJson>& Reply)
    {
        if (Reply.IsSuccess()) ConfirmReward(Reply.Data);
    }).Send();
```

By default a mutation makes a single attempt. Only provide a key when the server enforces deduplication for that operation. Persist one stable key per business action across application restarts. Configure and activate an account-specific HTTP offline queue before opting in. A queued write calls only `OnQueued` at admission. Match the durable receipt on `Api.OnQueuedResult()` even after restarting the game. Use `FVaRestGraphQLResponse::FromReplay(Receipt)` to check the GraphQL envelope on replay before granting anything. Do not treat a retained receipt as a final result. Never queue secrets in operation documents or variables.

## Follow a live score

```cpp
Graph.WithWebSocket(UVaRestSocketHub::Get(this), TEXT("wss://api.example.com/graphql"));
auto Scores = Graph.Subscribe<int32>(TEXT("subscription Score { score }"))
    .Owner(this).Field(TEXT("score")).Reconnect(3)
    .OnData([this](const TVaRestGraphQLResult<int32>& Event)
    {
        if (Event.Value) ShowScore(*Event.Value);
    })
    .OnComplete([this](const TVaRestGraphQLResult<int32>& End)
    {
        if (!End.IsSuccess()) ShowStreamFailure(End);
    }).Send();
```

- The default [graphql-transport-ws](https://github.com/enisdenjo/graphql-ws/blob/master/PROTOCOL.md) connection is shared across subscriptions on the client. The URL must match the HTTP service origin, mapping HTTPS to WSS. Supply a third argument to `WithWebSocket` for an authenticated `connection_init` object. The callback runs on every connection. Read current credentials there. Browsers cannot set arbitrary upgrade headers. `RequireAuth()` on a WebSocket subscription requires an init provider.
- Add `.ViaSse()` to use [GraphQL over SSE](https://github.com/enisdenjo/graphql-sse/blob/master/PROTOCOL.md) in distinct connections mode. Each subscription posts to the HTTP endpoint and receives `next` and `complete` events. It uses the client's HTTP authentication and occupies one HTTP slot while live.
- Call `Scores.Cancel()` when leaving the screen. A transient failure can re-subscribe up to the reconnect budget, three by default. A fresh subscription cannot reconstruct missed events. Use server event IDs or a fresh snapshot after a gap. `Deadline` limits the entire subscription including reconnects. A change of login ends existing operations. For cross-origin browser HTTP, allow POST, Content-Type and Idempotency-Key in your CORS policy. Include Authorization when using bearer auth.

## Inspector and AI

Open **Tools → VaRest Network Inspector → GraphQL**. Filter by operation name, kind, outcome or transport. Select an operation to see a document excerpt, variable and result types, error paths and the last eight subscription updates. Body capture controls the detail view. By default scalar contents and inline strings are hidden. **Project Settings → Plugins → VaRest Inspector → Show GraphQL values in editor** opts into local value previews after redaction. Avoid inline credentials. Use variables and register project-specific secret keys on the HTTP client. The list retains the last 128 operations, shared across scopes.

Ask your coding agent to call `varest_recent` with `protocol: GraphQL`, then `varest_diagnose` with an ID from that result. The brief includes counts and paths without the document, variables or response. Replay through MCP is disabled for GraphQL. Raw HTTP and WebSocket records have their own capture settings. Clear previously captured records when tightening the policy.

## Try it locally

Relay exercises a partial result, one reward with a lost confirmation and the same score stream on both transports. These deterministic fixtures run with the bundled Python service. The repository also includes a separate [GraphQL.js reference server](https://github.com/ufna/VaRest/tree/develop/Tools/testserver/graphql) for schema and transport interoperability tests.
