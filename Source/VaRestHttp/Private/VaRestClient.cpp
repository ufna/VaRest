// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestClient.h"
#include "VaRestOperationObserver.h"
#include "VaRestIdentity.h"
#include "VaRestOfflineInternal.h"
#include "VaRestQueueStore.h"

#include "Tasks/Task.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"
#include "VaRestConnectivity.h"
#include "UObject/StrongObjectPtr.h"
#include "VaRestAuth.h"
#include "VaRestAuthInternal.h"
#include "VaRestClientState.h"
#include "VaRestManagedCompletion.h"
#include "VaRestHttpLog.h"
#include "VaRestHttpSettings.h"
#include "VaRestHttpStatsInternal.h"
#include "VaRestHttpTesting.h"
#include "VaRestMediaType.h"
#include "VaRestRedactor.h"
#include "VaRestRequestSpec.h"
#include "VaRestTrace.h"

FVaRestClientWeak FVaRestClient::AsWeak() const
{
	check(IsInGameThread());
	return FVaRestClientWeak(State);
}

FVaRestClient FVaRestClientWeak::PinOnGT() const
{
	check(IsInGameThread());
	if (VaRest::Http::FClientState::IsShuttingDown()) return {};
	auto Pinned = State.Pin();
	if (!Pinned || Pinned->ManagedAdmissionIsClosed()) return {};
	return FVaRestClient(MoveTemp(Pinned));
}

FVaRestJsonConvertOptions FVaRestClient::GetJsonOptionsOnGT() const
{
	check(IsInGameThread());
	FVaRestJsonConvertOptions Options;
	if (State && !VaRest::Http::FClientState::IsShuttingDown() && !State->ManagedAdmissionIsClosed())
	{
		const auto Config = State->GetConfig();
		Options.Naming = Config->Naming; Options.bStrict = Config->bStrictDecode; Options.Rules = Config->JsonRules;
	}
	if (!Options.Rules) Options.Rules = FVaRestJsonRules::DefaultSnapshot();
	return Options;
}

namespace VaRest::Http::ClientPrivate
{
	bool NormalizeStorageRoot(FStringView Input, FString& Out)
	{
		if (Input.IsEmpty()) return false;
		Out = FString(Input);
#if PLATFORM_ANDROID || PLATFORM_IOS
		// Preserve deployment-relative context for the physical writable target, before generic path collapse.
		Out = FPlatformFileManager::Get().GetPlatformPhysical().ConvertToAbsolutePathForExternalAppForWrite(*Out);
#endif
		if (Out.IsEmpty()) return false;
		Out = FPaths::ConvertRelativePathToFull(Out);
		FPaths::NormalizeDirectoryName(Out);
		return FPaths::CollapseRelativeDirectories(Out) && !FPaths::IsRelative(Out)
			&& !Out.Contains(TEXT("/../")) && !Out.EndsWith(TEXT("/.."));
	}

	/** Decision 33 (review M22): said once, where the base URL is set; each request then fails with Kind=Config */
	void WarnIfFragment(const FString& BaseUrl)
	{
		if (BaseUrl.Contains(TEXT("#")))
		{
			UE_LOGF(LogVaRestHttp, Error, "VaRest: the base URL \"%ls\" has a fragment; a base URL may carry a query but not a fragment, so this client's requests fail with Kind=Config",
				*EscapeForLog(FVaRestRedactor().RedactUrl(BaseUrl)));
		}
	}

	/** Two keys the rules treat as one: equal after FVaRestRedactRules::Normalize */
	bool SameRedactKey(const FString& A, const FString& B)
	{
		const FTCHARToUTF8 AUtf8(*A);
		const FTCHARToUTF8 BUtf8(*B);
		TArray<UTF8CHAR, TInlineAllocator<64>> ANormal;
		TArray<UTF8CHAR, TInlineAllocator<64>> BNormal;
		FVaRestRedactRules::Normalize(FUtf8StringView(reinterpret_cast<const UTF8CHAR*>(AUtf8.Get()), AUtf8.Length()), ANormal);
		FVaRestRedactRules::Normalize(FUtf8StringView(reinterpret_cast<const UTF8CHAR*>(BUtf8.Get()), BUtf8.Length()), BNormal);
		return ANormal == BNormal;
	}
}

/**
 * Task 14 review M4: a key is checked and de-duplicated once, where it enters. Publish adds every stored key to new rules
 * on each edit (a header, a log level, each SetSecretValue), so a refused key stored there would warn every time. Out of
 * ClientPrivate: a session header's name enters here too (VaRestSession.cpp).
 */
void VaRest::Http::AppendRedactKeys(TArray<FString>& Into, TConstArrayView<FString> Keys)
{
	for (const FString& Key : Keys)
	{
		if (!FVaRestRedactRules::IsAcceptableKey(Key))
		{
			UE_LOGF(LogVaRestHttp, Warning, "VaRest: the redaction key \"%ls\" holds '?', ';', '#', '=' or '&', on which URL and form redaction split keys; it is ignored",
				*EscapeForLog(Key));
			continue;
		}
		if (!Into.ContainsByPredicate([&Key](const FString& Known) { return ClientPrivate::SameRedactKey(Known, Key); }))
		{
			Into.Add(Key);
		}
	}
}

VaRest::Http::FRequestSpec::FRequestSpec(TSharedPtr<FClientState, ESPMode::ThreadSafe> InState, FStringView InVerb, FStringView InPath)
	: State(MoveTemp(InState))
	, Verb(InVerb)
	, Path(InPath)
{
	if (State.IsValid())
	{
		// Any thread: the configuration is an immutable snapshot behind a lock
		ConfigAtBuild = State->GetConfig();
		Naming = ConfigAtBuild->Naming;
		JsonContentType = ConfigAtBuild->JsonContentType;
		JsonRules = ConfigAtBuild->JsonRules;
	}
}

VaRest::Http::FRequestSpec::~FRequestSpec()
{
#if !UE_BUILD_SHIPPING
	if (!bSent && ConfigAtBuild.IsValid())
	{
		// Spec 3.2: "In non-Shipping builds a builder destroyed unsent also logs an error naming the URL" -- redacted like every
		// log line, with its Query() pairs (task 9 review minor 2); the path template is shown as written
		FString Unsent = JoinUrl(ConfigAtBuild->BaseUrl, Path);
		AppendQuery(Unsent, Query);
		UE_LOGF(LogVaRestHttp, Error, "VaRest: a %ls request to %ls was built but never sent (Send() is missing)",
			*EscapeForLog(Verb), *EscapeForLog(ConfigAtBuild->Redactor->RedactUrl(Unsent)));
	}
#endif
}

void VaRest::Http::FRequestSpec::Fail(FString Problem)
{
	if (BuildError.IsEmpty())
	{
		BuildError = MoveTemp(Problem);
	}
}

