// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestJson.h"

/** Detached, opt-in adapter diagnostics. No dependency on a model plugin or its reflection. */
struct VARESTINSPECTOR_API FVaRestModelRow
{
	uint64 Scope = 0;
	TWeakObjectPtr<UObject> Owner;
	FString Id, Label, Type, Source, Mode, State;
	FVaRestJson Schema = FVaRestJson::Array();
	FVaRestJson Snapshot = FVaRestJson::Object();
	FVaRestJson Changes = FVaRestJson::Object();
	FVaRestJson Summary() const;
};

class VARESTINSPECTOR_API FVaRestInspectorModels
{
public:
	static FVaRestInspectorModels& Get();
	void Record(FVaRestModelRow&& Row);
	void Clear(TOptional<uint64> Scope = {});
	FVaRestJson Query(const FString& Tool, const FString& Id) const;
	const TArray<FVaRestModelRow>& Rows() const { return Records; }
	uint64 Revision() const { return Serial; }

private:
	uint64 Serial = 1;
	TArray<FVaRestModelRow> Records;
};
