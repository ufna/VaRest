// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Paths.h"
#include "Misc/SourceLocation.h"
#include "UObject/WeakObjectPtr.h"
#include "VaRestAuthTypes.h"
#include "VaRestBody.h"
#include "VaRestEnvelope.h"
#include "VaRestHttpTypes.h"
#include "VaRestJsonConvert.h"
#include "VaRestRedactor.h"
#include "VaRestResultHandler.h"
#include "VaRestRetry.h"
#include "VaRestCache.h"
#include "VaRestOffline.h"
#include "VaRestUrl.h"
#include "VaRestStage.h"

#include <atomic>
#include <type_traits>

class FVaRestAuthRefreshContext;
class FVaRestClient;
class FVaRestClientWeak;
/** VaRestAuth.h defines it; declared here for FVaRestClient::RefreshAuth (VaRestAuth.h includes this header) */
enum class EVaRestAuthRefreshOutcome : uint8;
class FVaRestRequestHandle;
class IVaRestAuth;
class FVaRestConnectivity;
/** Declared here for FRequestSpec's friendship; the definition below carries [[nodiscard]] (allowed on a later declaration) */
template <typename T>
class TVaRestRequest;

namespace VaRest::Http
{
	struct FClientAccess;
	struct FRequestSpecAccess;
	class FNativeLifetimeControl;
	class FNativeInputBorrow;
	class FClientAdmissionGate;
	class FQueueReplayOperation;

	/**
	 * What a TVaRestRequest collects; Send moves it into an exchange. Private by shape (bead VaRest-uq3, plan decision 18):
	 * only the builder, FVaRestClient (which makes one) and VaRestHttp's own code (FRequestSpecAccess, defined in a Private
	 * header) reach its fields, so no module can hand-build a spec that skips the builder's checks. Resolve's checks run
	 * for every request anyway, and the transport stage checks the final headers again (M3 review I3).
	 */
	class VARESTHTTP_API FRequestSpec
	{
	public:
		~FRequestSpec();
		FRequestSpec(const FRequestSpec&) = delete;
		FRequestSpec& operator=(const FRequestSpec&) = delete;

	private:
		template <typename>
		friend class ::TVaRestRequest;
		friend class ::FVaRestClient;
		friend struct FRequestSpecAccess;
		friend class FNativeLifetimeControl;
		friend class FNativeInputBorrow;

		FRequestSpec(TSharedPtr<FClientState, ESPMode::ThreadSafe> InState, FStringView InVerb, FStringView InPath);

		/** Records the first misuse met while building; Send then fails with Kind=Config (decisions 10, 11) */
		void Fail(FString Problem);

		TSharedPtr<FClientState, ESPMode::ThreadSafe> State;
		/** The client's configuration when the builder was made: struct bodies encode with its naming policy in Body() */
		TSharedPtr<const FClientConfig, ESPMode::ThreadSafe> ConfigAtBuild;
		FString Verb;
		FString Path;
		TArray<FPathParam> PathParams;
		TArray<TPair<FString, FString>> Query;
		FVaRestHeaders Headers;
		bool bPreserveOwnHeaderLines = false;
		FVaRestRequestBody Body;
		FString BuildError;
		FName Tag;
		FName Endpoint;
		EVaRestPriority Priority = EVaRestPriority::Normal;
		TWeakObjectPtr<const UObject> Owner;
		bool bHasOwner = false;
		bool bIdempotent = false;
		bool bKeepBody = false;
		bool bOnHttpThread = false;
		FString SaveTo;
		TOptional<float> Timeout;
		TOptional<float> ActivityTimeout;
		TOptional<int64> MaxJsonBytes;
		EVaRestJsonNaming Naming = EVaRestJsonNaming::CamelCase;
		TOptional<bool> bStrictDecode;
		/** One JSON snapshot for encoding and decoding, captured when the request is created. */
		FString JsonContentType = TEXT("application/json");
		TSharedPtr<const FVaRestJsonRuleSnapshot, ESPMode::ThreadSafe> JsonRules;
		/** Retry() / NoRetry(); unset: the client's policy */
		TOptional<FVaRestRetryPolicy> Retry;
		TOptional<float> DeadlineSeconds;
		bool bNoRetry = false;
		TOptional<FVaRestCachePolicy> Cache;
		/** Envelope(); unset with bNoEnvelope false: the client's */
		TOptional<FVaRestEnvelope> Envelope;
		/** NoEnvelope() */
		bool bNoEnvelope = false;
		/** AuthMode() / NoAuth() (plan decision 4) */
		EVaRestAuthMode AuthMode = EVaRestAuthMode::Required;
		bool bRequireProvider = false;
		/** A refresh request (FVaRestAuthRefreshContext::Request; plan decision 23) */
		bool bAuthRefresh = false;
		bool bConnectivityProbe = false;
        bool bQueueWhenOffline = false;
        TUniqueFunction<void(const FString&)> OnQueued;
        FVaRestTraceQueueReplay QueueReplayOf;
        FString ReplayIdentityScope;
        FName QueueTerminalDetail;
		TSharedPtr<FQueueReplayOperation, ESPMode::ThreadSafe> QueueReplay;
		TUniqueFunction<void(const FFinish&,const TArray<uint8>&)> InternalTerminalObserver;
		/** Spec review I-2: the request id to use instead of a new one -- the refresh's own (FVaRestTrace::NewRequestId); 0 = a new one */
		uint64 PresetRequestId = 0;
		/** The current body is a struct, encoded with Naming: Naming() now fails. A later Body() or BodyFile() clears it. */
		bool bStructBodySet = false;
		TUniquePtr<IResultHandler> Handler;
		bool bSent = false;
		/** Refusal result stays in the adopted whole spec through GTK/worker delivery and precreated GTK cleanup. */
		TUniquePtr<FFinish> NativeRefusalFinish;
		FName NativeRefusalReason;

		// Intrusive whole-spec handoff for opted-in managed Send; ordinary builders never register this node.
		// Pending nodes have no finite inventory bound (Root Task5 disposal ruling); this is not an operation permit.
		FRequestSpec* NativeInputNext = nullptr;
		TSharedPtr<FClientAdmissionGate,ESPMode::ThreadSafe> NativeInputGate; // counted until complete GT payload destruction
		std::atomic<uint64> NativeInputBorrows{0}; // closed bit plus outstanding access count
		std::atomic<bool> bNativeInputReady{false};
		std::atomic<bool> bNativeInputFinished{false};
		std::atomic<bool> bNativeInputDiscarded{false};
	};

	/** The inline builder's Send() calls this from the caller's module, so it is exported; it forwards to FRequestSpecAccess::Send */
	VARESTHTTP_API FVaRestRequestHandle SendRequest(TUniquePtr<FRequestSpec>&& Spec, const char* SourceFile, uint32 SourceLine);
}

/** Spec 3.2: weak -- it does not keep the request alive */
class VARESTHTTP_API FVaRestRequestHandle
{
public:
	FVaRestRequestHandle() = default;
	explicit FVaRestRequestHandle(const FVaRestExchangeRef& InExchange);

