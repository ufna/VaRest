// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspectorGraphQL.h"
#include "VaRestInspector.h"
#include "VaRestRedactor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && VAREST_WITH_INSPECTOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestGraphQLInspectorTest, "VaRest.Inspector.GraphQL.CapAndPrivacy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FVaRestGraphQLInspectorTest::RunTest(const FString&)
{
	auto& Inspector = IVaRestInspector::Get();
	const bool WasCapturing = Inspector.IsCapturing();
	if (!WasCapturing) Inspector.SetCapture(true);
	FVaRestInspectorGraphQL History;
	FVaRestRedactor Redactor;
	FVaRestOperationEvent Event;
	Event.Name = TEXT("Pilot");
	Event.Redactor = &Redactor;
	Event.Scope = 10;
	Event.Variables = FVaRestJson::Object().Set(TEXT("password"), TEXT("never-share"));
	Event.Data = FVaRestJson::Object().Set(TEXT("token"), TEXT("never-share"));
	Event.Errors = FVaRestJson::Array(FVaRestJson::Object().Set(TEXT("message"), TEXT("never-share"))
		.Set(TEXT("path"), FVaRestJson::Array(TEXT("pilot"), TEXT("inventory"), 2)));
	for (int I = 1; I <= 300; ++I) { Event.Id = I; History.Observe(Event); }
	for (int I = 1; I <= 40; ++I) { Event.Events = I; History.Observe(Event); }
	TestEqual(TEXT("Bounded operations"), History.Rows().Num(), 128);
	if (History.Rows().Num())
	{
		const auto& Last = History.Rows().Last();
		TestEqual(TEXT("Bounded events"), Last.History.Num(), 8);
		TestFalse(TEXT("No secrets in editor"), (Last.Variables + Last.Result + Last.Paths).Contains(TEXT("never-share")));
		const auto Brief = Last.Brief();
		TestFalse(TEXT("No payload values in MCP"), Brief.ToString().Contains(TEXT("never-share")));
		TestEqual(TEXT("Path includes list index"), Brief[TEXT("errorPaths")].AsString(), FString(TEXT("pilot.inventory[2]")));
		History.Clear(11);
		TestEqual(TEXT("Other scopes untouched"), History.Rows().Num(), 128);
		History.Clear(10);
		TestTrue(TEXT("Clear by scope"), History.Rows().IsEmpty());
	}
	if (!WasCapturing) Inspector.SetCapture(false);
	return true;
}
#endif
