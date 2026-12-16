// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayOperations.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "VaRestConnectivity.h"
#include "VaRestFakeTransport.h"

namespace RelayOperationsTest
{
class FCheck final : public IAutomationLatentCommand
{
public:
	explicit FCheck(FAutomationTestBase& InTest)
		: Test(InTest), Clock(MakeShared<FVaRestVirtualClock>()), Fake(MakeShared<FVaRestFakeTransport>(Clock)),
		  Client(FVaRestClient::Make(TEXT("https://relay.invalid")))
	{
		Client.WithClock(Clock).WithTransport(Fake).WithConnectivity(FVaRestConnectivity::Make(Clock));
		Fake->Enqueue(FVaRestFakeResponse::Json(200, UTF8TEXT("{\"displayName\":\"Pilot\",\"level\":8,\"online\":false}")));
		Fake->Enqueue(FVaRestFakeResponse::Json(503, UTF8TEXT("{}")));
		Fake->Enqueue(FVaRestFakeResponse::Json(200, UTF8TEXT("{\"status\":true}")));
		Fake->Enqueue(FVaRestFakeResponse::Json(200, UTF8TEXT("{\"level\":8}")));
		Fake->Enqueue(FVaRestFakeResponse::Manual());
		Session = MakeUnique<FRelayOperations>(Client);
		Ticket = Session->GetPlayerProfile();
	}
	virtual bool Update() override
	{
		using EState = FRelayOperations::EState;
		Clock->Advance(.01);
		const auto Result = Session->Poll(Ticket);
		if (++Ticks > 1500 || FPlatformTime::Seconds() > End) { Test.AddError(TEXT("Relay session timed out")); return true; }
		if (Phase == 3 && Fake->NumCalls() >= 5)
		{
			Test.TestTrue(TEXT("only one cancellation wins"), Session->Cancel(Ticket) && !Session->Cancel(Ticket));
			Test.TestTrue(TEXT("cancel is terminal"), Session->Poll(Ticket).State == EState::Canceled);
			Session->Stop();
			Test.TestTrue(TEXT("stop invalidates all operations"), Session->Poll(Ticket).State == EState::Unknown && !Session->GetPlayerProfile());
			Session = MakeUnique<FRelayOperations>(Client);
			const int64 Next = Session->CheckCancel();
			Test.TestTrue(TEXT("old session cannot cancel new work"), Next && Next != Ticket && !Session->Cancel(Ticket));
			Session->Release(Next);
			++Phase;
			return false;
		}
		if (Phase == 4) return Client.GetInFlightCount() == 0;
		if (Result.State == EState::Pending) return false;
		Session->Release(Ticket);
		switch (Phase++)
		{
		case 0:
			Test.TestTrue(TEXT("strict profile value, including false"), Result.State == EState::Ready && Result.Status == 200
				&& Result.DisplayName == TEXT("Pilot") && Result.Level == 8 && !Result.bOnline);
			Ticket = Session->CheckRetry();
			break;
		case 1:
			Test.TestTrue(TEXT("two attempts produce one completion"), Result.State == EState::Ready && Result.Attempts == 2 && Fake->NumCalls() == 3);
			Ticket = Session->GetPlayerProfile();
			break;
		case 2:
			Test.TestTrue(TEXT("missing fields are a typed failure"), Result.State == EState::Failed && Result.Error == EVaRestErrorKind::Decode);
			Ticket = Session->CheckCancel();
			break;
		default:
			Test.AddError(TEXT("manual request unexpectedly completed"));
			return true;
		}
		return false;
	}
private:
	FAutomationTestBase& Test;
	TSharedRef<FVaRestVirtualClock> Clock;
	TSharedRef<FVaRestFakeTransport> Fake;
	FVaRestClient Client;
	TUniquePtr<FRelayOperations> Session;
	int64 Ticket = 0;
	int32 Ticks = 0, Phase = 0;
	double End = FPlatformTime::Seconds() + 15;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRelayOperationsTest, "VaRest.Relay.SessionBoundary",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FRelayOperationsTest::RunTest(const FString& Parameters)
{
	ADD_LATENT_AUTOMATION_COMMAND(RelayOperationsTest::FCheck(*this));
	return true;
}
#endif