	/** The request id, also in log lines (#57) and traces (IN-10, IN-16) */
	uint64 GetId() const { return Id; }
	/**
	 * Any thread: sent and not finished. With OnHttpThread(), false once the result is handed to the worker; the callbacks
	 * may still be running. For QueueWhenOffline(), false once durable commit is selected, before its asynchronous result.
	 */
	bool IsActive() const;
	/**
	 * Any thread. The callbacks then get Kind=Canceled (decision 2), never inside Cancel() (decision 3); after it returns
	 * on the game thread no OnSuccess runs, except after these acceptance points. A SaveTo() whose rename already replaced the destination
	 * delivers its success with the saved file, the truthful outcome (review M-4). With OnHttpThread(), a result already
	 * handed to the worker is past canceling (IsActive() is false): Cancel() is then a no-op while its callbacks are queued
	 * or running there. Once QueueWhenOffline() selects commit (IsActive() is false), Cancel() is a no-op: the result
	 * truthfully reports the rename outcome through OnQueued or the ordinary error callbacks. No-op on a finished request.
	 */
	void Cancel() const;

private:
	TWeakPtr<FVaRestExchange, ESPMode::ThreadSafe> Exchange;
	uint64 Id = 0;
};

/**
 * Spec 3.2: one request, built fluently. Every method returns the builder by value (a moved handle, cheap), so the
 * class-level [[nodiscard]] makes a forgotten Send() a compile warning; the methods are && so a builder is used once.
 * Any thread. A body (Body(), BodyFile()) goes on the wire only for the verbs the transport uploads: see
 * FVaRestClient::Request.
 */
template <typename T>
class [[nodiscard]] TVaRestRequest
{
public:
	TVaRestRequest(TVaRestRequest&&) = default;
	TVaRestRequest& operator=(TVaRestRequest&&) = default;
	TVaRestRequest(const TVaRestRequest&) = delete;
	TVaRestRequest& operator=(const TVaRestRequest&) = delete;

	/** {Name} in the path becomes Value, percent-encoded as one segment (spec 3.2); the last value for a name wins */
	TVaRestRequest Path(FStringView Name, FStringView Value) &&
	{
		Spec->PathParams.Emplace(FString(Name), FString(Value));
		return MoveTemp(*this);
	}

	/** Path simple-style array: raw elements are individually percent-encoded, with literal comma separators. */
	TVaRestRequest ParamValues(FStringView Name, TConstArrayView<FString> Values) &&
	{
		Spec->PathParams.Emplace(FString(Name), TArray<FString>(Values.GetData(), Values.Num()));
		return MoveTemp(*this);
	}

	template <typename ValueType>
		requires std::is_integral_v<ValueType>
	TVaRestRequest Path(FStringView Name, ValueType Value) &&
	{
		return MoveTemp(*this).Path(Name, FStringView(LexToString(Value)));
	}

	/** Appends Name=Value, percent-encoded; a repeated name is appended again */
	TVaRestRequest Query(FStringView Name, FStringView Value) &&
	{
		Spec->Query.Emplace(FString(Name), FString(Value));
		return MoveTemp(*this);
	}

	template <typename ValueType>
		requires std::is_integral_v<ValueType>
	TVaRestRequest Query(FStringView Name, ValueType Value) &&
	{
		return MoveTemp(*this).Query(Name, FStringView(LexToString(Value)));
	}

	/** An array value, written as Style says: Repeat (default) tag=a&tag=b; Csv, Ssv, Pipes one joined pair */
	TVaRestRequest Query(FStringView Name, TConstArrayView<FString> Values, EVaRestQueryStyle Style = EVaRestQueryStyle::Repeat) &&
	{
		VaRest::Http::AddQueryValues(Spec->Query, Name, Values, Style);
		return MoveTemp(*this);
	}

	/**
	 * Sets a header (replacing one of that name, whatever its case); it wins over the client's (WithHeader). Content-Type
	 * has three levels (final review I2): this request's Header() wins over the body's own type (Body(), BodyFile()), which
	 * wins over a client default, so a multipart body always names its boundary unless this request overrides it. A name
	 * that is not an RFC 9110 token, or a value holding a control character other than HTAB (CR, LF, NUL among them), fails
	 * the request with Kind=Config and nothing is sent (decision 11: header injection). A session header of the same name
	 * (FVaRestClient::SetSessionHeader) replaces it on each attempt, and the client's auth replaces both; NoAuth() keeps it.
	 */
	TVaRestRequest Header(FStringView Name, FStringView Value) &&
	{
		if (!VaRest::Http::IsValidHeaderName(Name))
		{
			Spec->Fail(FString::Printf(TEXT("invalid header name \"%s\""), *FString(Name).ReplaceCharWithEscapedChar()));
		}
		else if (!VaRest::Http::IsValidHeaderValue(Value))
		{
			Spec->Fail(FString::Printf(TEXT("the value of header \"%s\" holds CR, LF, NUL or another control character"), *FString(Name)));
		}
		else
		{
			Spec->Headers.Set(Name, Value);
		}
		return MoveTemp(*this);
	}

	/** application/json; an invalid (missing) handle sends no body, the way JSON.stringify(undefined) is nothing (spec 2.2) */
	TVaRestRequest Body(const FVaRestJson& Json) &&
	{
		if (!Json.IsValid())
		{
			Spec->Body = {};
			Spec->bStructBodySet = false;
		}
		else
		{
			TArray<uint8> Bytes;
			const TValueOrError<void, FVaRestJsonError> Written = Json.TryToUtf8(Bytes);
			if (Written.HasError())
			{
				Spec->Fail(FString::Printf(TEXT("the JSON body cannot be written: %s"), *Written.GetError().Message));
			}
			Spec->Body = FVaRestRequestBody::FromBytes(MoveTemp(Bytes), EVaRestBodyKind::Json, Spec->JsonContentType);
			Spec->bStructBodySet = false; // task 9 review minor 1: a later Body() replaced the struct one
		}
		return MoveTemp(*this);
	}

	/** text/plain; charset=utf-8 */
	TVaRestRequest Body(FStringView Text) &&
	{
		FTCHARToUTF8 Utf8(Text.GetData(), Text.Len());
		Spec->Body = FVaRestRequestBody::FromBytes(TArray<uint8>(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()), EVaRestBodyKind::Text, TEXT("text/plain; charset=utf-8"));
		Spec->bStructBodySet = false;
		return MoveTemp(*this);
	}

	/** application/octet-stream, moved: no copy until the transport (spec 2.4) */
	TVaRestRequest Body(TArray<uint8>&& Bytes) &&
	{
		Spec->Body = FVaRestRequestBody::FromBytes(MoveTemp(Bytes), EVaRestBodyKind::Binary, TEXT("application/octet-stream"));
		Spec->bStructBodySet = false;
		return MoveTemp(*this);
	}

	/** application/octet-stream, copied */
	TVaRestRequest Body(TConstArrayView<uint8> Bytes) &&
	{
		return MoveTemp(*this).Body(TArray<uint8>(Bytes.GetData(), Bytes.Num()));
	}

	/**
	 * A USTRUCT, encoded straight to UTF-8 bytes (spec 2.4) with the naming policy known now: the request's Naming(),
	 * else the client's as it was when this builder was made (Get(), Post(), Request()): a WithNaming() on the client after
	 * that does not reach this body (task 9 review minor 3). Call Naming() first; after a struct body it fails the request.
	 */
	template <typename StructType>
		requires (VaRest::Json::bHasScriptStruct<StructType> && !std::is_same_v<StructType, FVaRestJson>)
	TVaRestRequest Body(const StructType& Value) &&
	{
		FVaRestJsonConvertOptions Options;
		Options.Naming = Spec->Naming;
		Options.Rules = Spec->JsonRules;
		TArray<uint8> Bytes;
		FVaRestJsonError EncodeError;
		if (!FVaRestJsonConvert::StructToUtf8(VaRest::Json::GetScriptStruct<StructType>(), &Value, Bytes, Options, EVaRestJsonFormat::Condensed, &EncodeError))
		{
			Spec->Fail(FString::Printf(TEXT("the struct body cannot be written: %s"), *EncodeError.Message));
		}
		Spec->Body = FVaRestRequestBody::FromBytes(MoveTemp(Bytes), EVaRestBodyKind::Json, Spec->JsonContentType);
		Spec->bStructBodySet = true;
		return MoveTemp(*this);
	}

