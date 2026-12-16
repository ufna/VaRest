// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#if WITH_DEV_AUTOMATION_TESTS

#include "VaRestHub.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestHubServicesTest, "VaRest.Http.Hub.Services",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FVaRestHubServicesTest::RunTest(const FString& Parameters)
{
	TStrongObjectPtr<UVaRestHub> Hub(NewObject<UVaRestHub>());
	FString Error, First, Second;
	if (!TestTrue(TEXT("native Hub starts"), Hub->InitializeOnGT(nullptr, true, Error)))
		return false;
	ON_SCOPE_EXIT
	{
		Hub->DeinitializeOnGT();
	};
	if (!TestTrue(TEXT("unique test profile"), Hub->SetStorageProfile(FGuid::NewGuid().ToString(), Error)))
		return false;
	auto Accounts = Hub->MakeClient(TEXT("https://accounts.test"));
	auto Scores = Hub->MakeClient(TEXT("https://scores.test"));
	if (!TestTrue(TEXT("both services admitted"), Accounts.IsValid() && Scores.IsValid()))
		return false;
	TestTrue(TEXT("same lifetime"), Accounts.GetScopeId() == Hub->GetScopeId() && Scores.GetScopeId() == Hub->GetScopeId());
	Accounts.GetConnectivity()->ReportOffline();
	TestTrue(TEXT("separate reachability"), !Accounts.GetConnectivity()->IsOnline() && Scores.GetConnectivity()->IsOnline());
	TestFalse(TEXT("anonymous queue refused"), Hub->MakeQueueName(TEXT("scores"), TEXT("prod"), TEXT(""), First, Error));
	if (!TestTrue(TEXT("queue account names are case-sensitive"),
			Hub->MakeQueueName(TEXT("scores"), TEXT("prod"), TEXT("A"), First, Error) && Hub->MakeQueueName(TEXT("scores"), TEXT("prod"), TEXT("a"), Second, Error) && !First.Equals(Second, ESearchCase::CaseSensitive)))
		return false;

	TestFalse(TEXT("no queue selected"), Scores.ActivateOfflineQueue(Error));
	Scores.WithCache(FVaRestCachePolicy::Memory()).WithOfflineQueue(First);
	TestTrue(TEXT("native activation"), Scores.ActivateOfflineQueue(Error) && Error.IsEmpty());
	FVaRestQueuePause Pause, Repeated;
	TestTrue(TEXT("pause before logout"), Scores.PauseOfflineQueue(Error, &Pause));
	TestTrue(TEXT("first pause owns a flush result"), Pause.GetResult() != EVaRestQueuePause::NoActiveQueue);
	TestTrue(TEXT("second pause is idle"), Scores.PauseOfflineQueue(Error, &Repeated) && Repeated.GetResult() == EVaRestQueuePause::NoActiveQueue);
	Hub->DeinitializeOnGT();
	TestFalse(TEXT("closed Hub cannot resume replay"), Scores.ActivateOfflineQueue(Error));
	return true;
}

#endif
