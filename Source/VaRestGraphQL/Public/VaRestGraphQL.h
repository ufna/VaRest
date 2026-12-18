// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestClient.h"
#include "VaRestJsonConvert.h"

class UVaRestSocketHub;

enum class EVaRestGraphQLOperation : uint8 { Query, Mutation, Subscription };
enum class EVaRestGraphQLTransport : uint8 { WebSocket, ServerSentEvents };

/** Errors is the original array, including paths, locations and service-specific extensions.
 * Data remains available when a single field failed, even if a typed projection failed. */
struct VARESTGRAPHQL_API FVaRestGraphQLResponse
{
	FVaRestJson Data;
	FVaRestJson Errors;
	FVaRestJson Extensions;
	FVaRestError Error;
	FVaRestResponse Response;

	bool IsPartial() const { return Data.IsObject() && Errors.Num() > 0; }
	bool IsSuccess() const { return !Error.IsError() && Errors.Num() == 0; }
	static FVaRestGraphQLResponse Decode(const FVaRestJson& Envelope);
	/** Decode a durable result delivered by the HTTP client's OnQueuedResult delegate. */
	static FVaRestGraphQLResponse FromReplay(const FVaRestQueuedResult& Replay);
};

template <typename T>
struct TVaRestGraphQLResult : FVaRestGraphQLResponse
{
	TOptional<T> Value;
};

namespace VaRest::GraphQL
{
	struct FClient;
	struct FRunning;
	struct FCall
	{
		EVaRestGraphQLOperation Kind = EVaRestGraphQLOperation::Query;
		EVaRestGraphQLTransport Transport = EVaRestGraphQLTransport::WebSocket;
		FString Document, Name, Key;
		FVaRestJson Variables = FVaRestJson::Object();
		FVaRestJson Extensions;
		TWeakObjectPtr<const UObject> Owner;
		bool bHasOwner = false;
		bool bQueue = false;
		bool bRequireAuth = false;
		double CacheSeconds = 0;
		int32 Reconnects = 3;
		TOptional<float> DeadlineSeconds;
		TOptional<FVaRestRetryPolicy> Retry;
		TFunction<void(FVaRestGraphQLResponse&)> Project;
		TFunction<void()> Data, Complete;
		TFunction<void(const FString&)> Queued;
	};
}

/** All operations and callbacks use the game thread. Losing a handle does not cancel an operation. */
class VARESTGRAPHQL_API FVaRestGraphQLHandle
{
public:
	TWeakPtr<VaRest::GraphQL::FRunning> Weak;
	bool IsActive() const;
	void Cancel() const;
};

namespace VaRest::GraphQL
{
	VARESTGRAPHQL_API FVaRestGraphQLHandle Start(TSharedPtr<FClient> Client, FCall&& Call);

	// Keep the same struct conversion policy for a field and for each item in a list.
	template <typename T>
	TOptional<T> Project(const FVaRestJson& Json, const FVaRestJsonConvertOptions& Rules, FString& Problem)
	{
		if constexpr (std::is_same_v<T, FVaRestJson>) return Json.TryGet<T>();
		else if constexpr (TIsTArray_V<T>)
		{
			using FItem = typename T::ElementType;
			if (!Json.IsArray()) return {};
			if ((Rules.MaxValues > 0 && Json.Num() > Rules.MaxValues) ||
				(Rules.MaxOutputBytes > 0 && Json.Num() > Rules.MaxOutputBytes / int64(sizeof(FItem))))
			{
				Problem = TEXT("GraphQL list exceeds conversion limits");
				return {};
			}
			T Items;
			for (const auto& Item : Json.Elements())
			{
				auto Value = Project<FItem>(Item, Rules, Problem);
				if (!Value)
				{
					Problem = FString::Printf(TEXT("Incompatible GraphQL list item [%d] %s"), Items.Num(), *Problem);
					return {};
				}
				Items.Add(MoveTemp(Value.GetValue()));
			}
			return TOptional<T>(MoveTemp(Items));
		}
		else if constexpr (VaRest::Json::bHasScriptStruct<T>)
		{
			if (!Json.IsObject()) return {};
			auto Decoded = FVaRestJsonConvert::FromJson<T>(Json, Rules);
			if (Decoded.HasValue()) return TOptional<T>(MoveTemp(Decoded.GetValue()));
			Problem = Decoded.GetError().ToString();
			return {};
		}
		else return Json.TryGet<T>();
	}
}

