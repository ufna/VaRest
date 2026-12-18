// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspectorModels.h"
#include "VaRestInspector.h"
#include "VaRestInspectorSettings.h"

FVaRestJson FVaRestModelRow::Summary() const
{
	return FVaRestJson::Object().Set(TEXT("binding"), Id).Set(TEXT("label"), Label)
		.Set(TEXT("scope"), LexToString(Scope)).Set(TEXT("type"), Type).Set(TEXT("source"), Source)
		.Set(TEXT("mode"), Mode).Set(TEXT("state"), State);
}

FVaRestInspectorModels& FVaRestInspectorModels::Get()
{
	static FVaRestInspectorModels Instance;
	return Instance;
}

void FVaRestInspectorModels::Clear(TOptional<uint64> Scope)
{
	check(IsInGameThread());
	Records.RemoveAll([&](const auto& Row) { return !Scope || Scope.GetValue() == Row.Scope; });
	++Serial;
}

void FVaRestInspectorModels::Record(FVaRestModelRow&& Row)
{
	check(IsInGameThread());
	const auto* Inspector = IVaRestInspector::TryGet();
	if (!Inspector || !Inspector->IsCapturing() || !Row.Owner.IsValid()) return;
	Records.RemoveAll([&](const auto& Item)
	{
		if (!Item.Owner.IsValid()) return true;
		if (Item.Scope != Row.Scope || Item.Label != Row.Label || Item.Owner != Row.Owner) return false;
		Row.Id = Item.Id;
		return true;
	});
	++Serial;
	if (Row.Id.IsEmpty()) Row.Id = LexToString(Serial);
	if (!GetDefault<UVaRestInspectorSettings>()->bCaptureBodies)
	{
		Row.Snapshot = FVaRestJson::Object();
		Row.Changes = FVaRestJson::Object();
	}
	if (Records.Num() >= 64) Records.RemoveAt(0, 1, EAllowShrinking::No);
	Records.Add(MoveTemp(Row));
}

FVaRestJson FVaRestInspectorModels::Query(const FString& Tool, const FString& Id) const
{
	check(IsInGameThread());
	auto Result = FVaRestJson::Object();
	const auto* Inspector = IVaRestInspector::TryGet();
	if (!Inspector || !Inspector->IsCapturing()) return Result.Set(TEXT("error"), TEXT("Enable Inspector capture."));
	if (Tool == TEXT("varest_bindings"))
	{
		auto Rows = FVaRestJson::Array();
		for (int32 I = Records.Num() - 1; I >= 0; --I)
			if (Records[I].Owner.IsValid()) Rows.Add(Records[I].Summary());
		return Result.Set(TEXT("bindings"), Rows);
	}
	for (const auto& Row : Records)
	{
		if (Id != Row.Id || !Row.Owner.IsValid()) continue;
		Result = Row.Summary();
		if (Tool == TEXT("varest_schema")) return Result.Set(TEXT("schema"), Row.Schema);
		if (!GetDefault<UVaRestInspectorSettings>()->bCaptureBodies)
			return Result.Set(TEXT("error"), TEXT("Enable body capture."));
		if (Tool == TEXT("varest_model")) return Result.Set(TEXT("snapshot"), Row.Snapshot);
		if (Tool == TEXT("varest_diff")) return Result.Set(TEXT("changes"), Row.Changes);
		break;
	}
	return Result.Set(TEXT("error"), TEXT("Choose a current binding from varest_bindings."));
}
