# VaRest 2 in a game project

## PsData integration

For projects using PsData 2.1, the [optional adapter](https://github.com/ufna/VaRest/tree/develop/Integrations/VaRestPsData) installs alongside VaRest and PsData. Give your agent the model declaration, a sample message, the fields the server owns and your ordering rules. Prefer `PatchInto` with an explicit allowlist for partial responses. Use `Into` for full snapshots. Select outgoing command fields explicitly. Keep local-only state outside a replaceable snapshot. [Relay examples](https://github.com/ufna/VaRest/tree/develop/Tools/psdata) include a replicated model and live service tests.

## Enable the plugin

Place the extracted VaRest folder under the project’s Plugins folder. In **Edit → Plugins** enable **VaRest**. Accept the build and restart when prompted. This source release requires the UE 5.9 C++ toolchain. A prepared plugin package needs no setup script.

Use **Edit → Project Settings → Plugins** to configure your installation. The full package has five pages.

| Settings page | Controls |
| --- | --- |
| VaRest HTTP | Concurrency, timeouts, JSON naming, cache and queue paths |
| VaRest WebSocket | Connect and close timeouts, reconnect, send limits, heartbeat |
| VaRest Socket.IO | Namespace transport path, authentication, acknowledgement timeout, recovery |
| VaRest WebRTC | STUN servers, message size, outgoing buffer budget and incoming event limit |
| VaRest Inspector | Capture in editor, headers, bodies, memory limits and frame filters |

Set defaults before creating clients. Your game chooses which operations use caching or offline delivery. Open **Tools → VaRest Network Inspector** in the editor to inspect captured traffic during Play.

## Mixed JSON field names

**VaRest HTTP → JSON → Default JSON Field Naming** sets the default for new Hub clients converting between JSON and a `USTRUCT`. For example, `UserId` is written as `userId` under Camel Case and `user_id` under Snake Case. Keys in hand-built JSON stay as supplied.

On input, an exact match wins, followed by a case-insensitive match, then a match ignoring case, underscores, hyphens and spaces. If both `userId` and `user_id` appear under Camel Case, `userId` wins regardless of order. When two keys match at the same level, the last wins. If your API treats them as separate values, read the exact keys from the JSON object.

Set `WithNaming(...)` per client or `Naming(...)` per request before `Body(...)`. For individual exceptions use explicit field names with `FVaRestJsonNames::Register` or per-client `WithJsonRules(...)`. A mixed response never changes the naming policy for future writes.

## For your coding agent

Read the project’s module rules. Add `VaRestHttp` and `VaRestJson` to the consuming module’s dependencies for native HTTP. Optional modules are listed in `VaRest.uplugin`. Use the source and build rules that match the target.

## Connect a service

Read the supplied service description or example traffic. Identify the method, path, auth, request body, success and failure shapes, and whether the server deduplicates writes. Write the operation in the game module. VaRest has no schema import step, Blueprint API or runtime dependency on a model.

Create one client per service on the game thread. Resolve `UVaRestHub::Get(WorldContext)` from `VaRestHub.h`, check it for null and call `Hub->MakeClient(BaseUrl)`. Check `Api.IsValid()` and retain the handle. Each call creates a client that lives until Hub teardown.

### A game-owned profile service

The following example assumes a game module named `MyGame`. Add these private dependencies to `MyGame.Build.cs` and place the header in the module's `Private` directory.

```csharp
PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "VaRestHttp", "VaRestJson" });
```

Use `ProfileService.h` for the game code below. Replace the example origin with the service URL. The expected JSON object contains `displayName`, `level` and `online`. An offline player is valid. A missing `online` field is a contract error.

```cpp
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "VaRestHub.h"
#include "VaRestJsonConvert.h"
#include "ProfileService.generated.h"

USTRUCT()
struct FPlayerProfile
{
    GENERATED_BODY()
    UPROPERTY() FString DisplayName;
    UPROPERTY() int32 Level = 0;
    UPROPERTY() bool bOnline = false;
};

UCLASS()
class UProfileService : public UGameInstanceSubsystem
{
    GENERATED_BODY()
    FVaRestClient Api;

public:
    FVaRestRequestHandle Fetch(TUniqueFunction<void(TOptional<FPlayerProfile>, FString)>&& Done)
    {
        if (!Api.IsValid())
        {
            auto* Hub = UVaRestHub::Get(this);
            FString Error;
            if (Hub) Api = Hub->MakeClient(TEXT("https://api.example.com"), Error);
            if (!Api.IsValid())
            {
                Done({}, Hub ? Error : FString(TEXT("Game instance unavailable")));
                return {};
            }
            Api.WithHealthUrl(TEXT("https://api.example.com/health")).WithMaxResponseBytes(65536);
        }
        return Api.Get(TEXT("/profile")).Owner(this)
            .Retry(FVaRestRetryPolicy::Exponential(2)).Deadline(5.f)
            .OnComplete([Done = MoveTemp(Done)](const TVaRestResult<FVaRestJson>& Reply) mutable
            {
                if (!Reply.IsSuccess()) { Done({}, Reply.Error.Message); return; }
                const auto& Body = Reply.GetValue();
                if (Reply.Response.Status != 200 || !Body.IsObject() ||
                    !Body.Get(TEXT("displayName")).IsString() ||
                    !Body.Get(TEXT("level")).IsNumber() || !Body.Get(TEXT("online")).IsBool())
                {
                    Done({}, TEXT("Invalid profile response"));
                    return;
                }
                FVaRestJsonConvertOptions Options;
                Options.bStrict = true;
                auto Parsed = FVaRestJsonConvert::FromJson<FPlayerProfile>(Body, Options);
                if (!Parsed.HasValue()) { Done({}, TEXT("Invalid profile fields")); return; }
                Done(TOptional<FPlayerProfile>(Parsed.GetValue()), FString());
            }).Send();
    }
};
```

Acquire the subsystem from your game instance. Call `Fetch` on the game thread, supply a completion function and retain the handle to cancel. A setup failure above is synchronous. Owner destruction suppresses delivery. Use weak references for shorter lived HUD objects. If missing values have meaningful defaults, `Get<FPlayerProfile>(...).StrictDecode()` also works. Strict conversion checks present fields only.

### Service boundaries

- `WithBearer(Token)` installs bearer authentication. `SetBearerToken` and `SetSession` update session data only. Check their boolean return values. Use `RequireAuth()` on private calls. Both this shorthand and `AuthMode(Required)` reject missing providers. Use TLS for credentials outside exact loopback hosts.
- A builder keeps the same JSON field rules and strictness for request and response. Use `NoRetry().Deadline(5.f)` for a single VaRest attempt with a five-second total budget. `Deadline(0.f)` explicitly removes the budget.
- Pass `bSameIdentity=true` only for a token rotation you know belongs to the existing account. A replacement login invalidates outstanding authenticated results. An already dispatched write can still reach the service. Keep server-side idempotency keys.
- Use a separate client for a CDN or another scheme, host or port. `NoAuth()` suppresses session credentials. Custom headers still belong to that request.
- `WithMaxResponseBytes` caps buffered responses including void and errors at 64 MiB by default. JSON also respects `WithMaxJsonBytes`. Zero disables the respective cap. Use `SaveTo` for streaming downloads.
- Default callbacks run on the game thread. `OnHttpThread()` invokes on a worker. Make captures safe to release on either thread and never dereference a UObject from a worker.

## GraphQL

Add `VaRestGraphQL` to your game module and include `VaRestGraphQL.h`. Bind an existing HTTP client to the service with `FVaRestGraphQL Graph(Api, TEXT("/graphql"))`. Use `Query<T>` for a read, `Mutation<T>` for a write and `Subscribe<T>` for live updates over WebSocket or SSE.

A GraphQL response can include both data and errors. Check `Reply.Value` and `Reply.Errors` even on HTTP 200. Only enable retries or offline replay for writes when your server deduplicates them by key. See the [GraphQL guide](https://github.com/ufna/VaRest/blob/develop/docs/dev/graphql.md) for typed examples and the four desktop Relay lessons. The full source bundle includes the guide as `GraphQL.md`.

## Stream an HTTP response

Use `Get<void>` or `Post<void>` when the game needs data while the response is still open. Keep the returned handle and cancel it when the screen closes.

The [Live orders example](https://github.com/ufna/VaRest/blob/develop/Demo/Plugins/RelayLab/Source/RelayLab/Private/RelayGameMode.cpp) runs against the local Relay server. The first message updates the HUD while the next two are still on the way.

```cpp
auto Feed = Api.Get<void>(TEXT("/mission")).Owner(this)
    .OnSseEvent([this](const FVaRestServerEvent& Event)
    {
        if (Event.Type == TEXT("mission")) Status = Event.Data;
    })
    .OnError([this](const FVaRestError& Error) { Failure(Error); })
    .Send();
```

`OnSseEvent` sets `Accept: text/event-stream` and checks the response media type. It handles UTF-8 across reads, comments, multiple data lines and inherited IDs. A blank line completes the event. An unfinished event at EOF is discarded. The default type is `message`. The application decides how to parse `Data`, including any JSON or service-specific end markers. For an authenticated POST, put the request JSON in `Body` and use the same event callback.

For arbitrary bytes, use `OnChunk` and feed the view to your own incremental decoder. Copy any bytes you need after the callback returns. One callback can contain part of a character, several server writes or both.

```cpp
auto Audio = Api.Get<void>(TEXT("/audio")).Owner(this)
    .OnChunk([this](TConstArrayView<uint8> Bytes) { Decoder.Push(Bytes); })
    .OnComplete([this](const TVaRestResult<void>& Result)
    {
        if (Result.Error.IsError()) Failure(Result.Error);
        else Decoder.Finish();
    })
    .Send();
```

### Stream lifetime and limits

- One request has one consumer. Successful data callbacks run on the game thread before terminal delivery. HTTP errors follow the usual error path. No full response body is kept on success. A later connection failure can still follow earlier data.
- Streaming bypasses the response cache, automatic retries and replays after a 401. Reconnect explicitly if appropriate. For a resumable feed, save the ID of the last processed event and send it as `Last-Event-ID` on a new request. Server retry hints do not trigger a connection. Avoid automatically repeating a POST.
- The usual timeouts and operation deadline still apply. For longer sessions set the time budget explicitly and arrange for heartbeats inside the idle timeout. Cancellation, owner destruction and changes of login stop further data callbacks.
- The reader bounds the pending queue to 1 MiB of raw bytes or roughly 1 MiB of decoded event text and 1,024 queued events. Individual SSE records have a 256 KiB input limit. Slow consumers can receive `StreamBackpressure`, oversized events `StreamEventTooLarge`, and invalid SSE media types `StreamContentType`. These are decode failures. The browser hands up to 64 KiB to Wasm at a time.
- Combining a stream with `SaveTo`, `KeepBody`, an explicit response envelope, offline queuing, worker delivery or an explicit retry policy with retries enabled is a configuration error. Use `SaveTo` for direct file downloads.

## Decide what persists

The core includes `WithCache(FVaRestCachePolicy::Memory())` and `MemoryAndDisk()`. Choose the policy per service. Use `NoCache()` for a sensitive read. Authenticated cache entries and queue replay require a stable account identity.

For a Hub client, first restore the matching account as described below if this queue has been used before. Obtain a queue name with `Hub->MakeQueueName(Service, Environment, AccountId, Name, Error)`. Check success, install credentials, subscribe to `Api.OnQueuedResult()`, and call `Api.WithOfflineQueue(Name)`. Activate with `Api.ActivateOfflineQueue(Error)`. False means refusal. True with a busy error means registration is pending. Recheck before sending. Pause with `Api.PauseOfflineQueue(Error)` before logout.

Opt in on eligible requests with `QueueWhenOffline()`. Handle both `OnComplete` and `OnQueued`. Successful local admission calls only `OnQueued(QueueId)`. End the waiting state there and match the later `OnQueuedResult` by QueueId. Replay may occur more than once across a crash. Use `Idempotent()` on a POST only when the server enforces deduplication. Retain the same application key across separate sends of one business operation. A plain POST that gets a 401 is not replayed by VaRest. To bound a single attempt use `Retry(FVaRestRetryPolicy::Disabled().WithDeadline(5.f))`.

### Restore an authenticated queue

1. On first login configure the provider and complete session. Save the unmodified `Api.ExportSession()` and `Api.GetSession().IdentityId` for that account in trusted platform storage. The export contains plaintext tokens. Keep the saved snapshot current when credentials change.
2. On restart create the client with the same service, storage profile and provider. For example, use `Api.WithAuth(FVaRestAuth::Bearer())` from `VaRestAuth.h` for a plain bearer session. Import the trusted export with `Api.ImportSession(SavedSession)` before activating the queue.
3. Check import success, the signed-in account, the restored identity ID and any tenant headers. Leave replay paused if any check fails. Calling `WithBearer(Token)` on a fresh client can create a new identity even with the same token. A mismatch pauses the FIFO and reports `bRetained` on the result. Restore the matching session to resume the same queue ID. Do not resubmit it.
4. Subscribe to results and activate only the matching queue. Before switching accounts stop submitting work, pause replay, cancel owned handles and clear the previous session. Reject callbacks belonging to an earlier login. Use a separate client for downloads from a different origin.

### Observe logout

Stop new submissions. Keep `FVaRestQueuePause Pause` alive and call `Api.PauseOfflineQueue(Error, &Pause)` before clearing credentials. A false result means admission failed. On success, check `Pause.GetResult()` on subsequent ticks while it returns `EVaRestQueuePause::Pending`. Never block the game thread. `Flushed` confirms local persistence only. `NoActiveQueue` means there was no active queue on that call. Preserve the first handle. `Failed`, `NotAdmitted` and `ShutdownDiscarded` leave persistence unconfirmed. Keep the saved identity and reconcile before retrying. Do not chain an independent `FlushQueue` callback with pause or teardown as they can suppress it.

### Recover connectivity

When the service supports HEAD, configure `Api.WithHealthUrl(AbsoluteHealthUrl)` with a URL on the same origin. Without a health URL or an eligible queued operation, periodic recovery has no target. Verify recovery with the service stopped and restarted.

## Long-lived connections

With `VaRestWebSocket`, obtain `UVaRestSocketHub::Get(this)` on the game thread and check it. Call `Make(Name, Url)` once and check `IsValid()`. Install callbacks before `Connect()`. A repeated name with a different endpoint is refused. `Close()` disconnects. Use `Release(Name)` on the Hub to retire the named handle before replacing it. `WithClient(Api)` confines credentials to the corresponding HTTP origin, mapping HTTPS to WSS and HTTP to WS. Handshake hooks cannot change the origin.

With `VaRestSocketIO`, use `FVaRestSio::Make` on that Hub. Socket-level `WithSessionAuth(false)` disables client session use for the upgrade and all namespaces. A namespace opt-out covers only its own CONNECT payload. Remove explicitly supplied game credentials separately.

In the editor, search retained messages before exporting. Use **Selected connection / shown messages only** to omit other message payloads. The file still includes connection metadata and events. Inspect it before sharing.

## Native byte streams and datagrams

For a custom IPv4 protocol add `VaRestSockets` and include `VaRestSockets.h`. Start `VaRest::Sockets::Connect`, `Listen` or `BindUdp` with a weak owner and a callback. Check the returned handle, wait for `Ready` and check each send result. Use `Close()` for cancellation. See the [TCP and UDP examples](https://github.com/ufna/VaRest/blob/develop/docs/dev/sockets.md). This module is native only and provides plaintext sockets.

## Optional peer and browser modules

For named WebSocket connections, `Close()` keeps the registry entry. Remove subscriptions and call `Release(Name)` on the socket Hub when retiring a name or changing its destination.

For native peer messages use `VaRestWebRTC` and `VaRestPeer.h`. Call `IVaRestPeer::Create()` to use project STUN settings or `Create(Servers)` for session-specific ICE servers and short-lived TURN credentials. Pass the Hub scope in `Create(Servers, Hub->GetScopeId())` to group peers with other traffic from the same game instance in the Inspector. An explicit empty list skips server discovery. Never put secrets in project settings. Create a peer on each end, forward the gathered Offer and Answer through your authenticated signaling service and poll on the game thread. Wait for Open, check Send and handle Error, Closed and deadlines. The negotiated ordered channel uses ID 0, label varest and binary messages up to 16 KiB. Close on teardown.

On Wasm, depend on `VaRestBrowser` and include `VaRestBrowser.h`. The module embeds the adapter and Socket.IO client at link time. Call `Get("/profile")` or `Connect` once per operation, poll on the game thread with a buffer of Capacity + 1 bytes, and cancel at teardown. Use `Web.md` in the packaged plugin for the full Web contract. Keep native transport dependencies out of the Wasm build.

## Debug with an agent

Open **Tools → VaRest Network Inspector**, select an operation and open **AI**. Compare a working operation with a failure via **Set baseline**. Review the JSON, then **Copy for AI**. Ask the agent to reproduce the recorded statuses using the fake transport, verify the number of attempts and the terminal callback, and test cancellation. Share only the necessary game code. Keep full captures, authentication, logs and endpoint URLs local.

## Verify the change

Exercise a local success and an invalid payload. Check the HTTP status, decoded fields and actual request count. For offline writes check admission and replay independently. Report the game files changed and the exact checks run. Keep secrets out of source, logs and fixtures.

Public APIs live in `Source/VaRestHttp/Public/VaRestClient.h`, `Source/VaRestHttp/Public/VaRestHub.h` and `Source/VaRestJson/Public/VaRestJsonConvert.h`. Optional live connections use `VaRestSocketHub.h` and `VaRestSioSocket.h` when their modules are present.
