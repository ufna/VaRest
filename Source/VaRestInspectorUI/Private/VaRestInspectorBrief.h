// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestInspectorRecords.h"
#include "VaRestJson.h"

/** Detached, bounded data. Never retain a handle to the capture, a request or a game client. */
struct FVaRestInspectorBrief
{
	static constexpr int32 MaxAttempts = 32;
	static TSharedPtr<const FVaRestInspectorBrief> Capture(const FVaRestInspectorRecordView& Row);
	static FString RouteShape(FStringView Template);
	FString Preview(const FVaRestInspectorBrief* Baseline = nullptr) const;
	bool CanReplay() const;
	FString Replay() const;
private:
	struct FStep { int32 Status, GapMs, WallMs; };
	TArray<FStep> Steps;
	FVaRestJson Data = FVaRestJson::Object();
	FString Verb;
	int32 TotalMs = -1;
	bool bComplete = false;
};