	/** application/x-www-form-urlencoded */
	TVaRestRequest Body(const FVaRestForm& Form) &&
	{
		Spec->Body = FVaRestRequestBody::FromForm(Form);
		Spec->bStructBodySet = false;
		return MoveTemp(*this);
	}

	/** multipart/form-data; file parts stream from disk while uploading */
	TVaRestRequest Body(const FVaRestMultipart& Multipart) &&
	{
		TValueOrError<FVaRestRequestBody, FString> Built = FVaRestRequestBody::FromMultipart(Multipart);
		if (Built.HasError())
		{
			Spec->Fail(Built.StealError());
		}
		else
		{
			Spec->Body = Built.StealValue();
			Spec->bStructBodySet = false;
		}
		return MoveTemp(*this);
	}

	/**
	 * A file streamed while uploading, as one segment of an FVaRestSegmentStream handed to IHttpRequest::SetContentFromStream
	 * (VaRestHttpTransport.cpp:214-229; the counting archive when OnProgress is bound, decision 29), not
	 * SetContentAsStreamedFile, whose reader sends stale bytes when the file shrinks mid-upload (task 7 review M-1). Its
	 * size is read now and checked again at the start; a missing file fails the request with Kind=Config.
	 */
	TVaRestRequest BodyFile(FStringView FilePath, FStringView ContentType = TEXTVIEW("application/octet-stream")) &&
	{
		TValueOrError<FVaRestRequestBody, FString> Built = FVaRestRequestBody::FromFile(FilePath, ContentType);
		if (Built.HasError())
		{
			Spec->Fail(Built.StealError());
		}
		else
		{
			Spec->Body = Built.StealValue();
			Spec->bStructBodySet = false;
		}
		return MoveTemp(*this);
	}

	/** Authorize retries, one replay after an auth refresh, and eligibility for offline queueing.
	 * Preserves an explicit Idempotency-Key, otherwise creates one per logical Send. Use only with a server that deduplicates. */
	TVaRestRequest Idempotent() &&
	{
		Spec->bIdempotent = true;
		return MoveTemp(*this);
	}

	/** The naming policy of a struct body set after this (spec 2.4: per client, API or request) */
	TVaRestRequest Naming(EVaRestJsonNaming InNaming) &&
	{
		if (Spec->bStructBodySet)
		{
			Spec->Fail(TEXT("Naming() after a struct Body() has no effect: call Naming() first"));
		}
		Spec->Naming = InNaming;
		return MoveTemp(*this);
	}

	/** Spec 2.4: every mismatch while decoding a struct response is an error, not a warning */
	TVaRestRequest StrictDecode(bool bStrict = true) &&
	{
		Spec->bStrictDecode = bStrict;
		return MoveTemp(*this);
	}

	/** Trace identity of an authored endpoint; request path/verb and native admission are unchanged. */
	TVaRestRequest Endpoint(FName Name) &&
	{
		Spec->Endpoint = Name;
		return MoveTemp(*this);
	}

	/** Spec 3.2: keep the raw bytes in FVaRestResponse::Body after a successful decode (a copy for JSON: the parse is in situ) */
	TVaRestRequest KeepBody() &&
	{
		Spec->bKeepBody = true;
		return MoveTemp(*this);
	}

	/**
	 * Spec 3.2: streams the body into a temp file next to FilePath and renames it onto FilePath on success; a failed or
	 * canceled download leaves FilePath untouched and deletes the temp file. Only for void and FVaRestResponse results
	 * (decision 9): a body on disk has nothing to decode. The file is written on the HTTP thread, as the engine's own
	 * SetResponseBodyReceiveStream to a file archive does (decision 31); the rename runs on a UE::Tasks worker. A Cancel()
	 * that lands after the rename delivers the success with the saved file: the destination was already replaced, and
	 * success is the truthful outcome (review M-4). The rename replaces the destination atomically everywhere but on
	 * Windows, whose MoveFileW will not replace a file: there the old file is first moved aside to a .bak next to it, and
	 * moved back if the new one cannot be moved in, so a crash between those two renames leaves the old file only as that
	 * .bak. An error response's body goes to the temp file too; its first 4 KiB are read back for FVaRestError, so a JSON
	 * error body larger than that is not parsed into FVaRestError::Body and arrives only as its RawBody prefix.
	 */
	TVaRestRequest SaveTo(FStringView FilePath) && requires (std::is_void_v<T> || std::is_same_v<T, FVaRestResponse>)
	{
		if (FilePath.IsEmpty())
		{
			Spec->Fail(TEXT("SaveTo() needs a file path"));
		}
		Spec->SaveTo = FPaths::ConvertRelativePathToFull(FString(FilePath));
		return MoveTemp(*this);
	}

	/**
	 * Run the result callbacks on a worker after the game thread has seen the result. This does not select a
	 * transport thread. Owner() keeps the owner alive during delivery but UObject access still requires the game thread.
	 * Captures must be safe to invoke on a worker and release on either thread. Standalone delivery can destroy the
	 * handler on the worker. Hub clients retire the handler on the game thread. Use thread-safe shared ownership.
	 */
	TVaRestRequest OnHttpThread() &&
	{
		Spec->bOnHttpThread = true;
		return MoveTemp(*this);
	}

	/**
	 * The JSON size cap for this request (decision 20), replacing the client's; 0 = no cap at all. Mind the neighbour
	 * (final review M6): here 0 lifts the client's limit, while Timeout(0) keeps the client's timeout.
	 */
	TVaRestRequest MaxJsonBytes(int64 Bytes) &&
	{
		Spec->MaxJsonBytes = FMath::Max<int64>(0, Bytes);
		return MoveTemp(*this);
	}

	/**
	 * Spec 4.7, per attempt: a value above 0 replaces the client's; 0 (or less) keeps the client's -- unlike MaxJsonBytes(0),
	 * which lifts the client's cap (final review M6). There is no "no timeout" for one request: to let one long download
	 * outlive the client's total, pass a larger total here. With a total and no activity timeout the activity timeout is
	 * the total too, so the engine's 30 s idle default never fires first (decision 30); on Mac and iOS the
	 * engine's connection timeout still caps silence (docs/dev/http-thread-completion.md).
	 */
	TVaRestRequest Timeout(float TotalSeconds, float ActivitySeconds = 0.f) &&
	{
		if (TotalSeconds > 0.f)
		{
			Spec->Timeout = TotalSeconds;
		}
		if (ActivitySeconds > 0.f)
		{
			Spec->ActivityTimeout = ActivitySeconds;
		}
		return MoveTemp(*this);
	}

	/**
	 * (const FVaRestProgress&): on the game thread, at most every 100 ms while bytes move, and a last call when the attempt
	 * ends if the counts moved since the previous one (decision 8) -- none after Cancel(), with the owner gone or at engine
	 * exit, and none for an attempt that changed nothing. It is not an end signal: use OnComplete for that (task 13 review
	 * M4). On curl backends an upload with OnProgress is read through a counting archive (decision 29), which curl
	 * cannot rewind: with [HTTP.Curl] bAllowSeekFunction on, a 307/308 redirect or an auth replay that must resend the body
	 * fails (with the engine default, off, curl rewinds no body at all, so nothing changes). Mac and iOS are not affected.
	 */
	template <typename FuncType>
	TVaRestRequest OnProgress(FuncType&& Func) &&
	{
		Handler().OnProgress = Forward<FuncType>(Func);
		return MoveTemp(*this);
	}

