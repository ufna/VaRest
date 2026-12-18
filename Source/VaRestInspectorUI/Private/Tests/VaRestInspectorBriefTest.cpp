// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspector.h"
#include "VaRestInspectorBrief.h"
#if WITH_DEV_AUTOMATION_TESTS && VAREST_WITH_INSPECTOR
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestInspectorBriefTest, "VaRest.Inspector.AI.SafeReplay",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FVaRestInspectorBriefTest::RunTest(const FString& Parameters)
{
	using namespace VaRest::Inspector::View;
	const FString Secret = TEXT("secret_DO_NOT_EXPORT");
	TestEqual(TEXT("strip identifiers and query from templates"), FVaRestInspectorBrief::RouteShape(
		TEXT("/api/players/{secret_DO_NOT_EXPORT}/secret_DO_NOT_EXPORT?token=secret_DO_NOT_EXPORT")), TEXT("/api/players/{id}/*"));
	FVaRestInspectorRecordView Row;
	Row.ScopeLabel = Row.ClientLabel = Secret;
	Row.FinalStatus = 200;
	Row.bTerminalKnown = true;
	Row.Total = {.35, true};
	Row.ObservedDispatches = Row.ObservedEnds = 2;
	FPacketFixed First{}, Second{};
	First.Scalars.Status = 503;
	Second.Scalars.Status = 200;
	TArray<FVaRestInspectorDispatchView> Attempts;
	Attempts.SetNum(2);
	for (int32 I = 0; I < 2; ++I)
	{
		auto& A = Attempts[I];
		A.Attempt = I + 1;
		A.bHasDispatched = A.bHasEnded = true;
		A.Ended.Fixed = I ? &Second : &First;
		A.Wall = {.05, true};
	}
	Attempts[1].GapSeconds = .25;
	Attempts[1].GapKind = EVaRestTraceGap::Backoff;
	Row.Dispatches = Attempts;
	auto Base = FVaRestInspectorBrief::Capture(Row);
	Row.Total = {.45, true};
	auto Brief = FVaRestInspectorBrief::Capture(Row);
	const FString Text = Brief->Preview(Base.Get());
	TestFalse(TEXT("no capture labels"), Text.Contains(Secret));
	auto Parsed = FVaRestJson::Parse(FStringView(Text));
	if (!TestTrue(TEXT("machine-readable JSON"), Parsed.HasValue())) return false;
	TestEqual(TEXT("duration difference"), Parsed.GetValue()[TEXT("deltaMs")].AsInt(), 100);
	TestEqual(TEXT("frozen status sequence on virtual time"), Brief->Replay(), TEXT("Local HTTP statuses  503  200"));
	TestEqual(TEXT("overrides are local to one replay"), Brief->Replay(429, 1200), TEXT("Local HTTP statuses  503  429"));
	TestEqual(TEXT("capture unchanged"), Brief->Replay(), TEXT("Local HTTP statuses  503  200"));
	Row.bPartial = true;
	TestFalse(TEXT("no replay of incomplete observations"), FVaRestInspectorBrief::Capture(Row)->CanReplay());
	Row.bPartial = false;
	Attempts.SetNum(10000);
	Row.Dispatches = Attempts;
	Row.ObservedDispatches = Attempts.Num();
	auto Huge = FVaRestInspectorBrief::Capture(Row);
	TestFalse(TEXT("no replay of a truncated series"), Huge->CanReplay());
	TestTrue(TEXT("bounded serialized preview"), Huge->Preview().Len() < 12000);
	Row.Kind = EVaRestInspectorRecordKind::Socket;
	Row.SocketName = Row.SocketProtocol = Row.SocketEntry = Row.SocketFailure = FName(*Secret);
	for (FName Name : {Row.SocketProtocol, FName(TEXT("SocketIO")), FName(TEXT("WebRTC")), FName(TEXT("TCP")), FName(TEXT("UDP"))})
	{
		Row.SocketProtocol = Name;
		auto Socket = FVaRestInspectorBrief::Capture(Row);
		TestFalse(TEXT("no untrusted socket names or failure details"), Socket->Preview().Contains(Secret));
		if (VaRest::Inspector::IsNativeSocket(Name))
		{
			TestTrue(TEXT("native protocol is explicit"), Socket->Preview().Contains(Name.ToString()));
			TestFalse(TEXT("HTTP attempt list reserved"), Socket->Preview().Contains(TEXT("\"attempts\"")));
			TestTrue(TEXT("native counters distinguish admission from delivery"), Socket->Preview().Contains(TEXT("queuedMessages")));
		}
		TestFalse(TEXT("never replay live messages"), Socket->CanReplay());
	}
	return true;
}
#endif
