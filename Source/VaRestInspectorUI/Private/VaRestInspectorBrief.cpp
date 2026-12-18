// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspectorBrief.h"
#include "VaRestFakeTransport.h"

namespace VaRestInspectorBriefPrivate
{
	int32 Milliseconds(double Seconds)
	{
		return FMath::IsFinite(Seconds) && Seconds >= 0 && Seconds < 86400 ? FMath::RoundToInt(Seconds * 1000.) : -1;
	}

	FString Method(FStringView Input)
	{
		for (const TCHAR* Name : {TEXT("GET"), TEXT("HEAD"), TEXT("POST"), TEXT("PUT"), TEXT("PATCH"), TEXT("DELETE"), TEXT("OPTIONS")})
			if (Input.Equals(Name, ESearchCase::IgnoreCase)) return Name;
		return TEXT("OTHER");
	}
}

FString FVaRestInspectorBrief::RouteShape(FStringView Template)
{
	// A "template" can still be an interpolated URL. No user-supplied literal is copied.
	if (Template.IsEmpty() || Template.Len() > 256 || Template[0] != '/') return {};
	FString Result;
	FStringView Remaining = Template.RightChop(1);
	while (!Remaining.IsEmpty())
	{
		int32 N = 0;
		while (N < Remaining.Len() && Remaining[N] != '/' && Remaining[N] != '?' && Remaining[N] != '#') ++N;
		const FStringView Segment = Remaining.Left(N);
		if (N)
		{
			const TCHAR* Safe = TEXT("*");
			for (const TCHAR* Word : {TEXT("api"), TEXT("v1"), TEXT("v2"), TEXT("players"), TEXT("profile"), TEXT("progress"), TEXT("users"), TEXT("inventory"), TEXT("login"), TEXT("session")})
				if (Segment.Equals(Word, ESearchCase::CaseSensitive)) Safe = Word;
			if (Segment[0] == '{' || Segment[0] == ':') Safe = TEXT("{id}");
			Result += TEXT("/");
			Result += Safe;
		}
		if (N == Remaining.Len() || Remaining[N] != '/') break;
		Remaining = Remaining.RightChop(N + 1);
	}
	return Result;
}

const TCHAR* FVaRestInspectorBrief::Protocol(const FVaRestInspectorRecordView& Row)
{
	return Row.Kind != EVaRestInspectorRecordKind::Socket ? TEXT("HTTP") : VaRest::Inspector::SocketLabel(Row.SocketProtocol);
}

TSharedPtr<const FVaRestInspectorBrief> FVaRestInspectorBrief::Capture(const FVaRestInspectorRecordView& Row)
{
	using namespace VaRestInspectorBriefPrivate;
	using EField = VaRest::Inspector::View::EText;
	if (Row.Kind == EVaRestInspectorRecordKind::Marker) return {};
	auto Out = MakeShared<FVaRestInspectorBrief>();
	const bool Socket = Row.Kind == EVaRestInspectorRecordKind::Socket;
	auto& Data = Out->Data;
	Out->TotalMs = Row.Total.bKnown ? Milliseconds(Row.Total.Seconds) : -1;
	Data.Set(TEXT("protocol"), Protocol(Row)).Set(TEXT("terminal"), Row.bTerminalKnown)
		.Set(TEXT("partial"), Row.bPartial || Row.bMetadataOmitted || Row.bWireBytesUnknown || Row.bCountersSaturated)
		.Set(Socket && VaRest::Inspector::IsNativeSocket(Row.SocketProtocol) ? TEXT("queuedBytes") : TEXT("sentBytes"), Row.WireBytesUp).Set(TEXT("receivedBytes"), Row.WireBytesDown);
	if (Out->TotalMs >= 0) Data.Set(TEXT("durationMs"), Out->TotalMs);
	if (Socket)
	{
		if (VaRest::Inspector::IsNativeSocket(Row.SocketProtocol))
		{
			Data.Set(TEXT("ready"), Row.bSocketReady).Set(TEXT("closed"), Row.bSocketReleased)
				.Set(TEXT("attemptCount"), Row.ObservedDispatches).Set(TEXT("dropped"), Row.SocketDroppedFrames)
				.Set(TEXT("queuedMessages"), Row.SocketFramesOut).Set(TEXT("receivedMessages"), Row.SocketFramesIn)
				.Set(TEXT("outbound"), TEXT("queued")).Set(TEXT("metadataOnly"), true);
			for (const TCHAR* Role : {TEXT("Client"), TEXT("Accepted"), TEXT("Listener"), TEXT("Datagram")})
				if (Row.SocketName == Role) Data.Set(TEXT("role"), Role);
			for (const TCHAR* Codec : {TEXT("Length32"), TEXT("Delimited"), TEXT("Raw"), TEXT("Datagram")})
				if (Row.SocketEntry == Codec) Data.Set(TEXT("framing"), Codec);
			return Out;
		}
		Data.Set(TEXT("ready"), Row.bSocketReady).Set(TEXT("closed"), Row.bSocketReleased)
			.Set(TEXT("closeCode"), Row.SocketCloseCode).Set(TEXT("backpressure"), Row.bSocketBackpressure)
			.Set(TEXT("pendingBytes"), Row.SocketPendingBytes).Set(TEXT("dropped"), Row.SocketDroppedFrames)
			.Set(TEXT("sentFrames"), Row.SocketFramesOut).Set(TEXT("receivedFrames"), Row.SocketFramesIn);
		const int32 Rtt = Milliseconds(Row.SocketRtt);
		if (Rtt >= 0) Data.Set(TEXT("rttMs"), Rtt);
		return Out;
	}
	Out->Verb = Method(Row.Started.Text(EField::Verb));
	Data.Set(TEXT("method"), Out->Verb).Set(TEXT("status"), Row.FinalStatus).Set(TEXT("dispatches"), Row.ObservedDispatches);
	const FString Shape = RouteShape(Row.Started.Text(EField::PathTemplate));
	if (!Shape.IsEmpty()) Data.Set(TEXT("routeShape"), Shape);
	if (Row.Started.Fixed)
	{
		const auto& Meta = Row.Started.Fixed->Scalars;
		if (Meta.SourceLine > 0) Data.Set(TEXT("sourceLine"), Meta.SourceLine);
		Data.Set(TEXT("idempotent"), EnumHasAnyFlags(Meta.Flags, EVaRestTraceRequestFlags::Idempotent))
			.Set(TEXT("queueWhenOffline"), EnumHasAnyFlags(Meta.Flags, EVaRestTraceRequestFlags::QueueWhenOffline))
			.Set(TEXT("noAuth"), EnumHasAnyFlags(Meta.Flags, EVaRestTraceRequestFlags::NoAuth));
	}
	auto Attempts = FVaRestJson::Array();
	Out->bComplete = Row.bTerminalKnown && !Row.bPartial && !Row.OmittedDispatches && !Row.OmittedEnds
		&& Row.ObservedDispatches == uint64(Row.Dispatches.Num()) && Row.Dispatches.Num() <= MaxAttempts && !Row.Dispatches.IsEmpty();
	for (const auto& Item : Row.Dispatches.Left(FMath::Min(MaxAttempts, Row.Dispatches.Num())))
	{
		const int32 Status = Item.bHasEnded && Item.Ended.Fixed ? Item.Ended.Fixed->Scalars.Status : 0;
		const int32 Wall = Item.Wall.bKnown ? Milliseconds(Item.Wall.Seconds) : -1;
		const int32 Gap = Milliseconds(Item.GapSeconds);
		const TCHAR* Why = Item.GapKind == EVaRestTraceGap::SessionRefresh ? TEXT("refresh") :
			Item.GapKind == EVaRestTraceGap::Backoff ? TEXT("backoff") : TEXT("none");
		auto Step = FVaRestJson::Object().Set(TEXT("attempt"), Item.Attempt).Set(TEXT("status"), Status).Set(TEXT("gap"), Why);
		if (Gap >= 0) Step.Set(TEXT("gapMs"), Gap);
		if (Wall >= 0) Step.Set(TEXT("wallMs"), Wall);
		if (Item.Queued.bKnown) Step.Set(TEXT("queuedMs"), Milliseconds(Item.Queued.Seconds));
		Attempts.Add(Step);
		Out->Steps.Add(FStep{Status, Gap, Wall});
		Out->bComplete &= Item.bHasDispatched && Status >= 100 && Status <= 599;
	}
	Data.Set(TEXT("attempts"), Attempts).Set(TEXT("replayable"), Out->CanReplay());
	return Out;
}

