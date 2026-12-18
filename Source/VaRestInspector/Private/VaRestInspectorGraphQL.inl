// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestInspectorGraphQL.h"
#include "VaRestRedactor.h"

FVaRestInspectorGraphQL& FVaRestInspectorGraphQL::Get()
{
	check(IsInGameThread());
	static FVaRestInspectorGraphQL History;
	return History;
}

void FVaRestInspectorGraphQL::Clear(TOptional<uint64> Scope)
{
	if (Scope) Records.RemoveAll([&](const auto& Row) { return Row.Scope == *Scope; });
	else Records.Reset();
	++Serial;
}

FVaRestJson FVaRestGraphQLRow::Brief() const
{
	auto Json = FVaRestJson::Object().Set(TEXT("protocol"), TEXT("GraphQL"))
		.Set(TEXT("id"), FString(TEXT("0-")) + LexToString(Id)).Set(TEXT("operation"), Name)
		.Set(TEXT("kind"), Kind).Set(TEXT("transport"), Transport).Set(TEXT("state"), State)
		.Set(TEXT("events"), Events).Set(TEXT("reconnects"), Reconnects)
		.Set(TEXT("errors"), Errors).Set(TEXT("durationMs"), DurationMs);
	if (Status) Json.Set(TEXT("status"), Status);
	if (!Paths.IsEmpty()) Json.Set(TEXT("errorPaths"), Paths);
	return Json;
}

namespace VaRest::Inspector::GraphQL
{
// Build the shape directly from a bounded prefix. Do not stringify a whole reply or forward string values.
static FVaRestJson Shape(const FVaRestJson& Value, const FVaRestRedactor& Redactor, int32& Budget, int32 Depth = 0)
{
	if (--Budget < 0 || Depth >= 6) return FVaRestJson::From(TEXT("..."));
	if (Value.IsArray())
	{
		auto Array = FVaRestJson::Array();
		for (int I = 0; I < FMath::Min(Value.Num(), 8) && Budget > 0; ++I) Array.Add(Shape(Value.At(I), Redactor, Budget, Depth + 1));
		if (Value.Num() > Array.Num()) Array.Add(TEXT("..."));
		return Array;
	}
	if (Value.IsObject())
	{
		auto Object = FVaRestJson::Object();
		for (const auto& Member : Value.Members())
		{
			if (Budget <= 0) { Object.Set(TEXT("..."), true); break; }
			if (Member.Key.Len() > 96 || Redactor.GetRules().ShouldRedact(Member.Key, EVaRestRedactKeyKind::Json))
			{
				Object.Set(TEXT("[redacted]"), TEXT("***"));
				--Budget;
				continue;
			}
			Object.Set(Redactor.ScrubText(Member.GetKey()), Shape(Member.Value, Redactor, Budget, Depth + 1));
		}
		return Object;
	}
	if (Value.IsNull()) return FVaRestJson::Null();
	if (GIsEditor && GetDefault<UVaRestInspectorSettings>()->bGraphQLValues)
	{
		if (Value.IsString() && Value.AsUtf8View().Len() > 192) return FVaRestJson::From(TEXT("<long string>"));
		const auto Text = Value.IsString() ? Value.AsString() : Value.ToString();
		if (Redactor.ScrubText(Text).Equals(Text, ESearchCase::CaseSensitive)) return Value.Clone();
		return FVaRestJson::From(TEXT("***"));
	}
	return FVaRestJson::From(Value.IsString() ? TEXT("<string>") : Value.IsNumber() ? TEXT("<number>") : TEXT("<boolean>"));
}

static FString Preview(const FVaRestJson& Value, const FVaRestRedactor& Redactor)
{
	if (!Value.IsValid()) return {};
	int32 Budget = 64;
	return Shape(Value, Redactor, Budget).ToString(EVaRestJsonFormat::Pretty).Left(3072);
}

static FString ErrorPaths(const FVaRestJson& Errors, const FVaRestRedactor& Redactor)
{
	FString Out;
	for (int I = 0; I < FMath::Min(Errors.Num(), 4); ++I)
	{
		if (I) Out += TEXT(", ");
		const auto Path = Errors.At(I)[TEXT("path")];
		if (!Path.IsArray()) { Out += TEXT("operation"); continue; }
		for (int N = 0; N < FMath::Min(Path.Num(), 10); ++N)
		{
			auto Part = Path.At(N);
			if (Part.IsNumber()) Out += FString::Printf(TEXT("[%d]"), Part.AsInt());
			else if (Part.IsString() && Part.AsUtf8View().Len() <= 64)
			{
				FString Field = Part.AsString();
				if (Redactor.GetRules().ShouldRedact(Field, EVaRestRedactKeyKind::Json)) Field = TEXT("***");
				for (int32 J = 0; J < Field.Len(); ++J)
					if (!FChar::IsAlnum(Field[J]) && Field[J] != '_') { Field = TEXT("***"); break; }
				if (N) Out += TEXT(".");
				Out += Redactor.ScrubText(Field);
			}
		}
	}
	return Out.Left(256);
}
}