/** One-shot builder. Send snapshots the document, variables and extensions. */
template <typename T>
class TVaRestGraphQLRequest
{
	using FResult = TVaRestGraphQLResult<T>;
	TSharedPtr<VaRest::GraphQL::FClient> Client;
	VaRest::GraphQL::FCall Call;
	FVaRestJsonConvertOptions Options;
	FString Projection;
	TFunction<void(const FResult&)> Next, Done;

public:
	TVaRestGraphQLRequest(TSharedPtr<VaRest::GraphQL::FClient> InClient, EVaRestGraphQLOperation Kind, FString Document)
		: Client(MoveTemp(InClient))
	{
		Call.Kind = Kind;
		Call.Document = MoveTemp(Document);
		Options.bStrict = true;
	}
	TVaRestGraphQLRequest(const TVaRestGraphQLRequest&) = delete;
	TVaRestGraphQLRequest(TVaRestGraphQLRequest&&) = default;
	TVaRestGraphQLRequest& Operation(FString Name) { Call.Name = MoveTemp(Name); return *this; }
	TVaRestGraphQLRequest& Variables(const FVaRestJson& Json) { Call.Variables = Json.Clone(); return *this; }
	template <typename V> requires VaRest::Json::bHasScriptStruct<V> && (!std::is_same_v<V, FVaRestJson>)
	TVaRestGraphQLRequest& Variables(const V& Struct) { Call.Variables = FVaRestJsonConvert::ToJson(Struct, Options); return *this; }
	template <typename V>
	TVaRestGraphQLRequest& Variable(FStringView Key, V&& Value)
	{
		Call.Variables.Set(Key, Forward<V>(Value));
		return *this;
	}
	TVaRestGraphQLRequest& Extensions(const FVaRestJson& Json) { Call.Extensions = Json.Clone(); return *this; }
	/** Path relative to data, e.g. player.inventory or /player/inventory. */
	TVaRestGraphQLRequest& Field(FString Path) { Projection = MoveTemp(Path); return *this; }
	TVaRestGraphQLRequest& Conversion(FVaRestJsonConvertOptions Rules) { Options = MoveTemp(Rules); return *this; }
	TVaRestGraphQLRequest& Owner(const UObject* Object) { Call.Owner = Object; Call.bHasOwner = true; return *this; }
	TVaRestGraphQLRequest& RequireAuth() { Call.bRequireAuth = true; return *this; }
	TVaRestGraphQLRequest& Deadline(float Seconds) { Call.DeadlineSeconds = Seconds; return *this; }
	TVaRestGraphQLRequest& CacheFor(double Seconds) { Call.CacheSeconds = Seconds; return *this; }
	TVaRestGraphQLRequest& Retry(FVaRestRetryPolicy Policy) { Call.Retry = MoveTemp(Policy); return *this; }
	/** Only use if the server deduplicates this mutation under this key. */
	TVaRestGraphQLRequest& IdempotencyKey(FString Key) { Call.Key = MoveTemp(Key); return *this; }
	TVaRestGraphQLRequest& QueueWhenOffline() { Call.bQueue = true; return *this; }
	TVaRestGraphQLRequest& OnQueued(TFunction<void(const FString&)> Fn) { Call.Queued = MoveTemp(Fn); return *this; }
	TVaRestGraphQLRequest& ViaSse() { Call.Transport = EVaRestGraphQLTransport::ServerSentEvents; return *this; }
	TVaRestGraphQLRequest& Reconnect(int32 Attempts) { Call.Reconnects = Attempts; return *this; }
	TVaRestGraphQLRequest& OnData(TFunction<void(const FResult&)> Fn) { Next = MoveTemp(Fn); return *this; }
	TVaRestGraphQLRequest& OnComplete(TFunction<void(const FResult&)> Fn) { Done = MoveTemp(Fn); return *this; }

	[[nodiscard]] FVaRestGraphQLHandle Send()
	{
		check(IsInGameThread());
		auto Result = MakeShared<TOptional<FResult>>();
		Call.Project = [Result, Path = MoveTemp(Projection), Rules = MoveTemp(Options)](FVaRestGraphQLResponse& Raw)
		{
			auto& Projected = Result->Emplace();
			if (Raw.Data.IsObject())
			{
				const auto Json = Path.IsEmpty() ? Raw.Data : Raw.Data.Path(Path);
				FString Problem;
				Projected.Value = VaRest::GraphQL::Project<T>(Json, Rules, Problem);
				if (!Projected.Value && !Raw.Error.IsError() && (Raw.Errors.Num() == 0 || !Problem.IsEmpty()))
				{
					Raw.Error.Kind = EVaRestErrorKind::Decode;
					Raw.Error.Message = Problem.IsEmpty() ? TEXT("GraphQL data projection is missing or incompatible") : MoveTemp(Problem);
				}
			}
			static_cast<FVaRestGraphQLResponse&>(Projected) = Raw;
		};
		auto Bind = [Result](auto& Callback, auto& Target)
		{
			if (Callback) Target = [Result, Fn = MoveTemp(Callback)]
			{
				// Cancel inside OnData may invoke OnComplete before OnData returns.
				FResult Snapshot = MoveTemp(Result->GetValue());
				Result->Reset();
				Fn(Snapshot);
			};
		};
		Bind(Next, Call.Data);
		Bind(Done, Call.Complete);
		return VaRest::GraphQL::Start(MoveTemp(Client), MoveTemp(Call));
	}
};

/** Reuse one instance per service. Copies share the cache and subscription connection. */
class VARESTGRAPHQL_API FVaRestGraphQL
{
	TSharedPtr<VaRest::GraphQL::FClient> Client;
public:
	explicit FVaRestGraphQL(FVaRestClient Api, FString Endpoint = TEXT("/graphql"));
	/** Set before subscribing. The optional connection_init payload is evaluated again on reconnect. */
	FVaRestGraphQL& WithWebSocket(UVaRestSocketHub* Hub, FString Url, TFunction<FVaRestJson()> ConnectionInit = {});
	void ClearCache();
	void CancelAll();
	template <typename T = FVaRestJson> TVaRestGraphQLRequest<T> Query(FString Doc) const
	{ return {Client, EVaRestGraphQLOperation::Query, MoveTemp(Doc)}; }
	template <typename T = FVaRestJson> TVaRestGraphQLRequest<T> Mutation(FString Doc) const
	{ return {Client, EVaRestGraphQLOperation::Mutation, MoveTemp(Doc)}; }
	template <typename T = FVaRestJson> TVaRestGraphQLRequest<T> Subscribe(FString Doc) const
	{ return {Client, EVaRestGraphQLOperation::Subscription, MoveTemp(Doc)}; }
};