/**
 * Final review M7: a builder of a default-constructed FVaRestClient has no client state, so no exchange and no pipeline,
 * but a UI waiting on OnComplete must not hang. Its handler gets Kind=Config from a later game-thread task (decision 3:
 * never inside Send(), from whichever thread Send() ran on), with Complete's rules: nothing for an owner that is gone or
 * at engine exit (spec 3.2, decision 2); with OnHttpThread() the callbacks run on a worker, the owner pinned for them
 * (decisions 4, 28). The handler -- the user's callbacks and their captures -- dies where Complete's would.
 */
void VaRest::Http::FRequestSpecAccess::DeliverWithoutClient(FRequestSpec& Spec)
{
	if (!Spec.Handler.IsValid())
	{
		return;
	}
	FFinish Failed;
	Failed.Error.Kind = EVaRestErrorKind::Config;
	Failed.Error.Message = TEXT("Send() on an empty FVaRestClient: make one with FVaRestClient::Make");
	Failed.Error.Tag = Spec.Tag;
	// Spec 3.3: "Url (redacted)". No client, so no client keys or secrets: the built-in rules and userinfo.
	Failed.Error.Url = FVaRestRedactor().RedactUrl(Spec.Path);
	const bool bOffGameThread=Spec.bOnHttpThread;
	UE::Tasks::Launch(TEXT("VaRest.DeliverWithoutClient"),
		[Callbacks = MoveTemp(Spec.Handler), Pending = MoveTemp(Failed), WeakOwner = Spec.Owner, bOwned = Spec.bHasOwner,
		 bOffGameThread]() mutable
		{
			if ((bOwned && !WeakOwner.IsValid()) || FClientState::IsShuttingDown())
			{
				return;
			}
			if (!bOffGameThread)
			{
				Callbacks->Deliver(Pending);
				return;
			}
			// As Complete's OnHttpThread() branch (VaRestPipeline.cpp, decision 28): pinned here, released on the worker
			TStrongObjectPtr<const UObject> Pin;
			if (bOwned)
			{
				Pin.Reset(WeakOwner.Get());
			}
#if !UE_BUILD_SHIPPING
			++Testing::Counters().OffGameThreadDeliveries;
#endif
			UE::Tasks::Launch(TEXT("VaRest.DeliverOffGameThread"), [Delivered = MoveTemp(Callbacks), Done = MoveTemp(Pending), Kept = MoveTemp(Pin)]() mutable
			{
				Delivered->Deliver(Done);
				Kept.Reset();
			});
		}, UE::Tasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
}

void VaRest::Http::FRequestSpecAccess::InitializeExchange(FRequestSpec& Spec, FExchangeState& Ex, const FLlmSenderTags& Sender,
	const char* SourceFile, uint32 SourceLine)
{
	Ex.PersistenceGuard = Ex.Config->PersistenceGuard;
    Ex.Queue = Ex.Config->RegisteredQueue;
    Ex.bQueueWhenOffline = Spec.bQueueWhenOffline;
    Ex.OnQueued = MoveTemp(Spec.OnQueued);
    Ex.QueueReplayOf = MoveTemp(Spec.QueueReplayOf);
    Ex.ReplayIdentityScope = MoveTemp(Spec.ReplayIdentityScope);
    Ex.QueueTerminalDetail = Spec.QueueTerminalDetail;
	Ex.QueueReplay = MoveTemp(Spec.QueueReplay);
	Ex.ManagedTerminalObserver=MoveTemp(Spec.InternalTerminalObserver);
    if (Ex.bQueueWhenOffline) Ex.QueueAdmission.store(EQueueAdmission::Open, std::memory_order_release);
	// Moved, not copied (review I-1): the builder dies in the caller after this returns, on the sending thread, and its
	// reference must not be the client state's last one there
	Ex.State = MoveTemp(Spec.State);
	Ex.Verb = MoveTemp(Spec.Verb);
	Ex.RawPath = MoveTemp(Spec.Path);
	Ex.PathParams = MoveTemp(Spec.PathParams);
	Ex.Query = MoveTemp(Spec.Query);
	Ex.OwnHeaders = MoveTemp(Spec.Headers);
	Ex.bPreserveOwnHeaderLines = Spec.bPreserveOwnHeaderLines;
	Ex.Body = MoveTemp(Spec.Body);
	if (Spec.bRequireProvider && !Ex.Config->Auth) Spec.Fail(TEXT("RequireAuth needs an authentication provider"));
	if (Spec.Handler && Spec.Handler->StreamCallbacks)
	{
		if (Spec.bOnHttpThread || Spec.bKeepBody || !Spec.SaveTo.IsEmpty() || Spec.bQueueWhenOffline || Spec.bAuthRefresh
			|| Spec.Envelope.IsSet() || (Spec.Retry.IsSet() && Spec.Retry->MaxRetries > 0 && !Spec.bNoRetry))
			Spec.Fail(TEXT("Stream callbacks require single-attempt, game-thread delivery without buffering, queue or envelope"));
		Spec.bNoRetry = true;
		Spec.bNoEnvelope = true;
		Spec.Cache = FVaRestCachePolicy();
	}
	Ex.BuildError = MoveTemp(Spec.BuildError);
	Ex.Tag = Spec.Tag;
	Ex.Endpoint = Spec.Endpoint;
	Ex.Priority = Spec.Priority;
	Ex.bIdempotent = Spec.bIdempotent;
	Ex.bKeepBody = Spec.bKeepBody;
	Ex.bOnHttpThread = Spec.bOnHttpThread;
	Ex.SaveTo = MoveTemp(Spec.SaveTo);
	Ex.TimeoutOverride = Spec.Timeout;
	Ex.ActivityTimeoutOverride = Spec.ActivityTimeout;
	Ex.MaxJsonBytesOverride = Spec.MaxJsonBytes;
	Ex.Naming = Spec.Naming;
	Ex.bStrictDecode = Spec.bStrictDecode.Get(Spec.ConfigAtBuild->bStrictDecode);
	Ex.DecodeOptions.Rules = Spec.JsonRules;
	Ex.RetryOverride = MoveTemp(Spec.Retry);
	Ex.bNoRetry = Spec.bNoRetry;
	if (Spec.bNoRetry || Spec.DeadlineSeconds.IsSet())
	{
		if (!Ex.RetryOverride) Ex.RetryOverride = Ex.Config->Retry;
		if (Spec.bNoRetry) Ex.RetryOverride->MaxRetries = 0;
		if (Spec.DeadlineSeconds) Ex.RetryOverride->Deadline = *Spec.DeadlineSeconds;
	}
	Ex.CacheOverride = MoveTemp(Spec.Cache);
	Ex.bCacheHadBody = !Ex.Body.IsEmpty();
	Ex.EnvelopeOverride = MoveTemp(Spec.Envelope);
	Ex.bNoEnvelope = Spec.bNoEnvelope;
	Ex.AuthMode = Spec.AuthMode;
	Ex.bIsAuthRefresh = Spec.bAuthRefresh;
	if (Ex.AuthMode == EVaRestAuthMode::None || Ex.bIsAuthRefresh) Ex.Login = {};
	Ex.bConnectivityProbe = Spec.bConnectivityProbe;
	Ex.Owner = Spec.Owner;
	Ex.bHasOwner = Spec.bHasOwner;
	Ex.SourceFile = SourceFile;
	Ex.SourceLine = SourceLine;
	Ex.SenderTags = Sender;
	Ex.Handler = MoveTemp(Spec.Handler);
}

FVaRestRequestHandle VaRest::Http::FRequestSpecAccess::Send(TUniquePtr<FRequestSpec>&& Spec, const char* SourceFile, uint32 SourceLine)
{
	check(Spec.IsValid());
	if (Spec->State.IsValid() && Spec->State->GetManagedLifetime().IsValid())
		return SendManaged(MoveTemp(Spec), SourceFile, SourceLine);
	Spec->bSent = true;
	if (!Spec->State.IsValid())
	{
		// Spec 4.8: no pipeline, so no request in stat VaRest. Before the VaRest scope below: the delivery task takes the
		// sender's LLM tags at its launch (TaskPrivate.h:192), so the game's callbacks are not charged to VaRest.
		UE_LOGF(LogVaRestHttp, Error, "VaRest: Send() on an empty FVaRestClient (make one with FVaRestClient::Make); the %ls request is not sent, and its callbacks get Kind=Config",
			*EscapeForLog(Spec->Verb));
		DeliverWithoutClient(*Spec);
		return FVaRestRequestHandle();
	}
	// Spec 4.8: the sender's tags, for the callbacks, are taken before VaRest's own scope starts
	FLlmSenderTags Sender;
	Sender.Capture();
	LLM_SCOPE_BYTAG(VaRest);
	// A TSharedPtr, so that the worker path can move it into the Enter task (review I-1; a TSharedRef "move" copies,
	// SharedPointer.h:354-361): this thread then holds no reference that could be the last one
	TSharedPtr<FVaRestExchange, ESPMode::ThreadSafe> Created = MakeShared<FVaRestExchange, ESPMode::ThreadSafe>();
	FExchangeState& Ex = Internals(*Created);
	// IN-10: assigned at creation, whatever the trace mask; a refresh request takes its refresh's id (spec review I-2)
	Ex.RequestId = Spec->PresetRequestId != 0 ? Spec->PresetRequestId : FVaRestTrace::NewRequestId();
	Ex.ClientId = Spec->State->GetClientId();
	// Spec 3.1, verbatim: "A request snapshots the configuration at Send()" -- here, on the sending thread, under the
	// state's read lock (decision 27). A struct body was encoded in Body() with the naming of that moment.
	Ex.Config = Spec->State->SnapshotForSend(Ex.QueueCapture, Spec->bQueueWhenOffline, Ex.Login);
	InitializeExchange(*Spec, Ex, Sender, SourceFile, SourceLine);

	FVaRestRequestHandle Handle(Created.ToSharedRef());
	if (IsInGameThread())
	{
		Ex.State->Enter(Created.ToSharedRef());
	}
	else
	{
		// Spec 1: "A request may be sent from any thread; it is marshalled to the game thread before entering the pipeline".
		// The exchange is moved in, never copied (review I-1): were the game thread to run the whole request before this
		// function returns, a reference kept here would be the last. Ex is not touched after the Launch. Review N-3: the
		// builder's configuration goes along -- one the game thread replaced since may hold its last reference, and it
		// then dies with this task's body on the game thread (TaskPrivate.h:871-877), not here.
		UE::Tasks::Launch(TEXT("VaRest.Enter"), [Moved = MoveTemp(Created), Built = MoveTemp(Spec->ConfigAtBuild)]
		{
			const FVaRestExchangeRef Entering = Moved.ToSharedRef();
			Internals(*Entering).State->Enter(Entering);
		}, UE::Tasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
	}
	return Handle;
}

FVaRestRequestHandle VaRest::Http::SendRequest(TUniquePtr<FRequestSpec>&& Spec, const char* SourceFile, uint32 SourceLine)
{
	return FRequestSpecAccess::Send(MoveTemp(Spec), SourceFile, SourceLine);
}

FVaRestRequestHandle::FVaRestRequestHandle(const FVaRestExchangeRef& InExchange)
	: Exchange(InExchange)
	, Id(InExchange->GetRequestId())
{
}

bool FVaRestRequestHandle::IsActive() const
{
	const TSharedPtr<FVaRestExchange, ESPMode::ThreadSafe> Pinned = Exchange.Pin();
	if (!Pinned.IsValid() || Pinned->IsDone()) return false;
    const auto Admission = VaRest::Http::Internals(*Pinned).QueueAdmission.load(std::memory_order_acquire);
    return Admission != VaRest::Http::EQueueAdmission::Committing && Admission != VaRest::Http::EQueueAdmission::Finished;
}

void FVaRestRequestHandle::Cancel() const
{
	TSharedPtr<FVaRestExchange, ESPMode::ThreadSafe> Pinned = Exchange.Pin();
	if (!Pinned.IsValid() || Pinned->IsDone())
	{
		return;
	}
    if (!VaRest::Http::AcceptUserCancel(VaRest::Http::Internals(*Pinned))) return;
	if (VaRest::Http::Internals(*Pinned).Managed.IsValid())
	{
		auto& Ex = VaRest::Http::Internals(*Pinned);
		Ex.bCancelRequested = true; // any-thread immediate effect, including a finalizer already selected elsewhere
		Ex.PersistenceAbort->store(true, std::memory_order_relaxed);
		if (Ex.Managed.Control->IsStopped())
			return;
		if (const auto Completion = Ex.NativeCompletion.Pin()) // immutable weak native field; never read/move affine State here
		{
			if (IsInGameThread())
				Completion->CancelOnGT();
			else
				Completion->QueueCancel();
		}
		return; // expired selected access still leaves the actual decode/completion's atomic cancellation input set
	}
	if (IsInGameThread())
	{
		VaRest::Http::Internals(*Pinned).State->Cancel(Pinned.ToSharedRef(), EVaRestCancelReason::User);
		return;
	}
	// Any thread: the flag now (a decode in flight sees it), the rest where the control plane lives (spec 1). The pin is
	// moved into the task, so this thread never drops the last reference (review I-1).
	VaRest::Http::Internals(*Pinned).bCancelRequested = true;
	VaRest::Http::Internals(*Pinned).PersistenceAbort->store(true, std::memory_order_relaxed);
	UE::Tasks::Launch(TEXT("VaRest.Cancel"), [Target = MoveTemp(Pinned)] {
		// Managed anchor reclamation detaches affine State on GTK. A previously posted GTK task sees the final atomic first.
		if (!Target->IsDone())
			VaRest::Http::Internals(*Target).State->Cancel(Target.ToSharedRef(), EVaRestCancelReason::User);
	},
		UE::Tasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
}

VaRest::Http::FClientConfig VaRest::Http::FClientAccess::InitialConfig(FStringView BaseUrl)
{
	checkf(IsInGameThread(), TEXT("FVaRestClient::Make runs on the game thread"));
	const UVaRestHttpSettings* Settings = GetDefault<UVaRestHttpSettings>();
	VaRest::Http::FClientConfig Initial;
	Initial.BaseUrl = FString(BaseUrl.TrimStartAndEnd());
	// No DisplayName: until WithName, the client is named by its base URL, whichever one it has then (IN-8)
	Initial.LogLevel = Settings->LogLevel;
	Initial.MaxConcurrent = FMath::Max(1, Settings->MaxConcurrent);
	Initial.Timeout = FMath::Max(0.f, Settings->Timeout);
	Initial.ActivityTimeout = FMath::Max(0.f, Settings->ActivityTimeout);
	Initial.MaxJsonBytes = FMath::Max<int64>(0, Settings->MaxJsonBytes);
	VaRest::Http::AppendRedactKeys(Initial.RedactedKeys, Settings->RedactedKeys);
	Initial.Transport = VaRest::Http::GetDefaultTransport();
	Initial.Clock = FVaRestRealClock::Get();
	Initial.Connectivity = FVaRestConnectivity::GetDefault();
	const bool bCacheRoot = VaRest::Http::ClientPrivate::NormalizeStorageRoot(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("VaRest/Cache")), Initial.CacheRoot);
	const bool bQueueRoot = VaRest::Http::ClientPrivate::NormalizeStorageRoot(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("VaRest/Queue")), Initial.QueueRoot);
	if (!bCacheRoot || !bQueueRoot) Initial.StorageConfigError = TEXT("invalid persistence directory");
	VaRest::Http::ClientPrivate::WarnIfFragment(Initial.BaseUrl);
	return Initial;
}

FVaRestClient FVaRestClient::Make(FStringView BaseUrl)
{
	return VaRest::Http::FClientAccess::Create(VaRest::Http::FClientAccess::InitialConfig(BaseUrl));
}

bool VaRest::Http::FClientAccess::ConfigureStorageRoots(FClientConfig& Config,FStringView CacheRoot,FStringView QueueRoot)
{
	check(IsInGameThread());
	if (CacheRoot.IsEmpty() || QueueRoot.IsEmpty()) { Config.StorageConfigError=TEXT("invalid persistence directory"); return false; }
	const auto Resolve=[](FStringView Root) {
		const FString Text(Root);
		return FPaths::IsRelative(Text) ? FPaths::Combine(FPaths::ProjectSavedDir(),Text) : Text;
	};
	const bool bCache=ClientPrivate::NormalizeStorageRoot(Resolve(CacheRoot),Config.CacheRoot);
	const bool bQueue=ClientPrivate::NormalizeStorageRoot(Resolve(QueueRoot),Config.QueueRoot);
	if (!bCache || !bQueue) Config.StorageConfigError=TEXT("invalid persistence directory");
	else Config.StorageConfigError.Reset();
	return bCache && bQueue;
}

uint64 FVaRestClient::GetId() const
{
	return State.IsValid() ? State->GetClientId() : 0;
}

uint64 FVaRestClient::GetScopeId() const
{
	return State.IsValid() ? State->GetScopeId() : FVaRestTrace::ProcessScopeId;
}

TSharedPtr<FVaRestConnectivity, ESPMode::ThreadSafe> FVaRestClient::GetConnectivity() const
{
	return State ? State->GetConfig()->Connectivity : nullptr;
}

FString FVaRestClient::GetBaseUrl() const
{
	return State.IsValid() ? State->GetConfig()->BaseUrl : FString();
}

int32 FVaRestClient::GetInFlightCount() const
{
	check(IsInGameThread());
	return State.IsValid() ? State->NumInFlight() : 0;
}

void FVaRestClient::CancelAll(FName InTag)
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->CancelAll(InTag, EVaRestCancelReason::User);
	}
}