	/** Consume a successful response incrementally on the game thread. The view is valid only during the call.
	 * Bytes may split UTF-8 characters or combine multiple writes. Use Get<void> or Post<void> for streams.
	 * Disables caching and retries. The response is not retained. */
	TVaRestRequest OnChunk(TUniqueFunction<void(TConstArrayView<uint8>)> Callback) && requires std::is_void_v<T>
	{
		if (!Callback || Handler().StreamCallbacks) Spec->Fail(TEXT("Choose one non-empty stream callback"));
		else
		{
			Handler().StreamCallbacks = MakeUnique<VaRest::Http::FStreamCallbacks>();
			Handler().StreamCallbacks->OnChunk = MoveTemp(Callback);
		}
		return MoveTemp(*this);
	}

	/** Decode text/event-stream on this single HTTP request. Complete events arrive before OnComplete.
	 * A protocol may name one terminal event allowed to omit the data line.
	 * No automatic reconnection. Pass Last-Event-ID on a new request to resume when the service supports it. */
	TVaRestRequest OnSseEvent(TUniqueFunction<void(const FVaRestServerEvent&)> Callback, FString EmptyEventType = {}) && requires std::is_void_v<T>
	{
		if (!Callback || Handler().StreamCallbacks) Spec->Fail(TEXT("Choose one non-empty stream callback"));
		else
		{
			Handler().StreamCallbacks = MakeUnique<VaRest::Http::FStreamCallbacks>();
			Handler().StreamCallbacks->OnEvent = MoveTemp(Callback);
			Handler().StreamCallbacks->EmptyEventType = MoveTemp(EmptyEventType);
			Spec->Headers.Set(TEXT("Accept"), TEXT("text/event-stream"));
		}
		return MoveTemp(*this);
	}

	TVaRestRequest Tag(FName InTag) &&
	{
		Spec->Tag = InTag;
		return MoveTemp(*this);
	}

	/**
	 * The limiter's queue order (spec 4.6): Highest first, first come, first served within a priority. Strict: under a
	 * steady stream of higher-priority requests a Low one can wait indefinitely, and a timeout does not cover time spent
	 * queued (see FVaRestClient::WithMaxConcurrent).
	 */
	TVaRestRequest Priority(EVaRestPriority InPriority) &&
	{
		Spec->Priority = InPriority;
		return MoveTemp(*this);
	}

	/** Replace the retry policy. Only idempotent operations are eligible. An explicit Deadline() wins in either order. */
	TVaRestRequest Retry(const FVaRestRetryPolicy& InPolicy) &&
	{
		if (Spec->bAuthRefresh && InPolicy.IsEnabled())
		{
			// Plan decision 23: MarkAuthRefresh ran before the auth's own chain (FVaRestAuthRefreshContext::Request), so this
			// would undo its Disabled(): every request parked behind the refresh would wait out the refresh's backoffs
			Spec->Fail(TEXT("Retry() on an auth refresh request: it is never retried (plan decision 23); the requests waiting on it retry by their own policy"));
		}
		else
		{
			Spec->Retry = InPolicy;
			Spec->bNoRetry = false;
		}
		return MoveTemp(*this);
	}

	/** Replace the client cache policy for this request. */
	TVaRestRequest Cache(const FVaRestCachePolicy& Policy) &&
	{ Spec->Cache = Policy; return MoveTemp(*this); }
	/** Opt into a named durable queue for an eligible idempotent request when offline. */
    TVaRestRequest QueueWhenOffline() && { Spec->bQueueWhenOffline = true; return MoveTemp(*this); }
    /** Local acceptance replaces OnSuccess, OnError and OnComplete. Track replay separately via OnQueuedResult. */
    TVaRestRequest OnQueued(TUniqueFunction<void(const FString&)>&& Callback) &&
    { Spec->OnQueued = MoveTemp(Callback); return MoveTemp(*this); }
	/** Bypass both cache reads and writes. */
	TVaRestRequest NoCache() &&
	{ Spec->Cache = FVaRestCachePolicy(); return MoveTemp(*this); }

	/** Stop policy retries and post-401 replays. Preserve the operation deadline. */
	TVaRestRequest NoRetry() &&
	{
		Spec->bNoRetry = true;
		return MoveTemp(*this);
	}

	/** Bound queue wait, auth wait and network attempts together. Zero explicitly removes the time limit. */
	TVaRestRequest Deadline(float Seconds) &&
	{
		if (!FMath::IsFinite(Seconds) || Seconds < 0.f)
			Spec->Fail(TEXT("Deadline expects a finite, non-negative number of seconds"));
		else
			Spec->DeadlineSeconds = Seconds;
		return MoveTemp(*this);
	}

	/**
	 * Spec 3.4: this request's envelope, replacing the client's (WithEnvelope). See FVaRestEnvelope for which results it
	 * applies to. It judges the final attempt only: a retry is decided on each attempt's status first, so an envelope's
	 * Kind=Server failure is never retried.
	 */
	TVaRestRequest Envelope(const FVaRestEnvelope& InEnvelope) &&
	{
		if (Spec->bAuthRefresh)
		{
			// Plan decision 23: a refresh response is read raw (the auth's token paths are against the whole body)
			Spec->Fail(TEXT("Envelope() on an auth refresh request: its response is read raw (plan decision 23)"));
		}
		else
		{
			Spec->Envelope = InEnvelope;
			Spec->bNoEnvelope = false;
		}
		return MoveTemp(*this);
	}

	/** The body as it comes, whatever the client's envelope */
	TVaRestRequest NoEnvelope() &&
	{
		Spec->Envelope.Reset();
		Spec->bNoEnvelope = true;
		return MoveTemp(*this);
	}

	/** Explicit Required needs a provider. Omitting AuthMode uses the configured service policy. */
	TVaRestRequest AuthMode(EVaRestAuthMode InMode) &&
	{
		if (Spec->bAuthRefresh && InMode != EVaRestAuthMode::None)
		{
			// Plan decision 23: the refresh request carries no credentials -- the ones it would carry are what it replaces
			Spec->Fail(TEXT("AuthMode() on an auth refresh request: it carries no credentials (plan decision 23)"));
		}
		else
		{
			Spec->AuthMode = InMode;
			Spec->bRequireProvider = InMode == EVaRestAuthMode::Required;
		}
		return MoveTemp(*this);
	}

	/** Spec 3.2: no credentials, no session headers, no refresh -- a login request */
	TVaRestRequest NoAuth() &&
	{
		return MoveTemp(*this).AuthMode(EVaRestAuthMode::None);
	}

	/** Require an authentication provider and valid credentials, including after a refresh. */
	TVaRestRequest RequireAuth() &&
	{
		return MoveTemp(*this).AuthMode(EVaRestAuthMode::Required);
	}

	/**
	 * Spec 3.2: weak. Once the owner is gone there are no callbacks and no further attempts. An owner that goes while the
	 * request waits -- backing off before a retry, or parked behind a session refresh (Task 17) -- is noticed when that
	 * wait ends (the timer fires, the refresh finishes); until then the request keeps its callbacks, what they capture and
	 * the client alive, and counts in GetInFlightCount(). Cancel() ends a wait at once.
	 */
	TVaRestRequest Owner(const UObject* InOwner) &&
	{
		Spec->Owner = InOwner;
		Spec->bHasOwner = InOwner != nullptr;
		return MoveTemp(*this);
	}

