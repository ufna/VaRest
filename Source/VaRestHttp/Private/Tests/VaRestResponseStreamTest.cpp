// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#if WITH_DEV_AUTOMATION_TESTS

#include "VaRestResponseStream.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestResponseStreamTest, "VaRest.Http.Stream.FramingAndBounds",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FVaRestResponseStreamTest::RunTest(const FString&)
{
	using namespace VaRest::Http;
	FResponseStream Stream(true);
	Stream.SetStatus(200);
	Stream.SetContentType(TEXTVIEW("Text/Event-Stream; charset=UTF-8"));
	// Split inside the BOM, a multibyte character, CRLF and every field.
	const UTF8CHAR Wire[] = UTF8TEXT("\uFEFF: heartbeat\r\nid: 7\revent: delta\r\ndata: Привет 🐈\r\ndata: Unreal\n\n"
		"data\n\nid:\ndata: next\n\ndata: incomplete\n");
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Wire) - 1; ++Index)
		if (!Stream.Write(&Wire[Index], 1)) return false;
	TestTrue(TEXT("seals successfully"), Stream.Seal(200, {}).IsNone());
	const auto Batch = Stream.Take();
	if (!TestEqual(TEXT("only complete records"), Batch.Events.Num(), 3)) return false;
	TestEqual(TEXT("event name"), Batch.Events[0].Type, FString(TEXT("delta")));
	TestEqual(TEXT("joined data"), Batch.Events[0].Data, FString(TEXT("Привет 🐈\nUnreal")));
	TestEqual(TEXT("default name"), Batch.Events[1].Type, FString(TEXT("message")));
	TestTrue(TEXT("empty data still dispatches"), Batch.Events[1].Data.IsEmpty());
	TestEqual(TEXT("inherited id"), Batch.Events[1].Id, FString(TEXT("7")));
	TestTrue(TEXT("empty id resets"), Batch.Events[2].Id.IsEmpty());
	TestTrue(TEXT("drained once"), Stream.Take().Events.IsEmpty());
	TestFalse(TEXT("late write refused"), Stream.Write(Wire, 1));

	TArray<uint8> Fill;
	Fill.Init('x', FResponseStream::MaxPending);
	FResponseStream Raw(false);
	Raw.SetStatus(200);
	TestTrue(TEXT("full queue allowed"), Raw.Write(Fill.GetData(), Fill.Num()));
	TestFalse(TEXT("overflow stops receive"), Raw.Write(Wire, 1));
	TestEqual(TEXT("slow consumer"), Raw.Seal(200, {}), FName(TEXT("StreamBackpressure")));
	FResponseStream Large(true);
	Large.SetStatus(200);
	Large.SetContentType(TEXTVIEW("text/event-stream"));
	TestFalse(TEXT("unterminated line bounded"), Large.Write(Fill.GetData(), Fill.Num()));
	TestEqual(TEXT("event limit"), Large.Seal(200, {}), FName(TEXT("StreamEventTooLarge")));
	return true;
}

#endif
