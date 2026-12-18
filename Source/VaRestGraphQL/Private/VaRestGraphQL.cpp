// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestGraphQL.h"
#include "VaRestGraphQLInternal.h"
#include "VaRestOperationObserver.h"
#include "VaRestSha256.h"
#include "Containers/Ticker.h"
#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, VaRestGraphQL)

namespace VaRest::GraphQL
{
static const FName MutationTag(TEXT("VaRest.GraphQL.Mutation"));

FClient::~FClient()
{
	if (Replay.IsValid()) Api.OnQueuedResult().Remove(Replay);
}

void FClient::Replayed(const FVaRestQueuedResult& Result)
{
	if (Result.Tag == MutationTag && !Result.bRetained) Clear();
}

void FClient::Clear()
{
	++Epoch;
	Entries.Reset();
	CacheBytes = 0;
}

void FClient::Store(FString Key, const FVaRestJson& Envelope, const FVaRestResponse& Response, double Seconds)
{
	// An explicit, per-client application cache. Never retain cookies, partial data or HTTP metadata.
	const auto& Headers = Response.Headers;
	if (Headers.Contains(TEXT("Vary")) || Headers.Contains(TEXT("Set-Cookie")) || Headers.Contains(TEXT("Pragma"))) return;
	for (const auto& Pair : Headers)
	{
		if (!Pair.Key.Equals(TEXT("Cache-Control"), ESearchCase::IgnoreCase)) continue;
		TArray<FString> Directives;
		Pair.Value.ToLower().ParseIntoArray(Directives, TEXT(","), true);
		for (FString& Directive : Directives)
		{
			Directive.TrimStartAndEndInline();
			if (Directive.StartsWith(TEXT("no-store")) || Directive.StartsWith(TEXT("no-cache"))) return;
			if (Directive.StartsWith(TEXT("max-age")))
			{
				FString Left, Right;
				if (!Directive.Split(TEXT("="), &Left, &Right) || !Right.IsNumeric()) return;
				Seconds = FMath::Min(Seconds, FCString::Atod(*Right) - FMath::Max(0., FCString::Atod(*Headers.Get(TEXT("Age")))));
			}
		}
	}
	constexpr int32 MaxEntry = 512 * 1024, MaxTotal = 4 * 1024 * 1024;
	if (Seconds <= 0 || Response.BytesDown > MaxEntry) return;
	FCacheEntry Entry;
	Entry.Expires = FPlatformTime::Seconds() + Seconds;
	Envelope.ToUtf8(Entry.Bytes);
	if (Entry.Bytes.IsEmpty() || Entry.Bytes.Num() > MaxEntry) return;
	if (auto* Old = Entries.Find(Key)) { CacheBytes -= Old->Bytes.Num(); Entries.Remove(Key); }
	while (Entries.Num() >= 128 || CacheBytes + Entry.Bytes.Num() > MaxTotal)
	{
		const TPair<FString, FCacheEntry>* Oldest = nullptr;
		for (const auto& Pair : Entries)
			if (!Oldest || Pair.Value.Expires < Oldest->Value.Expires) Oldest = &Pair;
		const FString Expired = Oldest->Key;
		CacheBytes -= Oldest->Value.Bytes.Num();
		Entries.Remove(Expired);
	}
	CacheBytes += Entry.Bytes.Num();
	Entries.Add(MoveTemp(Key), MoveTemp(Entry));
}

bool FRunning::Current() const
{
	return !bEnded && (!Call.bHasOwner || Call.Owner.IsValid()) && Identity.IsValid()
		&& Identity == VaRest::Http::OperationIdentity(Client->Api);
}

void FRunning::Trace(const TCHAR* State, const FVaRestGraphQLResponse& Reply) const
{
	auto& Features = IModularFeatures::Get();
	const auto Name = IVaRestOperationObserver::Feature();
	if (!Features.IsModularFeatureAvailable(Name)) return;
	const auto Redactor = Client->Api.GetRedactor();
	FVaRestOperationEvent Event;
	Event.Scope = Client->Api.GetScopeId();
	Event.Id = Id;
	Event.Name = Call.Name.IsEmpty() ? TEXT("anonymous") : Redactor->ScrubText(Call.Name.Left(96));
	Event.Kind = IsStream() ? TEXT("Subscription") : Call.Kind == EVaRestGraphQLOperation::Query ? TEXT("Query") : TEXT("Mutation");
	Event.Transport = IsSocket() ? TEXT("WS") : IsStream() ? TEXT("SSE") : TEXT("HTTP");
	Event.State = State;
	Event.Status = Reply.Response.Status;
	Event.Events = Events;
	Event.Reconnects = Reconnects;
	Event.Seconds = FPlatformTime::Seconds() - Started;
	Event.Redactor = &Redactor.Get();
	Event.Document = Display;
	Event.Variables = Call.Variables;
	Event.Data = Reply.Data;
	Event.Errors = Reply.Errors;
	for (auto* Observer : Features.GetModularFeatureImplementations<IVaRestOperationObserver>(Name)) Observer->Observe(Event);
}

static const TCHAR* Outcome(const FVaRestGraphQLResponse& Reply)
{
	if (Reply.Error.Kind == EVaRestErrorKind::Canceled) return TEXT("Canceled");
	if (Reply.IsPartial()) return TEXT("Partial");
	if (!Reply.IsSuccess()) return TEXT("Error");
	return Reply.Response.bFromCache ? TEXT("Cache") : TEXT("OK");
}

void FRunning::Emit(FVaRestGraphQLResponse Reply)
{
	if (!Current()) return;
	if (Reply.Error.IsError()) { End(MoveTemp(Reply)); return; }
	++Events;
	Call.Project(Reply);
	Trace(Reply.IsSuccess() ? TEXT("Live") : Outcome(Reply), Reply);
	if (Call.Data) Call.Data();
}

void FRunning::End(FVaRestGraphQLResponse Reply, FString Queued)
{
	if (bEnded) return;
	const bool Notify = (!Call.bHasOwner || Call.Owner.IsValid()) &&
		(!Identity.IsValid() || VaRest::Http::OperationIdentity(Client->Api).IsValid());
	if (Identity.IsValid() && !Current()) Reply = Failure(EVaRestErrorKind::Canceled, TEXT("GraphQL owner or login changed"));
	bEnded = true;
	Client->Active.Remove(Id);
	if (IsSocket()) Client->Detach(Id);
	if (IsStream() && Http.IsActive()) Http.Cancel();
	if (Call.Kind == EVaRestGraphQLOperation::Mutation && bSending) Client->Clear();
	if (!Queued.IsEmpty() && Reply.Error.Kind != EVaRestErrorKind::Canceled)
	{
		Trace(TEXT("Queued"));
		if (Notify && Call.Queued) Call.Queued(Queued);
		return;
	}
	Call.Project(Reply);
	Trace(Outcome(Reply), Reply);
	if (Notify && Call.Complete) Call.Complete();
}

void FRunning::Cancel()
{
	if (bEnded) return;
	// Past a durable commit point only the underlying queue can determine admission.
	if (bSending && !IsStream() && Call.bQueue && !Http.IsActive() && Current()) return;
	if (Http.IsActive()) Http.Cancel();
	End(Failure(EVaRestErrorKind::Canceled, TEXT("GraphQL operation canceled")));
}

void FRunning::Disconnected(bool Retry, FVaRestGraphQLResponse Reply)
{
	if (bEnded) return;
	if (!Current() || !Retry || Reconnects >= Call.Reconnects) { End(MoveTemp(Reply)); return; }
	NextStart = FPlatformTime::Seconds() + FMath::FRandRange(.5, 1.) * FMath::Min(15., .5 * FMath::Pow(2., Reconnects++));
	bPending = true;
	Trace(TEXT("Reconnecting"), Reply);
}

bool FRunning::Tick(float)
{
	if (bEnded) return false;
	if (!Invalid.IsEmpty()) { End(Failure(EVaRestErrorKind::Config, Invalid)); return false; }
	if (!Current()) { Cancel(); return !bEnded; }
	if (IsSocket() && !bPending && !Client->Hub.IsValid()) { Cancel(); return false; }
	const double Now = FPlatformTime::Seconds();
	if (IsStream() && Call.DeadlineSeconds.Get(0.f) > 0 && Now - Started >= *Call.DeadlineSeconds)
	{
		End(Failure(EVaRestErrorKind::Timeout, TEXT("GraphQL subscription deadline reached")));
		return false;
	}
	if (bPending && Now >= NextStart) Begin();
	return !bEnded;
}

void FRunning::Begin()
{
	bPending = false;
	++Attempt;
	Trace(TEXT("Pending"));
	if (IsSocket()) { Client->Attach(AsShared()); return; }
	if (IsStream()) { OpenSse(); return; }
	if (Call.CacheSeconds > 0)
	{
		Epoch = Client->Epoch;
		Partition = VaRest::Http::OperationCacheScope(Client->Api, Call.bRequireAuth);
		if (!Current()) return;
		if (!Partition.IsEmpty())
		{
			TArray<uint8> Encoded;
			Body.ToUtf8(Encoded);
			CacheKey = Partition + VaRest::Http::FSha256::Hash(Encoded).ToHex() + LexToString(Call.CacheSeconds);
			if (auto* Cached = Client->Entries.Find(CacheKey); Cached && Cached->Expires > FPlatformTime::Seconds())
			{
				auto Json = FVaRestJson::Parse(TConstArrayView<uint8>(Cached->Bytes));
				if (Json.HasValue())
				{
					auto Reply = FVaRestGraphQLResponse::Decode(Json.GetValue());
					Reply.Response.Status = 200;
					Reply.Response.bFromCache = true;
					End(MoveTemp(Reply));
					return;
				}
			}
		}
	}
	SendHttp();
}

void FRunning::SendHttp()
{
	const bool Mutation = Call.Kind == EVaRestGraphQLOperation::Mutation;
	auto Request = Client->Api.Post(Client->Endpoint).NoEnvelope().NoCache().Body(Body)
		.Header(TEXT("Accept"), TEXT("application/graphql-response+json, application/json;q=0.9"))
		.Tag(Mutation ? MutationTag : FName(TEXT("VaRest.GraphQL.Query")));
	if (Call.bRequireAuth) Request = MoveTemp(Request).RequireAuth();
	if (Call.Retry) Request = MoveTemp(Request).Retry(*Call.Retry);
	if (Call.DeadlineSeconds) Request = MoveTemp(Request).Deadline(*Call.DeadlineSeconds);
	if (!Mutation) Request = MoveTemp(Request).Idempotent();
	else if (Call.Key.IsEmpty()) Request = MoveTemp(Request).NoRetry();
	else Request = MoveTemp(Request).Header(TEXT("Idempotency-Key"), Call.Key).Idempotent();
	const auto Weak = AsWeak();
	if (Call.bQueue) Request = MoveTemp(Request).QueueWhenOffline().OnQueued([Weak](const FString& QueueId)
	{
		if (auto Self = Weak.Pin()) Self->End({}, QueueId);
	});
	bSending = true;
	Http = MoveTemp(Request).OnComplete([Weak](const TVaRestResult<FVaRestJson>& Result)
	{
		const auto Self = Weak.Pin();
		if (!Self || Self->bEnded) return;
		if (!Self->Current()) { Self->End(); return; }
		FVaRestGraphQLResponse Reply;
		if (Result.Value) Reply = FVaRestGraphQLResponse::Decode(Result.GetValue());
		else if (!Result.Error.IsError()) Reply = Failure(EVaRestErrorKind::Decode, TEXT("Missing GraphQL response"));
		if (Result.Error.IsError())
		{
			if (Result.Error.Body.IsObject() && Result.Response.ContentType.StartsWith(TEXT("application/graphql-response+json")))
				Reply = FVaRestGraphQLResponse::Decode(Result.Error.Body);
			Reply.Error = Result.Error;
		}
		Reply.Response = Result.Response;
		if (Result.Value && Reply.IsSuccess() && !Self->CacheKey.IsEmpty() && Self->Epoch == Self->Client->Epoch &&
			Self->Partition == VaRest::Http::OperationCacheScope(Self->Client->Api, Self->Call.bRequireAuth) && Self->Current())
			Self->Client->Store(Self->CacheKey, Result.GetValue(), Reply.Response, Self->Call.CacheSeconds);
		Self->End(MoveTemp(Reply));
	}).Send();
}

void FRunning::OpenSse()
{
	auto Request = Client->Api.Post<void>(Client->Endpoint).NoEnvelope().NoCache().NoRetry().Deadline(0).Body(Body)
		.Tag(TEXT("VaRest.GraphQL.Subscription"));
	if (Call.bRequireAuth) Request = MoveTemp(Request).RequireAuth();
	const auto Weak = AsWeak();
	const int32 Serial = Attempt;
	Http = MoveTemp(Request).OnSseEvent([Weak, Serial](const FVaRestServerEvent& Event)
	{
		auto Self = Weak.Pin();
		if (!Self || !Self->Current() || Self->Attempt != Serial || Self->bPending) return;
		if (Event.Type.Equals(TEXT("complete"), ESearchCase::CaseSensitive)) { Self->End(); return; }
		if (Event.Type.Equals(TEXT("next"), ESearchCase::CaseSensitive))
		{
			auto Parsed = FVaRestJson::Parse(FStringView(Event.Data));
			if (Parsed.HasValue()) { Self->Emit(FVaRestGraphQLResponse::Decode(Parsed.GetValue())); return; }
		}
		Self->End(Failure(EVaRestErrorKind::Decode, TEXT("Invalid GraphQL SSE event")));
	}, TEXT("complete")).OnComplete([Weak, Serial](const TVaRestResult<void>& Result)
	{
		auto Self = Weak.Pin();
		if (!Self || Self->bEnded || Self->Attempt != Serial) return;
		auto Reply = Failure(EVaRestErrorKind::Connection, TEXT("SSE ended before complete"));
		Reply.Response = Result.Response;
		if (Result.Error.IsError()) Reply.Error = Result.Error;
		const bool Retry = Reply.Error.Kind == EVaRestErrorKind::Connection || Reply.Error.Kind == EVaRestErrorKind::Timeout ||
			FVaRestError::IsRetryableStatus(Reply.Response.Status);
		Self->Disconnected(Retry, MoveTemp(Reply));
	}).Send();
}

FVaRestGraphQLHandle Start(TSharedPtr<FClient> Client, FCall&& Call)
{
	check(IsInGameThread());
	if (!Client) return {};
	static uint64 Sequence = 0;
	auto Run = MakeShared<FRunning>();
	Run->Client = Client;
	Run->Call = MoveTemp(Call);
	Run->Id = ++Sequence;
	Run->Started = FPlatformTime::Seconds();
	Run->Identity = VaRest::Http::OperationIdentity(Client->Api);
	Run->Invalid = Run->Identity.IsValid() ? Prepare(Run->Call, Run->Body, Run->Display) : TEXT("Invalid GraphQL service client");
	Client->Active.Add(Run->Id, Run);
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Run](float Delta) { return Run->Tick(Delta); }));
	return {Run};
}
}