	/** (const T&) or (const T&, const FVaRestResponse&); for T = void: () or (const FVaRestResponse&) */
	template <typename FuncType>
	TVaRestRequest OnSuccess(FuncType&& Func) &&
	{
		if constexpr (std::is_void_v<T>)
		{
			if constexpr (std::is_invocable_v<FuncType&, const FVaRestResponse&>)
			{
				Handler().OnSuccess = Forward<FuncType>(Func);
			}
			else
			{
				static_assert(std::is_invocable_v<FuncType&>, "OnSuccess of a void request takes () or (const FVaRestResponse&)");
				Handler().OnSuccess = [Callback = Forward<FuncType>(Func)](const FVaRestResponse&) mutable { Callback(); };
			}
		}
		else
		{
			if constexpr (std::is_invocable_v<FuncType&, const T&, const FVaRestResponse&>)
			{
				Handler().OnSuccess = Forward<FuncType>(Func);
			}
			else
			{
				static_assert(std::is_invocable_v<FuncType&, const T&>, "OnSuccess takes (const T&) or (const T&, const FVaRestResponse&)");
				Handler().OnSuccess = [Callback = Forward<FuncType>(Func)](const T& Result, const FVaRestResponse&) mutable { Callback(Result); };
			}
		}
		return MoveTemp(*this);
	}

	/** (const FVaRestError&) */
	template <typename FuncType>
	TVaRestRequest OnError(FuncType&& Func) &&
	{
		Handler().OnError = Forward<FuncType>(Func);
		return MoveTemp(*this);
	}

	/** (const TVaRestResult<T>&), after OnSuccess or OnError. Local offline admission calls only OnQueued. */
	template <typename FuncType>
	TVaRestRequest OnComplete(FuncType&& Func) &&
	{
		Handler().OnComplete = Forward<FuncType>(Func);
		return MoveTemp(*this);
	}

	/**
	 * Any thread. The request enters its client's pipeline on the game thread. Callbacks never run inside Send()
	 * (decision 3). Where is the C++ call site for traces (Inspector IN-15); leave it defaulted.
	 */
	FVaRestRequestHandle Send(UE::FSourceLocation Where = UE::FSourceLocation::Current()) &&
	{
		return VaRest::Http::SendRequest(MoveTemp(Spec), Where.GetFileName(), Where.GetLine());
	}

private:
	/** Only Request<T>, which gives the spec a TResultHandler<T>: Handler() casts to that type (final review I1) */
	friend class FVaRestClient;
	/** MarkAuthRefresh: a refresh request is made only by the context an auth's Refresh is handed (plan decision 23) */
	friend class ::FVaRestAuthRefreshContext;

	/**
	 * Plan decision 23: a refresh request bypasses the auth stages (AuthMode None), the envelope, retry and (ruling M-8) the
	 * limiter's queue; InPresetId, when not 0, becomes its request id (spec review I-2). Retry(), Envelope() and AuthMode()
	 * refuse to undo it afterwards.
	 */
	TVaRestRequest MarkAuthRefresh(uint64 InPresetId, FName InTraceEndpoint = NAME_None) &&
	{
		Spec->bAuthRefresh = true;
		Spec->PresetRequestId = InPresetId;
		Spec->Endpoint = InTraceEndpoint;
		Spec->AuthMode = EVaRestAuthMode::None;
		Spec->Envelope.Reset();
		Spec->bNoEnvelope = true;
		Spec->Retry = FVaRestRetryPolicy::Disabled();
		// Not the limiter's (it skips the queue): the transport's, for the engine request
		Spec->Priority = EVaRestPriority::Highest;
		return MoveTemp(*this);
	}

	explicit TVaRestRequest(TUniquePtr<VaRest::Http::FRequestSpec>&& InSpec)
		: Spec(MoveTemp(InSpec))
	{
	}

	VaRest::Http::TResultHandler<T>& Handler()
	{
		return static_cast<VaRest::Http::TResultHandler<T>&>(*Spec->Handler);
	}

	TUniquePtr<VaRest::Http::FRequestSpec> Spec;
};

/**
 * Spec 3.1: a cheap handle to one client's state -- base URL, default headers, policies, stages. Copies share it.
 * Configure it on the game thread; requests already sent keep the configuration they started with. Send from any thread.
 */
class VARESTHTTP_API FVaRestClient
{
public:
	/** An empty handle; Make() a real one. A request built on it fails with Kind=Config (see Request). */
	FVaRestClient() = default;

	/** Game thread. Defaults from UVaRestHttpSettings; the FHttpModule transport; the real clock. */
	static FVaRestClient Make(FStringView BaseUrl);

	bool IsValid() const { return State.IsValid(); }
	/** GT. Keep a native weak identity without retaining the client's affine configuration through Stop. */
	FVaRestClientWeak AsWeak() const;
	/** GTK. Plain naming/strict/rules snapshot for sibling transports; never includes config callbacks or a client alias. */
	FVaRestJsonConvertOptions GetJsonOptionsOnGT() const;
	uint64 GetId() const;
	/** Immutable client scope; ordinary Make and empty handles use Process scope 0. */
	uint64 GetScopeId() const;
	/** Service reachability. Use ReportOnline on the game thread to resume a queue after an external signal. */
	TSharedPtr<FVaRestConnectivity, ESPMode::ThreadSafe> GetConnectivity() const;
	FString GetBaseUrl() const;
	/** Game thread: requests sent and not yet finished, those waiting in the limiter's queue included (spec 4.6) */
	int32 GetInFlightCount() const;
	/**
	 * Game thread: cancels every in-flight request with this tag (all of them for NAME_None), like Cancel() on each. It sees
	 * the requests that have reached the game thread: one sent from another thread an instant earlier, whose hop here has
	 * not run yet, is not among them (IsActive() is already true for it); cancel that one by its handle.
	 */
	void CancelAll(FName InTag = NAME_None);

