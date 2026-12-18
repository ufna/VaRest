# VaRest for PsData

Give a request an existing [PsData](https://github.com/PushkinStudio/PsData) model. VaRest handles the connection, authentication, retries and decoding. PsData keeps the live object, collections, links and change events. The adapter works on the game thread and adds no polling or background synchronization.

**VaRest 2.2** / PsData 2.1 / Unreal Engine 5.9 C++

## Enable the adapter

1. Place `VaRest`, `PsData` and `VaRestPsData` as siblings under the project's `Plugins` directory. Unreal stops searching when it finds a plugin descriptor. Extract **VaRest2-PsData-source.zip** from [GitHub Releases](https://github.com/ufna/VaRest/releases/tag/v2.2.0) or copy this directory out of the VaRest checkout. The adapter archive contains only this plugin. Obtain PsData separately.
2. Enable **VaRest for PsData** in Unreal Editor and rebuild the project. Its descriptor enables both dependencies. A minimal VaRest build needs JSON, HTTP, GraphQL, WebSocket, NativeOwner and Inspector. The full source package includes them.
3. Add `"VaRestPsData", "PsData", "VaRestHttp", "VaRestJson", "VaRestGraphQL"` to your C++ module dependencies. Include `PsDataAPI.h` before your model's generated header and `VaRestPsData.h` in the calling source file.

A checkout can stage the matching modules with `python3 -IB Tools/package_source.py /path/to/Game/Plugins --psdata`. Add `--webrtc`, `--socketio` or `--netdriver` when needed. This command never downloads or overwrites PsData.

## Load a player

```cpp
// PlayerProfile.h
#pragma once
#include "PsDataAPI.h"
#include "PlayerProfile.generated.h"

UCLASS()
class UPlayerProfile : public UPsData
{
    GENERATED_BODY()
public:
    DMETA(Event, Alias = "level")
    DPROP(int32, Level);

    DMETA(Alias = "displayName")
    DPROP(FString, DisplayName);
};
```

Keep the model in a `UPROPERTY() TObjectPtr<UPlayerProfile> Profile;` on a live owner. Create it after PsData reflection has compiled, for example in BeginPlay. Use the PsData post-init promise for earlier startup.

```cpp
using namespace VaRest::PsData;
Profile = NewObject<UPlayerProfile>(this);
Api.Get(TEXT("/me")).Owner(this)
    .OnComplete(Into(Profile).Field(TEXT("player"))
        .Inspect(TEXT("LocalPlayer"), {TEXT("level")})
        .OnResult([](const FResult& Result)
        {
            if (!Result.IsSuccess())
                UE_LOG(LogTemp, Warning, TEXT("%s %s"), Result.Message(), *Result.Path);
        })).Send();
```

An HTTP 200 containing `{"player":{"level":12,"displayName":"Sam"}}` updates the existing profile. Bind UI to `Profile->Level.Bind(...)` and unbind when the view closes. PsData emits events on fields with `DMETA(Event)`. Normal listeners are deferred through the commit. Non-deferred listeners, reset hooks and custom model code can observe intermediate values.

## Choose a write policy

| Operation | Effect |
| --- | --- |
| `Into(Model)` | An authoritative snapshot resets all omitted fields to PsData defaults, including hidden local state. Use a dedicated network model. |
| `PatchInto(Model)` | Missing fields survive. A supplied array or map replaces its membership. Existing child objects are reused by index or key. |
| `.Only({TEXT("level")})` | Allow exactly these top-level wire names on a patch. An empty list denies all fields. A replacement with this option always fails. |
| `.Field(TEXT("player"))` | Select a subtree with VaRest path syntax or a JSON pointer. Missing paths fail. |
| `.When(Predicate)` | Reject stale replies. Check your current account or request generation. Capture weak references in delegates. |
| `.OnResult(Callback)` | Receive one model outcome for each delivered message. Normal VaRest owner cancellation still applies. |

A binding holds a weak reference. All methods, including creation and outgoing serialization, are for the game thread. The adapter validates the whole message before normal PsData mutation. It cannot roll back side effects in user code. Unknown keys fail the update. A nullable child accepts explicit null. Strict children, scalar values and collection entries reject null except inside free JSON.

```cpp
auto Items = FVaRestJson::Object().Set(TEXT("shield"),
    FVaRestJson::Object().Set(TEXT("count"), 2));
auto Result = PatchInto(Inventory).MapDelta(TEXT("items"), Items, {TEXT("potion")});
```

This updates shield, removes potion and keeps other keys. A key cannot be both supplied and removed. Use this on an unprojected patch. Map deltas read and validate the resulting map, so budget for work proportional to the map size.

## Send only what the service accepts

```cpp
auto Body = Select(Profile, {TEXT("displayName")});
if (Body.IsValid())
{
    Api.Post(TEXT("/rename")).Owner(this).Body(Body)
        .OnComplete(PatchInto(Profile)).Send();
}
```

`Encode(Model)` snapshots all serializable fields with their wire aliases. Pass `false` as the second argument to respect PsData's default elision. `Select` selects whole top-level fields, including all public children of a selected subtree. Check for an invalid document before sending. PsData aliases override the need for any automatic field naming convention.

HTTP cache hits run through the same response handler. For durable writes, snapshot before enqueueing, supply an idempotency key and keep the admission ID from `OnQueued`. Local acceptance does not update the model. In `Api.OnQueuedResult()`, route the receipt to the right account and operation, call `PatchInto(Profile).Replay(Receipt, SavedId)` and retire the ID on terminal delivery. Pass `true` as the last argument for a GraphQL mutation. A mismatched or retained receipt cannot update a model. Remove the listener during teardown.

## GraphQL

```cpp
auto Query = Graph.Query(TEXT("query Profile { pilot(id: \"A\") { displayName level } }"))
    .Owner(this).CacheFor(60).Field(TEXT("pilot"))
    .OnComplete(Into(Profile)).Send();

auto Live = Graph.Subscribe(TEXT("subscription Level { level: score(from:4) }"))
    .Owner(this)
    .OnData(PatchInto(Profile).Only({TEXT("level")}))
    .Send();
```

Configure `Graph.WithWebSocket(...)` once for subscriptions, or put `.ViaSse()` before `.OnData()`. Use `.OnComplete()` for a query or mutation and `.OnData()` for a subscription. Keep the handle to cancel when the player signs out. A mutation can take `.Variables(Select(Command, Fields))` after checking the document.

GraphQL replies with any errors are rejected, including partial data. When the game has a specific partial-data policy, handle the raw reply, verify its error paths, and pass an approved subtree to `PatchInto(Profile).Apply(Subtree)`. An explicit null in a failed GraphQL field can otherwise remove a valid child.

## Realtime

```cpp
auto Update = PatchInto(Profile).Only({TEXT("level")});
Socket.OnMessage(this, [Update](const FVaRestSocketMessage& Packet)
{
    if (Packet.IsBinary()) Update.ApplyBinary(Packet.Bytes());
    else Update.ApplyText(Packet.Text());
});

Sio.On(TEXT("profile"), this, [Update](const FVaRestSioEvent& Event)
{
    Update.Apply(Event.Args.At(0));
});

Api.Get<void>(TEXT("/profile/events")).Owner(this).OnSseEvent(Update).Send();
```

A plain SSE endpoint should send one JSON document per data event. Filter event types yourself when a stream carries other messages. WebSocket and WebRTC can carry standard PsData binary. Send the nonempty result of `Binary(Profile)` with `Socket.SendBinary(MoveTemp(Bytes))` or `Peer->Send(Bytes)`. Apply a complete WebRTC message with `Into(Profile).ApplyBinary(Event.Bytes)`. Check the transport's frame limit and return code.

The adapter accepts the self-contained PsData format. Optimized dictionary and imprint streams need their own context. Redirects, trailing bytes, malformed UTF-8, invalid lengths and nonfinite numbers are rejected. PsData signed magnitude cannot represent the minimum int32 or int64. Use JSON for those values.

## Wire contract

- Input supports int32, int64, uint8, float, bool, FString, FName, declared byte enums, PsData fixed point and big integer decimal strings, free JSON, nested PsData, arrays and string-keyed maps. The reader rejects unknown keys, duplicate members, hidden fields, malformed values and arbitrary class selection via CustomType.
- Soft asset references, localized text and Unreal struct import strings are outside the inbound contract. Use an owned wire model with simple IDs, validate them and resolve locally. ReadOnly controls Blueprint setters in PsData. Use dedicated network classes and `Only` for authority boundaries.
- Use bounded, known identifiers with FName. Free-form user text belongs in FString. Map keys must be nonempty and contain ASCII letters, digits, underscore or hyphen.
- Text and binary frames have a 4 MiB limit. Validation bounds depth to 32, visits at most 65,536 values, limits each key to 1,024 UTF-8 bytes and allows a total of 4 MiB of keys and string values. Text parsing also counts object keys toward its value budget. Set request and transport limits before receiving large HTTP bodies.
- Application ordering stays with the game. Compare revisions on the game thread. Keep local drafts separate from server snapshots. Never automatically post changes observed during inbound application.

## Inspector and AI

Call `.Inspect(TEXT("LocalPlayer"), {TEXT("level")}, ScopeId)` on a binding. Use a constant label of up to 48 ASCII letters, digits, underscores or hyphens. Pass the Hub's scope ID for per-session clearing. Scope defaults to zero. Open **Tools → VaRest Network Inspector → Models**, enable capture, then reproduce an update.

The panel holds the latest delivery for up to 64 bindings. It shows a maximum of 128 public root field descriptions and 32 explicitly shared scalar values. Values require body capture. Only numeric and boolean fields are supported. Secret key rules, including project additions, apply to the C++ name and wire alias. Never opt in credentials, account IDs, or player-identifying numbers. The panel omits expired targets. Clear the scope on logout. Shipping disables capture.

With local MCP enabled, call `varest_bindings`, then pass the returned string `binding` to `varest_schema`, `varest_model` or `varest_diff`. These read the latest captured delivery, including a rejected update. They cannot enumerate arbitrary UObjects, read arbitrary properties or write game state.

## Multiplayer

PsData's own `UPsNetworkData` works above Unreal replication. Attach the network subtree to a `UPsDataRoot`, keep the root alive and open the connection once on each side for the owning player controller. Wait for the client's synchronization promise before using the snapshot. Server mutations send deltas via the existing PsData proxy. Close the connection during teardown. The adapter can apply a validated service patch on the server. No separate client HTTP mirror is required.

See the [Relay lab and two-process probe](https://github.com/ufna/VaRest/tree/develop/Tools/psdata) for runnable examples. The probe checks the snapshot, a server patch, a client event and matching RPCs through both VaRest NetDrivers.