FVaRestGraphQL::FVaRestGraphQL(FVaRestClient Api, FString Endpoint) : Client(MakeShared<VaRest::GraphQL::FClient>())
{
	check(IsInGameThread());
	Client->Api = MoveTemp(Api);
	Client->Endpoint = MoveTemp(Endpoint);
	if (Client->Api.IsValid()) Client->Replay = Client->Api.OnQueuedResult().AddSP(Client.ToSharedRef(), &VaRest::GraphQL::FClient::Replayed);
}

FVaRestGraphQL& FVaRestGraphQL::WithWebSocket(UVaRestSocketHub* Hub, FString Url, TFunction<FVaRestJson()> ConnectionInit)
{
	check(IsInGameThread());
	if (!Client->Socket)
	{
		Client->Hub = Hub;
		Client->Url = MoveTemp(Url);
		Client->Init = MoveTemp(ConnectionInit);
	}
	return *this;
}

void FVaRestGraphQL::ClearCache() { check(IsInGameThread()); Client->Clear(); }
void FVaRestGraphQL::CancelAll()
{
	check(IsInGameThread());
	auto Copy = Client->Active;
	for (auto& Pair : Copy) if (auto Run = Pair.Value.Pin()) Run->Cancel();
}
bool FVaRestGraphQLHandle::IsActive() const { check(IsInGameThread()); auto Run = Weak.Pin(); return Run && !Run->bEnded; }
void FVaRestGraphQLHandle::Cancel() const { check(IsInGameThread()); if (auto Run = Weak.Pin()) Run->Cancel(); }

FVaRestGraphQLResponse FVaRestGraphQLResponse::FromReplay(const FVaRestQueuedResult& Replay)
{
	if (Replay.Tag != VaRest::GraphQL::MutationTag || Replay.bRetained)
		return VaRest::GraphQL::Failure(EVaRestErrorKind::Config, TEXT("Expected a completed GraphQL mutation receipt"));
	FVaRestGraphQLResponse Reply;
	if (Replay.Response.ContentType.StartsWith(TEXT("application/graphql-response+json")) ||
		(Replay.Response.Status == 200 && VaRest::Http::IsJsonContentType(Replay.Response.ContentType)))
	{
		auto Parsed = FVaRestJson::Parse(TConstArrayView<uint8>(Replay.Response.Body));
		if (Parsed.HasValue()) Reply = Decode(Parsed.GetValue());
	}
	if (Replay.Error.IsError()) Reply.Error = Replay.Error;
	else if (!Reply.Data.IsValid() && !Reply.Errors.IsValid())
		Reply = VaRest::GraphQL::Failure(EVaRestErrorKind::Decode, TEXT("Expected GraphQL replay response"));
	Reply.Response = Replay.Response;
	return Reply;
}