	// ---- configuration (game thread)
	/** The name traces show (Inspector IN-8). Without one, or after WithName(""), the client is named by its base URL. */
	FVaRestClient& WithName(FStringView DisplayName);
	FVaRestClient& WithBaseUrl(FStringView BaseUrl);
	/**
	 * A default header for every request; a request's Header() of the same name wins. A default Content-Type never relabels
	 * a body: the body's own type wins over it, and a request's Header("Content-Type", ...) over both (final review I2). A
	 * session header of the same name (SetSessionHeader) replaces both on each attempt, and the auth replaces all three.
	 */
	FVaRestClient& WithHeader(FStringView Name, FStringView Value);
	FVaRestClient& WithoutHeader(FStringView Name);
	/** How struct bodies name their fields (spec 2.4); decode accepts every spelling regardless */
	FVaRestClient& WithNaming(EVaRestJsonNaming Naming);
	/** Default response conversion strictness; a request's StrictDecode(bool) overrides its builder snapshot. */
	FVaRestClient& WithStrictDecode(bool bStrict = true);
	/** JSON and struct Body defaults only; explicit request headers win. Invalid media is refused like WithHeader. */
	FVaRestClient& WithJsonContentType(FStringView ContentType);
	/** Immutable rules for both encoding and decoding on subsequently created builders; null uses global defaults. */
	FVaRestClient& WithJsonRules(TSharedPtr<const FVaRestJsonRuleSnapshot, ESPMode::ThreadSafe> Rules);
	FVaRestClient& WithTransport(TSharedRef<IVaRestTransport, ESPMode::ThreadSafe> Transport);
	/**
	 * Requests already sent keep the clock they started with; a rotated secret value keeps the time it has left
	 * (SetSecretValue). The session's expiry does not move (M4a final review B-m-5): FVaRestSessionData::ExpiresAt stays a
	 * time on the old clock, so a session set before this refreshes at once or never, and ExportSession() writes a wrong
	 * expiresAt. Set the clock first (a test's virtual clock), or set the session again after it.
	 * Does not retime shared connectivity; inject a connectivity with the desired clock separately.
	 */
	FVaRestClient& WithClock(TSharedRef<IVaRestClock, ESPMode::ThreadSafe> Clock);
	FVaRestClient& WithConnectivity(TSharedRef<FVaRestConnectivity, ESPMode::ThreadSafe> Connectivity);
	/** Optional same-origin health URL; probes use bounded HEAD with no auth or retries. */
	FVaRestClient& WithHealthUrl(FStringView Url);
	/** Path-only configuration; mobile roots select physical writable app storage before normalization. */
	FVaRestClient& WithStorageDirectories(FStringView CacheRoot, FStringView QueueRoot);
	/** Select durable storage. For Hub-owned clients activate explicitly after installing credentials. */
	FVaRestClient& WithOfflineQueue(FStringView Name, const FVaRestOfflinePolicy& Policy = FVaRestOfflinePolicy());
	/** Hub clients only. True includes pending admission while an old owner is retiring.
	 * An admitted queue becomes usable once Error is empty. Repeating activation is safe. */
	bool ActivateOfflineQueue(FString& Error);
	/** Stops admission and replay immediately. Pass a handle to observe the asynchronous disk flush.
	 * Save the handle from the first successful pause. A second pause sees NoActiveQueue. */
	bool PauseOfflineQueue(FString& Error, FVaRestQueuePause* OutPause = nullptr);
	/** GT: committed and reserved admissions, including the active replay and loading waits. */
    int32 GetQueuedCount() const;
    /** Flush admitted persistence, not network replay. False means no callback. A pause or teardown may suppress an admitted callback. */
    bool FlushQueue(TUniqueFunction<void(bool)>&& OnFlushed = {});
    FVaRestQueuedResultEvent& OnQueuedResult();
	/** Game thread: seeds the stream retry jitter draws from (plan decision 26), so a test knows each delay */
	FVaRestClient& WithRandomSeed(int32 Seed);
	/**
	 * Spec 4.1: the retry policy of this client's requests (a request's Retry() replaces it). Without one a client
	 * does not retry (plan decision 1). Game thread; requests already sent keep the policy they started with.
	 */
	FVaRestClient& WithRetry(const FVaRestRetryPolicy& Policy);
	/** Opt in to response caching; invalid policy fails deferred at Send. */
	FVaRestClient& WithCache(const FVaRestCachePolicy& Policy);
	/** Immediately invalidate memory and pending reads; queue current disk namespace clear. */
	void ClearCache();
	/**
	 * Spec 3.4: the envelope of this client's responses (a request's Envelope() or NoEnvelope() replaces it). Game thread;
	 * requests already sent keep the envelope they started with.
	 */
	FVaRestClient& WithEnvelope(const FVaRestEnvelope& InEnvelope);
	FVaRestClient& WithoutEnvelope();
	/** The largest response body parsed as JSON (decision 20); 0 = none. Default: UVaRestHttpSettings::MaxJsonBytes (32 MiB). */
	FVaRestClient& WithMaxJsonBytes(int64 Bytes);
	/** Cap buffered HTTP responses including raw bytes, errors and void. Default 64 MiB. Zero disables this cap.
	 * SaveTo streams to disk. JSON decoding separately respects MaxJsonBytes. */
	FVaRestClient& WithMaxResponseBytes(int64 Bytes);
	/**
	 * Spec 4.6: requests at once (at least 1); the rest wait in a queue, Highest first and first come, first served within a
	 * priority. Default: UVaRestHttpSettings::MaxConcurrent (16). Lowering it cancels nothing: the requests in flight
	 * finish, and the queue moves again once fewer than the new limit remain.
	 * The waits this adds:
	 * - The queue is strict: while higher-priority requests keep arriving, a Low one can wait indefinitely (review M-19).
	 * - A timeout does not cover the wait: it is per attempt and starts at the transport (spec 4.7), and a retry queues again.
	 *   A retry policy's Deadline does: the wait ends at it, Kind=Timeout (plan decision 10).
	 * - A queued request whose Owner() is gone leaves the queue only when a slot reaches it, and then ends silently; until
	 *   then it keeps its callbacks, everything they capture and this client alive. Cancel() takes a request out of the
	 *   queue at once.
	 * - The queue opens each attempt (ruling I-3): a PerAttempt stage's signature and the request's log lines are written
	 *   when it leaves the queue, and so are an auth's credentials and the session headers (AuthApply). Headers set with
	 *   WithHeader() are still the ones the request snapshotted at Send() (spec 3.1). A PerAttempt stage holds the slot
	 *   while it works; one that answers its attempt itself while the transport call still runs gives the slot back with
	 *   its answer, and the call it left is canceled. So is a call still running when an Outer stage's answer for the
	 *   request is accepted. A logically finished request returns a grant still held by its custom stage on a later
	 *   game-thread task; the canceled call's late end cannot return it twice.
	 *   Canceling a request held before transport returns its grant on a later game-thread task, without waiting for
	 *   the custom stage's callback. A late callback cannot release a newer attempt's grant.
	 * - An auth's refresh request (FVaRestAuthRefreshContext::Request) skips the queue and takes no slot: during a refresh
	 *   one more connection is out per refresh request the auth sends (BearerRefresh sends one), so a client whose slots
	 *   all hold long polls can still refresh (ruling M-8).
	 */
	FVaRestClient& WithMaxConcurrent(int32 MaxConcurrent);
	/**
	 * Spec 3.1 / 4.7: seconds per attempt; 0 = the engine's default ([HTTP] HttpTotalTimeout, HttpActivityTimeout). An
	 * activity of 0 with a total above 0 bounds silence by the total (decision 30). Under a retry policy's Deadline each
	 * timeout that is set is cut to the time left, and a total of 0 becomes the time left; with neither set the activity
	 * timeout stays the engine's idle default (FVaRestRetryPolicy::Deadline; plan decision 10).
	 */
	FVaRestClient& WithTimeout(float Total, float Activity = 0.f);
	/** Spec 4.5; the cvar VaRest.LogLevel (>= 0) overrides every client's */
	FVaRestClient& WithLogLevel(EVaRestLogLevel Level);
	/**
	 * Inspector IN-13 layer 2: more keys whose values are redacted in logs and traces, matched exactly after normalisation.
	 * A key holding '?', ';', '#', '=' or '&' is refused with a Warning (FVaRestRedactRules::AddKey).
	 */
	FVaRestClient& WithRedactedKeys(TConstArrayView<FString> Keys);
	/**
	 * Inspector IN-13 layer 3: a secret value (token, API key, session id) replaced by *** wherever it appears in a log
	 * line or a trace. Setting a slot again keeps the old value known for 10 minutes (Inspector D21) -- within a limit: the
	 * client keeps at most FVaRestSecretSet::MaxPrevious (4) previous values, its own, the session's and an auth's
	 * together, and past it forgets the oldest at once (M4a final review B-m-6). Values under 8 bytes are ignored. Game
	 * thread.
	 * These are the game's own slots. The session's values and an auth's are VaRest's, in internal slots (VaRest.*) kept
	 * apart from these: a game slot of any name, "VaRest.Session.AccessToken" included, neither replaces one of them nor
	 * is forgotten by ClearSession().
	 */
	void SetSecretValue(FName Slot, const FString& Value);
	/**
	 * Forgets every value SetSecretValue set, the rotated ones too. Game thread. The session's values (and an auth's) stay
	 * known while they are in use: a logout is ClearSession().
	 */
	void ClearSecretValues();
	/**
	 * Game thread: the redactor this client publishes now (Inspector IN-13, M4a final review B8) -- layer 2's keys (the
	 * project's, WithRedactedKeys(), the auth's key and token-path names, the session headers' names) and layer 3's values
	 * (the session's tokens and header values, the auth's secrets, SetSecretValue()'s). Immutable: any thread may use it once
	 * taken. A later one may know less: a rotated value is forgotten after 10 minutes, a logout's at once, and past
	 * FVaRestSecretSet::MaxPrevious previous values the oldest goes. So a caller that must keep what it sent redacted for
	 * longer -- the socket, for what ApplyAuth() wrote (W5, VaRest-81s) -- keeps the redactor it took when it sent and scrubs
	 * with it and with the current one, as the core does for a request (RedactorFor). An empty client gives one with no
	 * secret values and the default rules.
	 */
	TSharedRef<const FVaRestRedactor, ESPMode::ThreadSafe> GetRedactor() const;
	/** A custom stage (spec 4): Outer sees each logical request once; PerAttempt every attempt, after the limiter's grant, with its final headers */
	FVaRestClient& Use(FVaRestStageRef Stage, EVaRestStageSlot Slot);

