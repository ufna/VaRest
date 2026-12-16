// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "Modules/ModuleManager.h"
#include "RelayOperations.h"
#include "VaRestConnectivity.h"
#include "Containers/Ticker.h"
#include "Async/TaskGraphInterfaces.h"
#include "VerseString.h"
#include "VerseVM/VVMNativeFunction.h"
#include "VerseVM/VVMExecutionContext.h"

// Runs outside script transactions, before entering the VerseCmd event loop.
// Only this test host pumps the game thread. A game already owns that loop.
AUTORTFM_DISABLE static bool DispatchRelay(const FRelayOperations::FResult& Profile,
	const FRelayOperations::FResult& Retry, const FRelayOperations::FResult& Canceled)
{
	if (!IsInGameThread()) return false;
	fprintf(stderr, "VaRest profile %d/%d level %d retry %d/%d attempts %d slow %d\n",
		int(Profile.State), Profile.Status, Profile.Level, int(Retry.State), Retry.Status, Retry.Attempts, int(Canceled.State));
	fflush(stderr);
	auto Context = verse::FExecutionContext::GetActiveContext();
	TVerseFunction<int64(int64)> Echo(Context, UTF8TEXTVIEW("SolIdeDataSources"), UTF8TEXTVIEW("/user@localhost"), UTF8TEXTVIEW("(/user@localhost:)Echo(:int)"));
	TVerseFunction<bool(int64, int64, int64, const verse::string&, int64, bool, int64, int64, int64, int64)> Receive(
		Context, UTF8TEXTVIEW("SolIdeDataSources"), UTF8TEXTVIEW("/user@localhost"),
		UTF8TEXTVIEW("(/user@localhost:)Receive(:int,:int,:int,:[]char,:int,:logic,:int,:int,:int,:int)"));
	if (!Echo.IsValid() || !Receive.IsValid())
	{
		fprintf(stderr, "Echo = %d, Receive = %d\n", int(Echo.IsValid()), int(Receive.IsValid()));
		return false;
	}
	auto Value = Echo(Context, int64(42));
	fprintf(stderr, "VaRest Echo %lld\n", (long long)Value.Get(-1));
	auto Name = FStringToVerseString(Profile.DisplayName);
	auto Check = [&](int64 Level)
	{
		return Receive(Context, int64(Profile.State), int64(Profile.Status), int64(Profile.Attempts), Name,
			Level, Profile.bOnline, int64(Retry.State), int64(Retry.Status), int64(Retry.Attempts), int64(Canceled.State));
	};
	const bool Valid = Check(Profile.Level).Get(false);
	const bool Invalid = Check(0).Get(true);
	fprintf(stderr, "VaRest Verse valid=%d invalid=%d\n", int(Valid), int(Invalid));
	if (Value.Get(-1) != 42 || !Valid || Invalid) return false;
	fprintf(stderr, "VAREST_VERSE_LIVE PASS\n");
	return true;
}

AUTORTFM_DISABLE static bool ExecuteRelay()
{
	FModuleManager::Get().LoadModuleChecked<IModuleInterface>(TEXT("VaRestJson"));
	FModuleManager::Get().LoadModuleChecked<IModuleInterface>(TEXT("VaRestHttp"));
	auto Client = FVaRestClient::Make(TEXT("http://127.0.0.1:18772"));
	if (!Client.IsValid()) return false;
	Client.WithConnectivity(FVaRestConnectivity::Make(FVaRestRealClock::Get()));
	FRelayOperations Service(MoveTemp(Client));
	const int64 Slow = Service.CheckCancel();
	if (!Service.Cancel(Slow)) return false;
	const int64 First = Service.GetPlayerProfile(), Second = Service.CheckRetry();
	// Deliver once from a game-thread tick. A second owner is stopped while
	// work is outstanding. Its callback may not publish into this session.
	auto OldClient = FVaRestClient::Make(TEXT("http://127.0.0.1:18772"));
	OldClient.WithConnectivity(FVaRestConnectivity::Make(FVaRestRealClock::Get()));
	FRelayOperations PreviousSession(MoveTemp(OldClient));
	const auto Abandoned = PreviousSession.CheckCancel();
	PreviousSession.Stop();
	if (!Abandoned || PreviousSession.GetPlayerProfile() != 0) return false;

	int32 Deliveries = 0;
	bool Passed = false;
	auto& Ticker = FTSTicker::GetCoreTicker();
	auto Handle = Ticker.AddTicker(FTickerDelegate::CreateLambda([&](float)
	{
		const auto Profile = Service.Poll(First);
		const auto Retry = Service.Poll(Second);
		if (Profile.State == FRelayOperations::EState::Pending || Retry.State == FRelayOperations::EState::Pending)
			return true;
		++Deliveries;
		Passed = DispatchRelay(Profile, Retry, Service.Poll(Slow));
		return false;
	}));
	const double Deadline = FPlatformTime::Seconds() + 15;
	double Previous = FPlatformTime::Seconds();
	while (FPlatformTime::Seconds() < Deadline && !Deliveries)
	{
		FPlatformProcess::Sleep(0.005f);
		const double Now = FPlatformTime::Seconds();
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FTSTicker::GetCoreTicker().Tick(float(Now - Previous));
		Previous = Now;
	}
	FTSTicker::RemoveTicker(Handle);
	Service.Stop();
	Ticker.Tick(0.01f);
	if (!Passed || Deliveries != 1 || PreviousSession.Poll(Abandoned).State != FRelayOperations::EState::Unknown
		|| Service.Poll(First).State != FRelayOperations::EState::Unknown) return false;
	fprintf(stderr, "VAREST_VERSE_TICK PASS\n");
	return true;
}