FString FVaRestInspectorBrief::Preview(const FVaRestInspectorBrief* Baseline) const
{
	auto Json = FVaRestJson::Object().Set(TEXT("schema"), TEXT("varest.inspector/1")).Set(TEXT("operation"), Data);
	if (Baseline)
	{
		Json.Set(TEXT("baseline"), Baseline->Data);
		if (TotalMs >= 0 && Baseline->TotalMs >= 0) Json.Set(TEXT("deltaMs"), TotalMs - Baseline->TotalMs);
	}
	return Json.ToString(EVaRestJsonFormat::Pretty);
}

bool FVaRestInspectorBrief::CanReplay() const
{
	return WITH_DEV_AUTOMATION_TESTS && bComplete;
}

FString FVaRestInspectorBrief::Replay(int32 LastStatus, int32 LastLatencyMs) const
{
#if WITH_DEV_AUTOMATION_TESTS
	check(IsInGameThread());
	if (CanReplay())
	{
		// Replay transport observations only. Never invoke game credentials, middleware or the network.
		auto Clock = MakeShared<FVaRestVirtualClock, ESPMode::ThreadSafe>();
		auto Fake = MakeShared<FVaRestFakeTransport, ESPMode::ThreadSafe>(Clock);
		Fake->bCompleteOnWorker = false;
		FString Result = TEXT("Local HTTP statuses");
		for (int32 Index = 0; Index < Steps.Num(); ++Index)
		{
			FStep Step = Steps[Index];
			if (Index == Steps.Num() - 1)
			{
				if (LastStatus >= 100 && LastStatus <= 599) Step.Status = LastStatus;
				if (LastLatencyMs >= 0 && LastLatencyMs <= 60000) Step.WallMs = LastLatencyMs;
			}
			Clock->Advance(FMath::Max(Step.GapMs, 0) / 1000.);
			auto Response = FVaRestFakeResponse::Json(Step.Status, UTF8TEXT("{}"));
			Response.Delay = FMath::Max(Step.WallMs, 0) / 1000.;
			const double Delay = Response.Delay;
			Fake->Enqueue(MoveTemp(Response));
			FVaRestTransportRequest Request;
			Request.Url = TEXT("https://replay.invalid/");
			Request.Verb = Verb;
			Request.Attempt = Fake->NumCalls() + 1;
			int32 Seen = 0;
			Fake->Start(MoveTemp(Request), [&Seen](FVaRestTransportResult&& Reply) { Seen = Reply.Status; });
			Clock->Advance(Delay);
			if (Seen != Step.Status) return TEXT("Local replay failed");
			Result += FString::Printf(TEXT("  %d"), Seen);
		}
		return Result;
	}
#endif
	return TEXT("Requires a complete HTTP status history and development automation");
}