	// ---- session (spec 4.2; game thread). Live state: every attempt uses the session as it is when it starts (plan decision 6).
	// A listener of OnSessionChanged or OnSessionExpired may change the session again or drop this client: the events of one
	// change reach every listener in order, after the change is done (concurrency review C-1, I-2). The game's own changes
	// end a session refresh in flight (plan decision 3): a new access token resumes what waits on it, ClearSession and
	// NotifySessionExpired fail it, and a new refresh token with no access token sends what waits on it behind a refresh
	// from that token. A new refresh token with the same access token restarts the refresh later, retaining all waiters;
	// the old answer cannot replace or expire the session. Expiry-only writes let the refresh finish. Parked requests continue from a
	// later game-thread task, never inside this call.
	/**
	 * Returns false for an invalid handle or invalid input. Sets session data only. Install WithAuth or WithBearer to send credentials. Replaced, or Refreshed with bSameIdentity (plan decision 5); the
	 * refresh token stays only for the same login. Switching accounts clears old session headers and refresh credentials. An empty token is ClearSession(). A token holding a control character
	 * is refused with an Error log (it would go into a header line). Requests parked behind a session refresh that this
	 * ends or resumes continue from a later game-thread task, never inside this call.
	 */
	bool SetBearerToken(FStringView AccessToken, bool bSameIdentity = false);
	/**
	 * A login's result: both tokens and the access token's lifetime in seconds (0 = unknown), taken as the token's whole
	 * lifetime. A game restoring a session it saved itself uses ImportSession, which records the lifetime as unknown. Both
	 * tokens empty clears the session. Returns false for an invalid handle or invalid input. Either token holding a control character is refused with an
	 * Error log. Requests parked behind a session refresh that this ends or resumes continue from a later game-thread task,
	 * never inside this call.
	 */
	bool SetSession(FStringView AccessToken, FStringView RefreshToken, double ExpiresInSeconds = 0.0, bool bSameIdentity = false);
	/**
	 * dawg's X-Session-ID pattern: sent with every request whose auth mode is not None; its value is a secret, its name a
	 * key. It replaces a request's own header of the same name (Header(), WithHeader()) on each attempt, and the client's
	 * auth replaces both (an auth's Authorization over a session header named Authorization).
	 */
	void SetSessionHeader(FStringView Name, FStringView Value);
	void RemoveSessionHeader(FStringView Name);
	/**
	 * Logout: tokens, session headers and their secret values; OnSessionChanged(Cleared). Requests parked behind a session
	 * refresh that this ends or resumes continue from a later game-thread task, never inside this call.
	 */
	void ClearSession();
	FVaRestSessionData GetSession() const;
	/**
	 * Spec 4.2: the session as JSON, for a game that persists it itself. It holds the tokens in clear: store it like a
	 * password (the platform's keychain), never in a save file others can read. Written on the game thread (spec review
	 * M-12: the session JSON is the one game-thread parse, bounded).
	 */
	FString ExportSession() const;
	/**
	 * False, and nothing changes, when Json is not an ExportSession() result: not JSON, another version, a control character
	 * in a token or a header, a bad date, a field of the wrong JSON type (both tokens must be present strings; expiresAt a
	 * string if present; headers an array of {name, value} string objects if present), a header name twice, or more than 64 Ki
	 * characters (parsed on the game thread, so bounded; spec review M-12). Unknown fields are ignored.
	 * An import whose tokens are both explicitly "" is a logout, as SetSession("", "") is: ClearSession(), true.
	 * Otherwise it is SetSession (the lifetime unknown) plus the headers, and each part announces by its own rule: the
	 * tokens are Replaced, or Refreshed with bSameIdentity, and no event at all when they and the expiry are unchanged; the
	 * headers announce nothing, as SetSessionHeader announces nothing (the headers an import drops are retired). So a game
	 * importing the same tokens with other headers sees the headers change and no OnSessionChanged -- when the export had
	 * no expiresAt: an expiry never reads back equal (a millisecond UTC time, converted through two clocks), so the import of
	 * a session with one announces even with the same tokens (M4a final review B3). The same access token is not a new
	 * credential either way: a refresh in flight goes on, and a 401 refreshes rather than replaying it. Requests parked
	 * behind a session refresh that this ends or resumes continue from a later game-thread task, never inside this call.
	 */
	bool ImportSession(FStringView Json, bool bSameIdentity = false);
	/**
	 * WebSocket spec 19 item 2: a socket's terminal auth failure. The tokens go; OnSessionExpired fires, once per expiry.
	 * Requests parked behind a session refresh that this ends or resumes continue from a later game-thread task, never
	 * inside this call.
	 */
	void NotifySessionExpired();
	/** Game thread. An empty client returns a delegate that never fires. */
	FVaRestSessionChangedEvent& OnSessionChanged();
	FVaRestSessionExpiredEvent& OnSessionExpired();

