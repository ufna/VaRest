// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSimulation.h"
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "VaRestTransport.h"
#include "VaRestConnectivity.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestNetworkSimulationTest, "VaRest.Http.Editor.NetworkSimulation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVaRestNetworkSimulationTest::RunTest(const FString&)
{
	using E = EVaRestSimulation;
	const auto Before = VaRest::Simulation::Get();
	ON_SCOPE_EXIT { VaRest::Simulation::Set(Before); };
	VaRest::Simulation::Set(E::Normal);
	auto Connectivity = FVaRestConnectivity::Make(FVaRestRealClock::Get());
	const auto Transport = VaRest::Http::GetDefaultTransport();
	int32 Canceled = 0, Busy = 0, Offline = 0, Unexpected = 0;
	auto Request = [&]
	{
		FVaRestTransportRequest R;
		R.Verb = TEXT("GET");
		R.Url = TEXT("https://simulation.invalid/");
		return Transport->Start(MoveTemp(R), [&](FVaRestTransportResult&& Result)
		{
			if (Result.Failure == EVaRestTransportFailure::Canceled) ++Canceled;
			else if (Result.Status == 503) ++Busy;
			else if (Result.Failure == EVaRestTransportFailure::Connection) ++Offline;
			else ++Unexpected;
		});
	};
	VaRest::Simulation::Set(E::Slow);
	for (int32 I = 0; I < 128; ++I)
	{
		auto Call = Request();
		Call->Cancel();
		Call->Cancel();
	}
	TestEqual(TEXT("one completion on cancellation before dispatch"), Canceled, 128);
	VaRest::Simulation::Set(E::Busy);
	Request();
	TestEqual(TEXT("synthetic 503"), Busy, 1);
	VaRest::Simulation::Set(E::Offline);
	TestFalse(TEXT("existing scope observes offline"), Connectivity->IsOnline());
	Request();
	TestEqual(TEXT("no network while offline"), Offline, 1);
	VaRest::Simulation::Set(E::Normal);
	TestTrue(TEXT("restores observed connectivity"), Connectivity->IsOnline());
	TestEqual(TEXT("all requests accounted for"), Unexpected, 0);
	return true;
}
#endif