void FVaRestInspectorGraphQL::Observe(const FVaRestOperationEvent& Event)
{
	using namespace VaRest::Inspector::GraphQL;
	auto* Inspector = IVaRestInspector::TryGet();
	if (!Inspector || !Inspector->IsCapturing() || !Event.Redactor) return;
	const auto& Redactor = *Event.Redactor;
	const bool Bodies = GetDefault<UVaRestInspectorSettings>()->bCaptureBodies;
	FVaRestGraphQLRow Row;
	const int32 Index = Records.IndexOfByPredicate([&](const auto& Existing) { return Existing.Id == Event.Id; });
	if (Index != INDEX_NONE)
	{
		Row = MoveTemp(Records[Index]);
		Records.RemoveAt(Index, 1, EAllowShrinking::No);
	}
	if (Records.Num() == 128) Records.RemoveAt(0, 1, EAllowShrinking::No);
	Row.Id = Event.Id;
	Row.Scope = Event.Scope;
	Row.Kind = Event.Kind;
	Row.Name = Event.Name.Left(96);
	Row.Transport = Event.Transport;
	Row.Status = Event.Status;
	Row.Reconnects = Event.Reconnects;
	Row.State = Event.State;
	Row.DurationMs = int32(FMath::Clamp(Event.Seconds * 1000., 0., double(MAX_int32)));
	Row.Errors = int32(FMath::Min<int64>(MAX_int32, int64(Row.Errors) + Event.Errors.Num()));
	if (Bodies)
	{
		if (Row.Document.IsEmpty())
		{
			Row.Document = Redactor.ScrubText(Event.Document).Left(4096);
			Row.Variables = Preview(Event.Variables, Redactor);
		}
		if (Event.Data.IsValid()) Row.Result = Preview(Event.Data, Redactor);
		if (Event.Errors.Num()) Row.Paths = ErrorPaths(Event.Errors, Redactor);
	}
	else { Row.Document.Reset(); Row.Variables.Reset(); Row.Result.Reset(); Row.Paths.Reset(); Row.History.Reset(); }
	if (Row.Events != Event.Events || Event.State == TEXT("Reconnecting"))
	{
		if (Row.History.Num() == 8) Row.History.RemoveAt(0, 1, EAllowShrinking::No);
		FString Info = Event.Errors.Num() ? Row.Paths : FString();
		if (Bodies && Event.Data.IsValid()) Info += TEXT(" ") + Row.Result.Left(144).Replace(TEXT("\n"), TEXT(" "));
		Row.History.Add(FString::Printf(TEXT("%d ms   #%d   %s   %s"), Row.DurationMs, Event.Events, *Row.State, *Info));
	}
	Row.Events = Event.Events;
	Records.Add(MoveTemp(Row));
	++Serial;
}
