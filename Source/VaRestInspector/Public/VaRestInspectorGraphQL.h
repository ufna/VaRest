// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestOperationObserver.h"

/** Detached bounded operation history, game thread only. No raw frames or game-owned JSON references. */
struct VARESTINSPECTOR_API FVaRestGraphQLRow
{
	uint64 Scope = 0, Id = 0;
	FString Name, Kind, State, Transport;
	int32 Events = 0, Reconnects = 0, Status = 0, Errors = 0, DurationMs = 0;
	FString Document, Variables, Result, Paths;
	TArray<FString> History;
	FVaRestJson Brief() const;
};

class VARESTINSPECTOR_API FVaRestInspectorGraphQL final : public IVaRestOperationObserver
{
public:
	static FVaRestInspectorGraphQL& Get();
	void Clear(TOptional<uint64> Scope = {});
	void Observe(const FVaRestOperationEvent& Event) override;
	uint64 Revision() const { return Serial; }
	const TArray<FVaRestGraphQLRow>& Rows() const { return Records; }
private:
	uint64 Serial = 1;
	TArray<FVaRestGraphQLRow> Records;
};
