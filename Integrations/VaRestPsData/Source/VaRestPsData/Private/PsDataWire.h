// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestPsData.h"

struct FDataField;

namespace VaRest::PsData::Wire
{
	constexpr int32 MaxDepth = 32;
	constexpr int32 MaxNodes = 65536;
	constexpr int32 MaxBytes = 4 * 1024 * 1024;
	EError CheckTree(const FVaRestJson& Value);
	bool Ready(const UPsData* Model);
	FVaRestJson Property(const UPsData* Model, const FDataField& Field);
	FResult Validate(const UClass* Type, const FVaRestJson& Json, const TOptional<TArray<FString>>& Allowed);
	void Commit(UPsData* Model, const FVaRestJson& Json, bool bPatch);
	FVaRestJson DecodeBinary(TConstArrayView<uint8> Bytes);
}
