// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayModel.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "VaRestInspector.h"
#include "VaRestInspectorModels.h"
#include "VaRestInspectorSettings.h"
#include "VaRestOffline.h"
#include "VaRestPsData.h"

namespace RelayModelTests
{
using namespace VaRest::PsData;
using FJson = FVaRestJson;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FModelSnapshot, "VaRest.PsData.SnapshotAndPatch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FModelSnapshot::RunTest(const FString&)
{
	auto* Pilot = NewObject<URelayProfile>();
	auto Update = PatchInto(Pilot);
	int32 Events = 0;
	auto Sub = Pilot->Level.Bind(FPsDataDelegate::CreateLambda([&](UPsDataEvent*) { ++Events; }));
	const auto Result = Into(Pilot).Field(TEXT("data")).ApplyText(TEXT(R"({"data":{
		"level":27,"displayName":"Ира","credits":9007199254740993,"online":true,"price":"42.1250",
		"Points":"123456789012345678901234567890","Rank":"Captain","Callsign":"ALPHA","Lives":255,"Scale":0.5,
		"active":{"count":5},"base":{"count":7},"scores":[10,20],
		"meta":{"nested":[1,true,null,"✓"]},"items":{"a":{"count":1,"name":"apple"},"b":{"count":2}}
	}})"));
	TestTrue(FString::Printf(TEXT("Apply snapshot %s %s"), Result.Message(), *Result.Path), Result.IsSuccess());
	TestEqual(TEXT("One reactive level event"), Events, 1);
	Sub.Unbind();
	const FJson Value = Encode(Pilot);
	TestEqual(TEXT("Alias and Unicode"), Value[TEXT("displayName")].AsString(), FString(TEXT("Ира")));
	TestEqual(TEXT("Exact int64"), Value[TEXT("credits")].AsInt64(), int64(9007199254740993LL));
	TestEqual(TEXT("Free JSON"), Value.Path(TEXT("meta.nested[3]")).AsString(), FString(TEXT("✓")));
	TestEqual(TEXT("Fixed point"), Value[TEXT("price")].AsString(), FString(TEXT("42.1250")));
	TestEqual(TEXT("Big integer"), Value[TEXT("Points")].AsString(), FString(TEXT("123456789012345678901234567890")));
	TestEqual(TEXT("FName lower case"), Value[TEXT("Callsign")].AsString(), FString(TEXT("alpha")));
	TestTrue(TEXT("Enum, float, byte"), *Pilot->Rank == ERelayRank::Captain && *Pilot->Scale == .5f && *Pilot->Lives == 255);
	TestFalse(TEXT("Hidden"), Value[TEXT("LocalOnly")].IsValid());
	TestFalse(TEXT("Unknown outgoing key"), Select(Pilot, {TEXT("unknown")}).IsValid());
	TestEqual(TEXT("Command projection"), Select(Pilot, {TEXT("level")}).Num(), 1);
	TestTrue(TEXT("Clear nullable data"), Update.ApplyText(TEXT(R"({"level":28,"active":null})")).IsSuccess());
	TestTrue(TEXT("Absent fields survive"), *Pilot->Level == 28 && *Pilot->Online && !*Pilot->Active && *Pilot->Base->Count == 7);
	if (!Pilot->Items->Contains(TEXT("a"))) return false;
	auto* First = Pilot->Items[TEXT("a")];
	TestTrue(TEXT("Upsert/remove"), Update.MapDelta(TEXT("items"),
		FJson::Object().Set(TEXT("a"), FJson::Object().Set(TEXT("count"), 9)).Set(TEXT("c"), FJson::Object()), {TEXT("b")}).IsSuccess());
	TestTrue(TEXT("Preserve live node and absent member"), Pilot->Items[TEXT("a")] == First &&
		*First->Count == 9 && *First->Name == TEXT("apple") && !Pilot->Items->Contains(TEXT("b")) && Pilot->Items->Contains(TEXT("c")));
	TestTrue(TEXT("Conflicting delta"), Update.MapDelta(TEXT("items"), FJson::Object().Set(TEXT("a"), FJson::Object()),
		{TEXT("a")}).Error == EError::Conflict);
	TestTrue(TEXT("Full membership"), Update.ApplyText(TEXT(R"({"items":{},"scores":[-5]})")).IsSuccess()
		&& Pilot->Items->Num() == 0 && Pilot->Scores->Num() == 1);
	TestTrue(TEXT("Replace defaults"), Into(Pilot).Apply(FJson::Object()).IsSuccess() && *Pilot->Level == 0 && !*Pilot->Online);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FModelGuard, "VaRest.PsData.UntrustedInput",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FModelGuard::RunTest(const FString&)
{
	auto* Pilot = NewObject<URelayProfile>();
	Pilot->Level = 42;
	const auto Original = Encode(Pilot);
	auto Binding = Into(Pilot);
	int32 Events = 0;
	auto Sub = Pilot->Level.Bind(FPsDataDelegate::CreateLambda([&](UPsDataEvent*) { ++Events; }));
	for (const TCHAR* Text : {TEXT("null"), TEXT("["), TEXT("[]"), TEXT(R"({"level":1,"base":null})"),
		TEXT(R"({"level":2,"items":{"private-id":{"count":"x"}}})"), TEXT(R"({"level":1,"scores":[0,1.5]})"),
		TEXT(R"({"Points":"1e9999"})"), TEXT(R"({"Rank":"Unknown"})"), TEXT(R"({"Lives":256})"),
		TEXT(R"({"level":3,"level":4})"), TEXT(R"({"online":1})"), TEXT(R"({"price":"inf"})"),
		TEXT(R"({"price":"922337203685477.5808"})"), TEXT(R"({"price":"1.00001"})"), TEXT(R"({"items":{"a.b":{}}})"),
		TEXT(R"({"items":{"x":null}})"), TEXT(R"({"LocalOnly":9})"), TEXT(R"({"level":2147483648})"),
		TEXT(R"({"displayName":"a\u0000b"})"), TEXT(R"({"level":1,"untrustedKey":2})")})
	{
		auto R = Binding.ApplyText(Text);
		TestFalse(Text, R.IsSuccess());
		TestFalse(TEXT("No untrusted keys in diagnostics"), R.Path.Contains(TEXT("private-id")) || R.Path.Contains(TEXT("untrustedKey")));
	}
	auto Deep = FJson::Object();
	for (int32 I = 0; I < 34; ++I) Deep = FJson::Array(Deep);
	TestTrue(TEXT("Bound depth"), Binding.Apply(FJson::Object().Set(TEXT("meta"), Deep)).Error == EError::Limit);
	TestTrue(TEXT("Write policy"), PatchInto(Pilot).Only({TEXT("level")}).ApplyText(TEXT(R"({"online":true})")).Error == EError::Forbidden);
	TestTrue(TEXT("Stale"), PatchInto(Pilot).When([] { return false; }).Apply(FJson::Object()).Error == EError::Stale);
	TestTrue(TEXT("No destructive fallback"), Into(Pilot).Field(TEXT("player")).Apply(FJson::Object()).Error == EError::Missing);
	TestTrue(TEXT("No writes or events"), Events == 0 && Encode(Pilot).Equals(Original));
	Sub.Unbind();
	Pilot->MarkAsGarbage();
	TestTrue(TEXT("Expired target"), Binding.Apply(FJson::Object()).Error == EError::Expired);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FModelBinary, "VaRest.PsData.BinaryFrames",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FModelBinary::RunTest(const FString&)
{
	auto* A = NewObject<URelayProfile>();
	auto* B = NewObject<URelayProfile>();
	A->Credits = -9007199254740993LL;
	A->Level = -2;
	A->DisplayName = TEXT("Pilot 🐈");
	A->Online = true;
	A->Scores->Add(8);
	auto Bytes = Binary(A);
	auto Binding = Into(B);
	TestTrue(TEXT("Native binary round trip"), !Bytes.IsEmpty() && Binding.ApplyBinary(Bytes).IsSuccess() && Encode(B).Equals(Encode(A)));
	for (int32 N = 0; N < Bytes.Num(); ++N)
		if (Binding.ApplyBinary(MakeArrayView(Bytes.GetData(), N)).IsSuccess()) AddError(TEXT("Accepted truncated packet"));
	Bytes.Add(0);
	TestFalse(TEXT("Trailing data"), Binding.ApplyBinary(Bytes).IsSuccess());
	const TArray<uint8> Oversize = {'{','$',255,255,255,255,'}'};
	TestFalse(TEXT("Invalid length"), Binding.ApplyBinary(Oversize).IsSuccess());
	const TArray<uint8> BadUtf8 = {'{','$',0,0,0,1,255,'a','%','}'};
	TestFalse(TEXT("Malformed UTF8"), Binding.ApplyBinary(BadUtf8).IsSuccess());
	TestTrue(TEXT("No writes on failures"), Encode(B).Equals(Encode(A)));
	A->Level = MIN_int32;
	TestTrue(TEXT("Signed magnitude minimum"), Binary(A).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FModelDelivery, "VaRest.PsData.DeliveryAndPrivacy",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FModelDelivery::RunTest(const FString&)
{
	auto* Pilot = NewObject<URelayProfile>();
	auto& Inspector = IVaRestInspector::Get();
	const bool bActive = Inspector.IsCapturing();
	Inspector.SetCapture(true);
	auto& Models = FVaRestInspectorModels::Get();
	TGuardValue<bool> Bodies(GetMutableDefault<UVaRestInspectorSettings>()->bCaptureBodies, true);
	auto Update = PatchInto(Pilot).Inspect(TEXT("Lab"), {TEXT("level"), TEXT("displayName"), TEXT("Token")}, 715);
	Update(FVaRestServerEvent{TEXT("profile"), TEXT("1"), TEXT(R"({"level":7,"displayName":"private","Token":9012})")});
	auto Rows = Models.Query(TEXT("varest_bindings"), {})[TEXT("bindings")];
	const auto Id = Rows.At(0)[TEXT("binding")].AsString();
	TestFalse(TEXT("Binding exists"), Id.IsEmpty());
	const auto Snap = Models.Query(TEXT("varest_model"), Id)[TEXT("snapshot")];
	TestTrue(TEXT("Allowlist and redaction"), Snap.Num() == 1 && Snap[TEXT("level")].AsInt() == 7);
	const FString Schema = Models.Query(TEXT("varest_schema"), Id)[TEXT("schema")].ToString();
	TestTrue(TEXT("Schema uses aliases"), Schema.Contains(TEXT("displayName")) && !Schema.Contains(TEXT("LocalOnly")) && !Schema.Contains(TEXT("Token")));
	auto Diff = Models.Query(TEXT("varest_diff"), Id);
	TestTrue(TEXT("Field change"), Diff.Path(TEXT("changes.level.before")).AsInt(-1) == 0 && Diff.Path(TEXT("changes.level.after")).AsInt() == 7);
	TVaRestGraphQLResult<FJson> Partial;
	Partial.Data = FJson::Object().Set(TEXT("level"), 99);
	Partial.Value = Partial.Data;
	Partial.Errors = FJson::Array(FJson::Object().Set(TEXT("message"), TEXT("failed")));
	Update(Partial);
	TestEqual(TEXT("Partial responses cannot overwrite state"), *Pilot->Level, 7);
	FVaRestQueuedResult Receipt;
	Receipt.bSuccess = true;
	Receipt.QueueId = TEXT("mine");
	FJson::Object().Set(TEXT("level"), 8).ToUtf8(Receipt.Response.Body);
	TestFalse(TEXT("Different receipt"), Update.Replay(Receipt, TEXT("other")).IsSuccess());
	Receipt.bRetained = true;
	TestFalse(TEXT("Paused receipt"), Update.Replay(Receipt, TEXT("mine")).IsSuccess());
	Receipt.bRetained = false;
	TestTrue(TEXT("Replay once routed"), Update.Replay(Receipt, TEXT("mine")).IsSuccess() && *Pilot->Level == 8);
	GetMutableDefault<UVaRestInspectorSettings>()->bCaptureBodies = false;
	TestTrue(TEXT("Policy hides earlier values"), Models.Query(TEXT("varest_model"), Id)[TEXT("error")].IsValid());
	Inspector.ClearScope(715);
	TestTrue(TEXT("Scope invalidates the schema too"), Models.Query(TEXT("varest_schema"), Id)[TEXT("error")].IsValid());
	Inspector.SetCapture(false);
	Update.ApplyText(TEXT(R"({"level":10})"));
	TestFalse(TEXT("No capture while disabled"), Models.Rows().ContainsByPredicate([](const auto& Row) { return Row.Scope == 715; }));
	Inspector.SetCapture(bActive);
	return true;
}
}
#endif