	// ---- auth (spec 4.2; game thread)
	/**
	 * This client's auth: FVaRestAuth::Bearer(), ApiKey(), Basic(), BearerRefresh(), or an IVaRestAuth of your own. Requests
	 * already sent keep the auth they started with (spec 3.1); the session they apply is the live one (plan decision 6). The
	 * secret values the auth it replaces held and this one does not are retired: still scrubbed for 10 minutes, then
	 * forgotten (Inspector D21). ClearSession() and ClearSecretValues() leave an auth's values alone.
	 * A session refresh in flight is not ended by this (Task 16 review M-5, ruled): the refresh belongs to the session, so it
	 * runs to its end with the auth that started it and its result applies to the session -- a rejection expires it -- and
	 * requests parked behind it keep their Send()-time auth. The game's own session calls end it: a new access token from
	 * SetBearerToken(), SetSession() or ImportSession(), ClearSession(), NotifySessionExpired(). Keeping the access token
	 * but replacing the refresh token invalidates the old answer and starts
	 * a replacement refresh on a later GT task using the original provider. All waiters share that replacement, including
	 * RefreshAuth callers. (Empty access token, same refresh token) leaves the existing refresh running (B4).
	 */
	FVaRestClient& WithAuth(TSharedRef<IVaRestAuth, ESPMode::ThreadSafe> InAuth);
	/**
	 * No auth: requests carry the session headers only. The auth's secret values are retired, as WithAuth retires them. As
	 * with WithAuth, a session refresh in flight runs to its end and its result applies to the session.
	 */
	FVaRestClient& WithoutAuth();
	/** Spec 3.1: WithAuth(FVaRestAuth::Bearer()) and SetBearerToken(InToken) */
	FVaRestClient& WithBearer(FStringView InToken);
	/**
	 * WebSocket spec 19 item 2: the session headers, then this client's auth, into OutHeaders and OutQuery (a socket
	 * handshake). False when the client has an auth and it has no credentials (a socket's Kind=Auth), or when the auth is
	 * misconfigured (ruling Q7): then OutConfigError, when given, says why (scrubbed of this client's known secrets), and the
	 * socket fails Kind=Config. True with no auth at all. OutConfigError is emptied first.
	 * Every value this writes is a secret and every name a redaction key (credentials and session-header values): the core
	 * records nothing for the caller, so the caller (the socket, W5) keeps them redacted in its own lines and traces --
	 * with the redactor GetRedactor() gives at this call, which knows them all.
	 * A false for missing credentials may leave the session headers in OutHeaders already.
	 * It never refreshes (M4a final review B-m-6): call NeedsAuthRefresh() first, and RefreshAuth() when it is true. And
	 * OutQuery's pairs are raw: append them with VaRest::Http::AppendQuery (VaRestUrl.h), which percent-encodes each, as the
	 * core does for an HTTP attempt.
	 */
	bool ApplyAuth(FVaRestHeaders& OutHeaders, TArray<TPair<FString, FString>>& OutQuery, FString* OutConfigError = nullptr) const;
	/** WebSocket spec 19 item 2: a refresh is due -- no access token but a refresh token, or a known expiry within the auth's lead time */
	bool NeedsAuthRefresh() const;
	/**
	 * WebSocket spec 19 item 2: refresh the session now, sharing a refresh already in flight (single flight, spec 4.2) --
	 * also one an auth this client no longer has started (WithAuth does not end it), whatever the current auth is.
	 * OnDone(Outcome, FailedKind), from a later game-thread task -- never inside this call (decision 3):
	 * - Refreshed: the session has new credentials (FailedKind None), from the refresh or from the game meanwhile -- a
	 *   refresh token alone among them (M4a final review B4), and then NeedsAuthRefresh() says a refresh is due.
	 * - Rejected: the session is gone -- the refresh endpoint rejected it (the client has already expired the session and
	 *   fired OnSessionExpired), or the game expired it meanwhile (NotifySessionExpired, which fired it), or logged out
	 *   (ClearSession: OnSessionChanged(Cleared), and no OnSessionExpired; M4a final review B-m-6). Do not call
	 *   NotifySessionExpired: it is done.
	 * - Failed: the session stays; FailedKind says why -- Connection or Timeout (try again later), Config (the auth is
	 *   misconfigured, ruling Q7, or the configuration refused the refresh request: HTTP disabled, a domain not allowed).
	 * - Unavailable: nothing can refresh this session and no refresh was in flight -- the client has no auth, or its auth
	 *   cannot refresh it (no refresh token; Bearer, ApiKey and Basic never refresh). Nothing was sent, the session stays
	 *   (FailedKind None). The 401 that asked is the answer: a socket fails with its 401's kind (WebSocket spec 3.3), as an
	 *   HTTP request whose 401 cannot be refreshed gets that 401 (M4a final review B-I-1).
	 * Spec review I-5: a socket must not treat a Wi-Fi blip as a logout (ruling Q1).
	 * Lifetime (Task 16 review M-4): OnDone waits for as long as the auth holds its Done; no watchdog ends that wait (ruling
	 * I-4: a re-login screen may hold it), so a caller that needs a bound keeps its own timer and ignores a late answer. The
	 * client holds OnDone, and everything it captures, until the refresh ends: capturing this FVaRestClient in it keeps the
	 * client alive that long, so capture your own object weakly instead. If the client goes first -- its last handle
	 * dropped while none of its requests is in flight -- OnDone is destroyed uncalled, on the game thread; at engine exit it
	 * is destroyed uncalled too (decision 2).
	 * Managed clients admit at most64 External subscriptions, including answers pending delivery. Overflow reports
	 * asynchronous Failed(Config); permanent retirement discards callbacks on GT, including already prepared answers.
	 */
	void RefreshAuth(TUniqueFunction<void(EVaRestAuthRefreshOutcome Outcome, EVaRestErrorKind FailedKind)>&& OnDone);

	// ---- requests (any thread)
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Get(FStringView Path) const { return Request<T>(TEXTVIEW("GET"), Path); }
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Post(FStringView Path) const { return Request<T>(TEXTVIEW("POST"), Path); }
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Put(FStringView Path) const { return Request<T>(TEXTVIEW("PUT"), Path); }
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Patch(FStringView Path) const { return Request<T>(TEXTVIEW("PATCH"), Path); }
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Delete(FStringView Path) const { return Request<T>(TEXTVIEW("DELETE"), Path); }
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Head(FStringView Path) const { return Request<T>(TEXTVIEW("HEAD"), Path); }

	/**
	 * An RFC 9110 token taken as it is (no trimming), except CONNECT: proxy tunnels are unsupported. An invalid or
	 * unsupported verb, an empty verb included, fails with Kind=Config and nothing is sent. T defaults to FVaRestJson (spec 3.2). An empty client gives
	 * a builder whose Send() logs an error, sends nothing and delivers Kind=Config to OnError and OnComplete from a later
	 * game-thread tick (final review M7; decision 3).
	 * The handle that Send() returns is empty: IsActive() is false and
	 * Cancel() does nothing, also while that delivery is still queued (bead VaRest-3dj).
	 *
	 * A body is sent only with POST, PUT, PATCH and DELETE on the engine's curl transport (Linux, Windows, Android): only
	 * those attach curl's read function (CurlHttp.cpp:941-968, :979-988, :995-1001). GET drops its body with a Warning
	 * (spec 3.2). A body on any other verb -- HEAD (CURLOPT_NOBODY, :975-978), OPTIONS, QUERY, PROPFIND -- fails the request
	 * with Kind=Config before anything is sent, on every platform (plan decision 13; IVaRestTransport::SendsBodyFor).
	 */
	template <typename T = FVaRestJson>
	TVaRestRequest<T> Request(FStringView Verb, FStringView Path) const
	{
		TUniquePtr<VaRest::Http::FRequestSpec> NewSpec(new VaRest::Http::FRequestSpec(State, Verb, Path));
		NewSpec->Handler = MakeUnique<VaRest::Http::TResultHandler<T>>();
		return TVaRestRequest<T>(MoveTemp(NewSpec));
	}

private:
	/** Defined in VaRestClientState.h (Private): VaRestHttp and its tests reach the state through it */
	friend struct VaRest::Http::FClientAccess;
	friend class FVaRestClientWeak;

	TSharedPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe> GetStateInternal() const { return State; }

	explicit FVaRestClient(TSharedPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe> InState)
		: State(MoveTemp(InState))
	{
	}

	TSharedPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe> State;
};

/** Native weak identity, safe to copy/destroy on any thread. PinOnGT refuses retired or stopped clients.
 * A successful pin is a normal strong client shell: release it on GT before Http Stop. */
class VARESTHTTP_API FVaRestClientWeak
{
public:
	FVaRestClientWeak() = default;
	FVaRestClient PinOnGT() const;
private:
	friend class FVaRestClient;
	explicit FVaRestClientWeak(const TSharedPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe>& InState) : State(InState) {}
	TWeakPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe> State;
};