FVaRestClient& FVaRestClient::WithName(FStringView DisplayName)
{
	if (State.IsValid())
	{
		State->EditConfig([DisplayName](VaRest::Http::FClientConfig& Edited) { Edited.DisplayName = FString(DisplayName); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithBaseUrl(FStringView BaseUrl)
{
	if (State.IsValid())
	{
		VaRest::Http::ClientPrivate::WarnIfFragment(FString(BaseUrl.TrimStartAndEnd()));
		State->EditConfig([BaseUrl](VaRest::Http::FClientConfig& Edited) { Edited.BaseUrl = FString(BaseUrl.TrimStartAndEnd()); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithHeader(FStringView Name, FStringView Value)
{
	if (!VaRest::Http::IsValidHeaderName(Name) || !VaRest::Http::IsValidHeaderValue(Value))
	{
		// Decision 11; no request to fail here, so the header is refused and the error logged
		UE_LOGF(LogVaRestHttp, Error, "VaRest: invalid default header \"%ls\" (not a token, or the value holds a control character); not set",
			*VaRest::Http::EscapeForLog(Name));
		return *this;
	}
	if (State.IsValid())
	{
		State->EditConfig([Name, Value](VaRest::Http::FClientConfig& Edited) { Edited.DefaultHeaders.Set(Name, Value); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithoutHeader(FStringView Name)
{
	if (State.IsValid())
	{
		State->EditConfig([Name](VaRest::Http::FClientConfig& Edited) { Edited.DefaultHeaders.Remove(Name); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithNaming(EVaRestJsonNaming Naming)
{
	if (State.IsValid())
	{
		State->EditConfig([Naming](VaRest::Http::FClientConfig& Edited) { Edited.Naming = Naming; });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithStrictDecode(bool bStrict)
{
	if (State.IsValid())
		State->EditConfig([bStrict](VaRest::Http::FClientConfig& Config) { Config.bStrictDecode = bStrict; });
	return *this;
}

FVaRestClient& FVaRestClient::WithJsonContentType(FStringView ContentType)
{
	bool bControl = false;
	for (const TCHAR Character : ContentType)
		bControl |= Character < 0x20 || Character == 0x7f;
	if (bControl || !VaRest::Http::IsValidMediaType(ContentType) || !VaRest::Http::IsJsonContentType(ContentType))
	{
		UE_LOGF(LogVaRestHttp, Error, "VaRest: invalid JSON media type; the default was not changed");
		return *this;
	}
	if (State.IsValid())
		State->EditConfig([ContentType](VaRest::Http::FClientConfig& Config) { Config.JsonContentType = FString(ContentType); });
	return *this;
}

FVaRestClient& FVaRestClient::WithJsonRules(TSharedPtr<const FVaRestJsonRuleSnapshot, ESPMode::ThreadSafe> Rules)
{
	if (State.IsValid())
		State->EditConfig([Rules = MoveTemp(Rules)](VaRest::Http::FClientConfig& Config) { Config.JsonRules = Rules; });
	return *this;
}

FVaRestClient& FVaRestClient::WithTransport(TSharedRef<IVaRestTransport, ESPMode::ThreadSafe> Transport)
{
	if (State.IsValid())
	{
		State->EditConfig([&Transport](VaRest::Http::FClientConfig& Edited) { Edited.Transport = Transport; });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithClock(TSharedRef<IVaRestClock, ESPMode::ThreadSafe> Clock)
{
	if (State.IsValid())
	{
		State->SetClock(Clock);
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithRandomSeed(int32 Seed)
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->GetRandom().Initialize(Seed);
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithCache(const FVaRestCachePolicy& Policy)
{
    if (State.IsValid()) State->EditConfig([Policy](VaRest::Http::FClientConfig& Edited)
    {
        Edited.Cache = Policy;
        Edited.CacheConfigError = VaRest::Http::IsValidCachePolicy(Policy) ? FString() : FString(TEXT("invalid cache policy"));
    });
    return *this;
}
void FVaRestClient::ClearCache()
{
    LLM_SCOPE_BYTAG(VaRest);
    if (State.IsValid()) State->ClearCacheState();
}

FVaRestClient& FVaRestClient::WithRetry(const FVaRestRetryPolicy& Policy)
{
	if (State.IsValid())
	{
		State->EditConfig([&Policy](VaRest::Http::FClientConfig& Edited) { Edited.Retry = Policy; });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithEnvelope(const FVaRestEnvelope& InEnvelope)
{
	if (State.IsValid())
	{
		// One immutable copy, shared by every request that snapshots this configuration and read on their decode tasks
		TSharedRef<const FVaRestEnvelope, ESPMode::ThreadSafe> Shared = MakeShared<const FVaRestEnvelope, ESPMode::ThreadSafe>(InEnvelope);
		State->EditConfig([&Shared](VaRest::Http::FClientConfig& Edited) { Edited.Envelope = Shared; });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithoutEnvelope()
{
	if (State.IsValid())
	{
		State->EditConfig([](VaRest::Http::FClientConfig& Edited) { Edited.Envelope.Reset(); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithMaxResponseBytes(int64 Bytes)
{
	if (State) State->EditConfig([Bytes](VaRest::Http::FClientConfig& Config) { Config.MaxResponseBytes = FMath::Max<int64>(0, Bytes); });
	return *this;
}

FVaRestClient& FVaRestClient::WithMaxJsonBytes(int64 Bytes)
{
	if (State.IsValid())
	{
		State->EditConfig([Bytes](VaRest::Http::FClientConfig& Edited) { Edited.MaxJsonBytes = FMath::Max<int64>(0, Bytes); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithMaxConcurrent(int32 MaxConcurrent)
{
	if (State.IsValid())
	{
		State->EditConfig([MaxConcurrent](VaRest::Http::FClientConfig& Edited) { Edited.MaxConcurrent = FMath::Max(1, MaxConcurrent); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithTimeout(float Total, float Activity)
{
	if (State.IsValid())
	{
		State->EditConfig([Total, Activity](VaRest::Http::FClientConfig& Edited)
		{
			Edited.Timeout = FMath::Max(0.f, Total);
			Edited.ActivityTimeout = FMath::Max(0.f, Activity);
		});
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithLogLevel(EVaRestLogLevel Level)
{
	if (State.IsValid())
	{
		State->EditConfig([Level](VaRest::Http::FClientConfig& Edited) { Edited.LogLevel = Level; });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithRedactedKeys(TConstArrayView<FString> Keys)
{
	if (State.IsValid())
	{
		State->EditConfig([Keys](VaRest::Http::FClientConfig& Edited) { VaRest::Http::AppendRedactKeys(Edited.RedactedKeys, Keys); });
	}
	return *this;
}

void FVaRestClient::SetSecretValue(FName Slot, const FString& Value)
{
	if (State.IsValid())
	{
		State->SetSecret(Slot, Value);
	}
}

void FVaRestClient::ClearSecretValues()
{
	if (State.IsValid())
	{
		State->ClearSecrets();
	}
}

TSharedRef<const FVaRestRedactor, ESPMode::ThreadSafe> FVaRestClient::GetRedactor() const
{
	check(IsInGameThread());
	// The published one, as every line about the client's requests starts from (FClientState::GetRedactor); an empty client
	// has none to give, and a fresh one with nothing in it redacts what the default rules do
	return State.IsValid() ? State->GetRedactor() : MakeShared<const FVaRestRedactor, ESPMode::ThreadSafe>();
}

bool FVaRestClient::SetBearerToken(FStringView AccessToken, bool bSameIdentity)
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		return false;
	}
	if (AccessToken.IsEmpty())
	{
		ClearSession();
		return true;
	}
	if (!VaRest::Http::IsValidHeaderValue(AccessToken))
	{
		// The token is not in the line: it is a secret, and the reason is enough
		UE_LOGF(LogVaRestHttp, Error, "VaRest: SetBearerToken: the token holds CR, LF, NUL or another control character; not set");
		return false;
	}
	// Concurrency review C-1: every session change goes through RunSessionChange, which keeps the state alive past a
	// listener that drops this client; nothing below touches this object after it returns
	const FString Token(AccessToken);
	State->RunSessionChange([&Token, bSameIdentity](VaRest::Http::FClientState& Target) { Target.SetTokensByGame(Token, nullptr, 0.0, 0.0, bSameIdentity); });
	return true;
}

bool FVaRestClient::SetSession(FStringView AccessToken, FStringView RefreshToken, double ExpiresInSeconds, bool bSameIdentity)
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		return false;
	}
	if (!VaRest::Http::IsValidHeaderValue(AccessToken) || !VaRest::Http::IsValidHeaderValue(RefreshToken))
	{
		UE_LOGF(LogVaRestHttp, Error, "VaRest: SetSession: a token holds CR, LF, NUL or another control character; not set");
		return false;
	}
	if (AccessToken.IsEmpty() && RefreshToken.IsEmpty())
	{
		// Review M-4: as SetBearerToken(""). A session with no token is a logout, not another identity's login: W5's socket
		// manager would restart its sockets on Replaced with nothing to send.
		ClearSession();
		return true;
	}
	const FString Access(AccessToken);
	const FString Refresh(RefreshToken);
	State->RunSessionChange([&Access, &Refresh, ExpiresInSeconds, bSameIdentity](VaRest::Http::FClientState& Target)
	{
		// A login response's expires_in: the token's whole lifetime (re-review N-10)
		Target.SetTokensByGame(Access, &Refresh, ExpiresInSeconds, ExpiresInSeconds, bSameIdentity);
	});
	return true;
}

void FVaRestClient::SetSessionHeader(FStringView Name, FStringView Value)
{
	check(IsInGameThread());
	if (!VaRest::Http::IsValidHeaderName(Name))
	{
		UE_LOGF(LogVaRestHttp, Error, "VaRest: SetSessionHeader: the name is not a token (\"%ls\"); not set", *VaRest::Http::EscapeForLog(Name));
		return;
	}
	if (!VaRest::Http::IsValidHeaderValue(Value))
	{
		UE_LOGF(LogVaRestHttp, Error, "VaRest: SetSessionHeader: the value of \"%ls\" holds a control character; not set", *VaRest::Http::EscapeForLog(Name));
		return;
	}
	if (State.IsValid())
	{
		State->RunSessionChange([Name, Value](VaRest::Http::FClientState& Target) { Target.SetSessionHeader(Name, Value); });
	}
}

void FVaRestClient::RemoveSessionHeader(FStringView Name)
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->RunSessionChange([Name](VaRest::Http::FClientState& Target) { Target.RemoveSessionHeader(Name); });
	}
}

void FVaRestClient::ClearSession()
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->RunSessionChange([](VaRest::Http::FClientState& Target) { Target.ClearSession(); });
	}
}

FVaRestSessionData FVaRestClient::GetSession() const
{
	check(IsInGameThread());
	return State.IsValid() ? State->GetSessionData() : FVaRestSessionData();
}

FString FVaRestClient::ExportSession() const
{
	check(IsInGameThread());
	return State.IsValid() ? State->ExportSession() : FString();
}

bool FVaRestClient::ImportSession(FStringView Json, bool bSameIdentity)
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		return false;
	}
	// Concurrency review C-1: a change like any other, through the one door. By reference: RunSessionChange runs it
	// synchronously (VaRestSession.cpp RunSessionChange), nothing outlives this frame.
	bool bImported = false;
	State->RunSessionChange([Json, bSameIdentity, &bImported](VaRest::Http::FClientState& Target) { bImported = Target.ImportSession(Json, bSameIdentity); });
	return bImported;
}

void FVaRestClient::NotifySessionExpired()
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->RunSessionChange([](VaRest::Http::FClientState& Target) { Target.ExpireSession(0, TEXT("NotifySessionExpired")); });
	}
}

FVaRestSessionChangedEvent& FVaRestClient::OnSessionChanged()
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		// Leaked, like every singleton here (review I-4)
		static FVaRestSessionChangedEvent* const Never = new FVaRestSessionChangedEvent();
		return *Never;
	}
	return State->OnSessionChanged();
}

FVaRestSessionExpiredEvent& FVaRestClient::OnSessionExpired()
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		static FVaRestSessionExpiredEvent* const Never = new FVaRestSessionExpiredEvent();
		return *Never;
	}
	return State->OnSessionExpired();
}

FVaRestClient& FVaRestClient::WithAuth(TSharedRef<IVaRestAuth, ESPMode::ThreadSafe> InAuth)
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->SetAuth(InAuth);
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithoutAuth()
{
	check(IsInGameThread());
	if (State.IsValid())
	{
		State->SetAuth(nullptr);
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithBearer(FStringView InToken)
{
	WithAuth(FVaRestAuth::Bearer());
	SetBearerToken(InToken);
	return *this;
}

bool FVaRestClient::ApplyAuth(FVaRestHeaders& OutHeaders, TArray<TPair<FString, FString>>& OutQuery, FString* OutConfigError) const
{
	check(IsInGameThread());
	if (OutConfigError)
	{
		// Review M-5: a reused string never reads stale on the paths that leave it alone
		OutConfigError->Reset();
	}
	const auto HeldState=State;
	if (!HeldState.IsValid())
	{
		return true;
	}
	// Held for the call: an auth's Apply is game code, and a WithAuth() it made would otherwise release the auth under it
	const auto IsClosed=[&] { return HeldState->ManagedAdmissionIsClosed() || VaRest::Http::FClientState::IsShuttingDown(); };
	if (IsClosed()) { if (OutConfigError) *OutConfigError=TEXT("LifecycleClosed"); return false; }
	const TSharedRef<const VaRest::Http::FClientConfig, ESPMode::ThreadSafe> Current = HeldState->GetConfig();
	const IVaRestAuth* Auth = Current->Auth.Get();
	if (Auth)
	{
		// Ruling Q7 for sockets (spec review C-1): a typo is Kind=Config there too, not a login screen
		const FString Invalid = Auth->GetConfigError();
		if (IsClosed()) { if (OutConfigError) *OutConfigError=TEXT("LifecycleClosed"); return false; }
		if (!Invalid.IsEmpty())
		{
			if (OutConfigError)
			{
				// Review M-1: a custom auth's text may hold a secret; the socket shows it to the game (W5's Kind=Config)
				*OutConfigError = Current->Redactor->ScrubText(Invalid);
			}
			return false;
		}
	}
	const FVaRestSessionData Session=HeldState->GetSessionData();
	FVaRestAuthTarget Target(OutHeaders, OutQuery, Session);
	const bool bApplied=VaRest::Http::ApplyCredentials(Auth,Target);
	if (IsClosed()) { if (OutConfigError) *OutConfigError=TEXT("LifecycleClosed"); return false; }
	if (!Target.ConfigError.IsEmpty())
	{
		if (OutConfigError) *OutConfigError=Current->Redactor->ScrubText(Target.ConfigError);
		return false;
	}
	return bApplied;
}

bool FVaRestClient::NeedsAuthRefresh() const
{
	check(IsInGameThread());
	if (!State.IsValid())
	{
		return false;
	}
	// Held for the call: CanRefresh and NeedsRefresh are game code, and the configuration may be replaced under them
	const TSharedRef<const VaRest::Http::FClientConfig, ESPMode::ThreadSafe> Current = State->GetConfig();
	const FVaRestSessionData& Data = State->GetSessionData();
	// M4a final review B5: a misconfigured auth's session is never due (CanRefreshNow)
	return Current->Auth.IsValid() && VaRest::Http::CanRefreshNow(*Current->Auth, Data) && Current->Auth->NeedsRefresh(Data, Current->Clock->Now());
}

void FVaRestClient::RefreshAuth(TUniqueFunction<void(EVaRestAuthRefreshOutcome Outcome, EVaRestErrorKind FailedKind)>&& OnDone)
{
	check(IsInGameThread());
	// Held for the call: the auth's Refresh runs code that is not VaRest's (concurrency review C-1's rule), and it may drop
	// this client
	const TSharedPtr<VaRest::Http::FClientState, ESPMode::ThreadSafe> Pinned = State;
	if (Pinned && Pinned->GetManagedLifetime().IsValid() &&
		(Pinned->GetManagedLifetime().Control->IsStopped() || Pinned->GetManagedLifetime().Gate->IsClosed())) return;
	const TSharedPtr<IVaRestAuth, ESPMode::ThreadSafe> Auth = Pinned.IsValid() ? Pinned->GetConfig()->Auth : nullptr;
	const auto Wait = [](TUniqueFunction<void(EVaRestAuthRefreshOutcome, EVaRestErrorKind)>&& Into) -> VaRest::Http::FRefreshWaiter
	{
		return [Done = MoveTemp(Into)](const VaRest::Http::FRefreshEnded& End) mutable
		{
			if (!Done)
			{
				return;
			}
			switch (End.End)
			{
			case VaRest::Http::ERefreshEnd::Ready:
				Done(EVaRestAuthRefreshOutcome::Refreshed, EVaRestErrorKind::None);
				break;
			case VaRest::Http::ERefreshEnd::Failed:
				Done(EVaRestAuthRefreshOutcome::Failed, End.Kind);
				break;
			case VaRest::Http::ERefreshEnd::Unavailable:
				Done(EVaRestAuthRefreshOutcome::Unavailable,EVaRestErrorKind::None);
				break;
			default:
				// Rejected, or the game cleared or expired the session meanwhile: it is gone either way
				Done(EVaRestAuthRefreshOutcome::Rejected, EVaRestErrorKind::None);
				break;
			}
		};
	};
	if (Pinned && Pinned->GetManagedLifetime().IsValid())
	{
		Pinned->RefreshManagedExternal(Wait(MoveTemp(OnDone)));
		return;
	}
	if (Pinned.IsValid() && Pinned->IsRefreshing())
	{
		// Task 17 review M-8 (ruled): a refresh in flight is waited for whatever the current auth is -- one replaced since by
		// an auth that cannot refresh, or none (WithAuth does not end a refresh, Task 16 review M-5): the refresh exists and
		// its end applies to the session, as the parked requests' does (the auth gate parks every request while one runs)
		Pinned->JoinRefreshInFlight(Pinned->NewWaiterId(), Wait(MoveTemp(OnDone)),VaRest::Http::ERefreshWaiterKind::External);
		return;
	}
	if (!Auth.IsValid() || !VaRest::Http::CanRefreshNow(*Auth, Pinned->GetSessionData()))
	{
		if (Pinned && Pinned->ManagedAdmissionIsClosed()) return;
		// No refresh to wait for and none can start, said from a later task (decision 3). M4a final review B-I-1 (ruling):
		// two answers that ruling Q7 keeps apart. A misconfigured auth is the configuration's (Failed, Config). No auth, or one
		// that cannot refresh this session (no refresh token, a Bearer), is Unavailable: the 401 that asked is the answer, as
		// the auth gate answers an HTTP 401 it cannot refresh (VaRestAuthGate.cpp:307-312) -- not Config, which would show a
		// refused token as a typo (WebSocket spec 3.3).
		if (VaRest::Http::FClientState::IsShuttingDown())
		{
			// M4a final review B7 (review B m-7): at engine exit no callback runs (decision 2), as the refresh's own waiters and
			// the auth's answer are dropped then (VaRestSession.cpp:45-48, :103-107): OnDone goes here, uncalled, on the game
			// thread, and nothing is launched into a task system that may be going
			return;
		}
		const bool bMisconfigured = Auth.IsValid() && !Auth->GetConfigError().IsEmpty();
		const auto Native=Pinned ? Pinned->GetManagedLifetime() : VaRest::Http::FNativeClientRegistration();
		if (Native.IsValid() && (Native.Control->IsStopped() || Native.Gate->IsClosed())) return;
		UE::Tasks::Launch(TEXT("VaRest.RefreshAuth"), [Answer = MoveTemp(OnDone), bMisconfigured, Native]() mutable
		{
			if (Native.IsValid() && (Native.Control->IsStopped() || Native.Gate->IsClosed())) return;
			if (Answer)
			{
				Answer(bMisconfigured ? EVaRestAuthRefreshOutcome::Failed : EVaRestAuthRefreshOutcome::Unavailable,
					bMisconfigured ? EVaRestErrorKind::Config : EVaRestErrorKind::None);
			}
		}, UE::Tasks::ETaskPriority::Normal, UE::Tasks::EExtendedTaskPriority::GameThreadNormalPri);
		return;
	}
	// Not proactive (M4a final review B6): the core cannot tell a socket's 401 from its due expiry, so a request parked behind
	// this refresh keeps spec 4.2's rule when it fails
	Pinned->JoinRefresh(Pinned->NewWaiterId(), Auth.ToSharedRef(), 0, /*bProactive*/ false, Wait(MoveTemp(OnDone)),VaRest::Http::ERefreshWaiterKind::External);
}

FVaRestClient& FVaRestClient::Use(FVaRestStageRef Stage, EVaRestStageSlot Slot)
{
	if (State.IsValid())
	{
		State->EditConfig([&Stage, Slot](VaRest::Http::FClientConfig& Edited) { Edited.CustomStages.Emplace(Stage, Slot); });
	}
	return *this;
}

FVaRestClient& FVaRestClient::WithConnectivity(TSharedRef<FVaRestConnectivity, ESPMode::ThreadSafe> Connectivity)
{
    check(IsInGameThread());
    if (State.IsValid())
    {
        const auto Keep = State;
        Keep->GetConfig()->Connectivity->UnregisterProbe(Keep->GetClientId());
        Keep->EditConfig([&](VaRest::Http::FClientConfig& Edited) { Edited.Connectivity = Connectivity; });
        Keep->AttachConnectivity();
    }
    return *this;
}
FVaRestClient& FVaRestClient::WithHealthUrl(FStringView Url)
{
    check(IsInGameThread());
    if (State.IsValid()) State->EditConfig([Url](VaRest::Http::FClientConfig& Edited) { Edited.HealthUrl = FString(Url); });
    return *this;
}
FVaRestClient& FVaRestClient::WithStorageDirectories(FStringView CacheRoot, FStringView QueueRoot)
{
    check(IsInGameThread());
    if (!State.IsValid()) return *this;
    FString Cache;
    FString Queue;
    const bool bValid = VaRest::Http::ClientPrivate::NormalizeStorageRoot(CacheRoot, Cache)
        && VaRest::Http::ClientPrivate::NormalizeStorageRoot(QueueRoot, Queue);
    State->EditConfig([&](VaRest::Http::FClientConfig& Edited)
    {
        Edited.StorageConfigError = bValid ? FString() : FString(TEXT("invalid persistence directory"));
        if (bValid) { Edited.CacheRoot = Cache; Edited.QueueRoot = Queue; }
    });
    return *this;
}
FVaRestRequestHandle VaRest::Http::FRequestSpecAccess::SendProbe(
    const TSharedRef<FClientState, ESPMode::ThreadSafe>& State, FStringView Url, TUniqueFunction<void()>&& Done,FVaRestProbeToken Token)
{
    TUniquePtr<FRequestSpec> Spec(new FRequestSpec(State, TEXT("HEAD"), Url));
    Spec->AuthMode = EVaRestAuthMode::None;
    // Bound the limiter wait as well as the physical HEAD; no retries are enabled.
    Spec->Retry = FVaRestRetryPolicy::Disabled().WithDeadline(10.f);
    Spec->Timeout = 10.f;
    Spec->bConnectivityProbe = true;
	if (Token.IsValid() && State->GetManagedLifetime().IsValid())
	{
		const TWeakPtr<FVaRestConnectivity,ESPMode::ThreadSafe> Connectivity(State->GetConfig()->Connectivity);
		Spec->InternalTerminalObserver=[Connectivity,Token](const FFinish&,const TArray<uint8>&)
		{ if (const auto Scope=Connectivity.Pin()) Scope->CompleteOwnedProbe(Token); };
	}
    auto Handler = MakeUnique<TResultHandler<void>>();
    Handler->OnComplete = [Callback = MoveTemp(Done)](const TVaRestResult<void>&) { Callback(); };
    Spec->Handler = MoveTemp(Handler);
    return Send(MoveTemp(Spec), __FILE__, __LINE__);
}

FVaRestClient& FVaRestClient::WithOfflineQueue(FStringView Name,const FVaRestOfflinePolicy& Policy)
{
    check(IsInGameThread());
    if (State.IsValid())
    {
        State->EventSenderTags.Capture();
        const FString OwnedName(Name);
        State->EditConfig([&](VaRest::Http::FClientConfig& Config){ Config.QueueName=OwnedName; Config.OfflinePolicy=Policy; });
    }
    return *this;
}
bool FVaRestClient::ActivateOfflineQueue(FString& Error)
{
	check(IsInGameThread());
	const auto Owner = State;
	if (!Owner || !Owner->GetManagedLifetime().IsValid()) { Error = TEXT("HubClientRequired"); return false; }
	return Owner->ActivateManagedQueue(Error);
}

bool FVaRestClient::PauseOfflineQueue(FString& Error, FVaRestQueuePause* OutPause)
{
	if (OutPause) *OutPause = {};
	check(IsInGameThread());
	const auto Owner = State;
	if (!Owner || !Owner->GetManagedLifetime().IsValid()) { Error = TEXT("HubClientRequired"); return false; }
	const auto Binding = Owner->GetConfig()->QueueBinding;
	if (OutPause && Binding)
		Binding->Pause = MakeShared<std::atomic<EVaRestQueuePause>, ESPMode::ThreadSafe>(EVaRestQueuePause::Pending);
	if (!Owner->PauseManagedQueue(Error))
	{
		if (OutPause && Binding) Binding->Pause.Reset();
		return false;
	}
	if (OutPause && Binding) OutPause->State = Binding->Pause;
	return true;
}

int32 FVaRestClient::GetQueuedCount() const
{
	check(IsInGameThread());if (!State.IsValid()) return 0;
	const auto& Native=State->GetManagedLifetime();
	if (Native.IsValid() && (Native.Control->IsStopped() || Native.Gate->IsClosed())) return 0;
	const auto Current=State->GetConfig();
	if (Current->QueueBinding && !Current->QueueBinding->AllowsEnqueue()) return 0;
	return Current->RegisteredQueue.IsValid() ? Current->RegisteredQueue->Count() : 0;
}
bool FVaRestClient::FlushQueue(TUniqueFunction<void(bool)>&& Done)
{
    check(IsInGameThread());
    if (!State.IsValid()) return false;
	const auto& Native=State->GetManagedLifetime();
	if (Native.IsValid() && (Native.Control->IsStopped() || Native.Gate->IsClosed())) return false;
    const auto Current=State->GetConfig();
	if (Current->QueueBinding && !Current->QueueBinding->AllowsEnqueue()) return false;
    if (!Current->QueueConfigError.IsEmpty() || !Current->RegisteredQueue.IsValid()) return false;
    const TWeakPtr<VaRest::Http::FClientState,ESPMode::ThreadSafe> Weak(State);
	const auto Binding=Native.IsValid() ? Current->QueueBinding : nullptr;
    return Current->RegisteredQueue->Flush([Weak,Binding,Callback=MoveTemp(Done)](bool bOk) mutable
    {
		const auto Owner=Weak.Pin();
        if (Owner && !Owner->ManagedAdmissionIsClosed() && (!Binding || Binding->AllowsEnqueue()) &&
			!VaRest::Http::FClientState::IsShuttingDown() && Callback) Callback(bOk);
    },Binding);
}
FVaRestQueuedResultEvent& FVaRestClient::OnQueuedResult()
{ check(IsInGameThread()); check(State.IsValid()); return State->QueuedResult; }

FVaRestRequestHandle VaRest::Http::FRequestSpecAccess::SendQueued(
    const TSharedRef<FClientState,ESPMode::ThreadSafe>& State, const FQueueItem& Item, bool bProbe,
    TUniqueFunction<void(const TVaRestResult<TArray<uint8>>&)>&& Done,FName TerminalDetail,
	TSharedPtr<FQueueReplayOperation,ESPMode::ThreadSafe> Replay)
{
    check(IsInGameThread());
    TUniquePtr<FRequestSpec> Spec(new FRequestSpec(State, Item.Verb, Item.Url));
    Spec->QueueTerminalDetail=TerminalDetail;
	Spec->QueueReplay=MoveTemp(Replay);
    Spec->Headers = Item.Headers;
    Spec->Body = Item.Body;
    Spec->AuthMode = Item.AuthMode;
    Spec->bIdempotent = Item.bIdempotent;
    Spec->bKeepBody = true;
    Spec->Tag = Item.Tag.IsEmpty() ? NAME_None : FName(*Item.Tag);
    Spec->Endpoint = Item.Endpoint.IsEmpty() ? NAME_None : FName(*Item.Endpoint);
    Spec->bQueueWhenOffline = false;
    Spec->Cache = FVaRestCachePolicy();
    Spec->bConnectivityProbe = bProbe;
    Spec->QueueReplayOf.QueueId = Item.QueueId;
    Spec->QueueReplayOf.OriginalRequestId = Item.OriginalRun == QueueRunId() ? Item.OriginalRequestId : 0;
    Spec->ReplayIdentityScope = Item.Scope;
    auto Handler = MakeUnique<TResultHandler<TArray<uint8>>>();
    Handler->OnComplete = MoveTemp(Done);
    Spec->Handler = MoveTemp(Handler);
    return Send(MoveTemp(Spec), __FILE__, __LINE__);
}

FGuid VaRest::Http::OperationIdentity(const FVaRestClient& Client)
{
	check(IsInGameThread());
	const auto State = FClientAccess::State(Client);
	if (!State) return {};
	if (State->ManagedAdmissionIsClosed()) return {};
	return State->GetSessionData().IdentityId;
}

FString VaRest::Http::OperationCacheScope(const FVaRestClient& Client, bool bRequired)
{
	check(IsInGameThread());
	const auto State = FClientAccess::State(Client);
	if (!State || !OperationIdentity(Client).IsValid()) return {};
	const auto Config = State->GetConfig();
	if (!Config->CustomStages.IsEmpty() || (bRequired && !Config->Auth)) return {};
	const auto Session = State->GetSessionData();
	const auto Mode = bRequired ? EVaRestAuthMode::Required : EVaRestAuthMode::IfAvailable;
	FString Identity;
	if (!RequestIdentityScope(*Config, Session, Mode, Config->DefaultHeaders, Identity, &State->GetManagedLifetime())) return {};
	auto Fields = CanonicalHeaders(Config->DefaultHeaders);
	Fields.Append({Identity, Session.IdentityId.ToString(), LexToString(Session.Generation), LexToString(State->GetCacheEpoch())});
	return HashFields(TEXT("VaRest/operation-scope/v1"), Fields);
}
