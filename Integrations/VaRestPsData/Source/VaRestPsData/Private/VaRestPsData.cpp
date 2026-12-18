// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestPsData.h"

#include "Modules/ModuleManager.h"
#include "PsDataAPI.h"
#include "PsDataWire.h"
#include "VaRestHttpSettings.h"
#include "VaRestInspector.h"
#include "VaRestInspectorModels.h"
#include "VaRestInspectorSettings.h"
#include "VaRestOffline.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, VaRestPsData)

namespace VaRest::PsData
{
	const TCHAR* FResult::Message() const
	{
		switch (Error)
		{
		case EError::None: return TEXT("Applied");
		case EError::WrongThread: return TEXT("Use the game thread");
		case EError::NotReady: return TEXT("PsData reflection unavailable");
		case EError::Expired: return TEXT("Model expired");
		case EError::Stale: return TEXT("Stale delivery");
		case EError::Transport: return TEXT("Request failed");
		case EError::GraphQL: return TEXT("GraphQL errors or partial data");
		case EError::Missing: return TEXT("Missing projection");
		case EError::Malformed: return TEXT("Malformed message");
		case EError::Limit: return TEXT("Message exceeds limits");
		case EError::Duplicate: return TEXT("Duplicate key");
		case EError::Unknown: return TEXT("Unknown field");
		case EError::Forbidden: return TEXT("Field is outside the write policy");
		case EError::Type: return TEXT("Invalid value for field");
		case EError::Unsupported: return TEXT("Unsupported network field");
		case EError::Conflict: return TEXT("Ambiguous map delta");
		default: return TEXT("Refused");
		}
	}

	FBinding::FBinding(UPsData* Model, bool bInPatch) : Target(Model), bPatch(bInPatch) {}
	FBinding& FBinding::Field(FString Path) { Projection = MoveTemp(Path); return *this; }
	FBinding& FBinding::Only(TArray<FString> Fields) { Allowed.Emplace(MoveTemp(Fields)); return *this; }
	FBinding& FBinding::When(TFunction<bool()> Predicate) { Guard = MoveTemp(Predicate); return *this; }
	FBinding& FBinding::OnResult(TFunction<void(const FResult&)> Callback) { Finished = MoveTemp(Callback); return *this; }

	FBinding& FBinding::Inspect(FString Label, TArray<FString> Visible, uint64 Scope)
	{
#if VAREST_WITH_INSPECTOR
		Name = MoveTemp(Label);
		Exposed = MoveTemp(Visible);
		ScopeId = Scope;
#endif
		return *this;
	}

	FResult FBinding::Finish(FResult Result) const
	{
		if (IsInGameThread() && Finished) Finished(Result);
		return Result;
	}

#if VAREST_WITH_INSPECTOR
	// Read only explicitly permitted scalar properties. No serialization of the whole graph,
	// user strings, dynamic map keys, custom types, or body copies for Inspector.
	static FVaRestJson Snapshot(UPsData* Model, const TArray<FString>& Visible, FVaRestModelRow* Schema)
	{
		FVaRestJson Values = FVaRestJson::Object();
		const bool bBodies = GetDefault<UVaRestInspectorSettings>()->bCaptureBodies;
		FVaRestRedactRules Rules;
		for (auto& Key : GetDefault<UVaRestHttpSettings>()->RedactedKeys) Rules.AddKey(Key);
		const auto* Fields = PsDataTools::FDataReflection::GetFieldsByClass(Model->GetClass());
		for (const FDataField* Field : Fields->GetFieldsList())
		{
			const FString& Key = Field->GetNameForSerialize();
			if (Field->Meta.bHidden || Key.Len() > 96 ||
				Rules.ShouldRedact(Key, EVaRestRedactKeyKind::Json) ||
				Rules.ShouldRedact(Field->Name, EVaRestRedactKeyKind::Json)) continue;
			if (Schema && Schema->Schema.Num() < 128)
			{
				Schema->Schema.Add(FVaRestJson::Object().Set(TEXT("key"), Key)
					.Set(TEXT("type"), Field->Context->GetCppType().Left(128))
					.Set(TEXT("event"), Field->Meta.bEvent).Set(TEXT("strict"), Field->Meta.bStrict));
			}
			if (!bBodies || Values.Num() >= 32 || !Visible.Contains(Key) ||
				Field->Context->IsContainer() || Field->Context->IsData() || Field->Meta.bCustomType) continue;
			const FString Type = Field->Context->GetCppContentType();
			using namespace PsDataTools;
			if (Type != FType<bool>::ContentType() && Type != FType<int32>::ContentType() &&
				Type != FType<int64>::ContentType() && Type != FType<float>::ContentType() &&
				Type != FType<uint8>::ContentType()) continue;
			const auto Value = Wire::Property(Model, *Field);
			if (Value.IsBool() || Value.IsNumber()) Values.Set(Key, Value);
		}
		return Values;
	}
#endif

	FResult FBinding::Deliver(const FVaRestJson& Json, const TCHAR* Source, EError Failure) const
	{
		if (!IsInGameThread()) return {EError::WrongThread, {}};
		if (!Target.IsValid()) return Finish({EError::Expired, {}});
		if (Guard && !Guard()) return Finish({EError::Stale, {}});
		UPsData* Model = Target.Get();
		if (!Wire::Ready(Model)) return Finish({EError::NotReady, {}});
		if (Failure == EError::None) Failure = Wire::CheckTree(Json);
		FResult Result{Failure, {}};
		FVaRestJson Value;
		if (Result.IsSuccess())
		{
			Value = Projection.IsEmpty() ? Json : Json.Path(Projection);
			if (!Value.IsValid()) Result.Error = EError::Missing;
			else if (!bPatch && Allowed) Result.Error = EError::Forbidden;
			else Result = Wire::Validate(Model->GetClass(), Value, Allowed);
		}
#if VAREST_WITH_INSPECTOR
		auto* Inspector = Name.IsEmpty() ? nullptr : IVaRestInspector::TryGet();
		const bool bCapture = Inspector && Inspector->IsCapturing() && Name.Len() <= 48 && PsDataTools::IsValidKey(Name);
		TOptional<FVaRestModelRow> Capture;
		FVaRestJson Before;
		if (bCapture)
		{
			auto& Row = Capture.Emplace();
			Row.Owner = Model;
			Row.Scope = ScopeId;
			Row.Type = Model->GetClass()->GetName();
			Row.Label = Name;
			Row.Source = Source;
			Row.State = Result.Message();
			Row.Mode = bPatch ? TEXT("Patch") : TEXT("Replace");
			Before = Snapshot(Model, Exposed, &Row);
		}
#endif
		if (Result.IsSuccess()) Wire::Commit(Model, Value, bPatch);
#if VAREST_WITH_INSPECTOR
		if (Capture && Capture->Owner.IsValid())
		{
			auto& Row = Capture.GetValue();
			Row.Snapshot = Result.IsSuccess() ? Snapshot(Model, Exposed, nullptr) : Before;
			for (auto Member : Row.Snapshot.Members())
			{
				auto Old = Before[Member.Key];
				if (!Old.Equals(Member.Value))
					Row.Changes.Set(Member.Key, FVaRestJson::Object().Set(TEXT("before"), Old).Set(TEXT("after"), Member.Value));
			}
			FVaRestInspectorModels::Get().Record(MoveTemp(Row));
		}
#endif
		return Finish(MoveTemp(Result));
	}

	FResult FBinding::Apply(const FVaRestJson& Json) const { return Deliver(Json, TEXT("JSON")); }

	static FVaRestJson Parse(FStringView Text, EError& Failure)
	{
		FVaRestJsonParseOptions Options;
		Options.MaxInputBytes = Wire::MaxBytes;
		Options.MaxValues = Wire::MaxNodes;
		Options.MaxDepth = Wire::MaxDepth;
		auto Parsed = FVaRestJson::Parse(Text, Options);
		if (Parsed.HasValue()) return Parsed.GetValue();
		Failure = Parsed.GetError().bBudgetExceeded ? EError::Limit : EError::Malformed;
		return {};
	}

	FResult FBinding::ApplyText(FStringView Text) const
	{
		EError Failure = EError::None;
		auto Json = Parse(Text, Failure);
		return Deliver(Json, TEXT("Text"), Failure);
	}

	FResult FBinding::ApplyBinary(TConstArrayView<uint8> Bytes) const
	{
		if (Bytes.Num() > Wire::MaxBytes) return Finish({EError::Limit, {}});
		auto Json = Wire::DecodeBinary(Bytes);
		return Deliver(Json, TEXT("Binary"), Json.IsValid() ? EError::None : EError::Malformed);
	}

	FResult FBinding::MapDelta(const FString& Map, const FVaRestJson& Upserts, const TArray<FString>& Remove) const
	{
		if (!IsInGameThread()) return {EError::WrongThread, {}};
		if (!bPatch || !Projection.IsEmpty() || (Allowed && !Allowed->Contains(Map))) return Finish({EError::Forbidden, {}});
		if (!Target.IsValid()) return Finish({EError::Expired, {}});
		auto* Model = Target.Get();
		if (!Wire::Ready(Model)) return Finish({EError::NotReady, {}});
		const auto* Field = PsDataTools::FDataReflection::GetFieldsByClass(Model->GetClass())->GetFieldByAlias(Map);
		if (!Field || Field->Meta.bHidden || Field->Meta.bCustomType || !Field->Context->IsMap()) return Finish({EError::Forbidden, {}});
		if (!Upserts.IsObject()) return Finish({EError::Type, Map});
		if (Remove.Num() > Wire::MaxNodes) return Finish({EError::Limit, Map});
		const auto Error = Wire::CheckTree(Upserts);
		if (Error != EError::None) return Finish({Error, Map});
		auto Next = Wire::Property(Model, *Field);
		if (!Next.IsObject()) return Finish({EError::Type, Map});
		TSet<FString> Removed;
		for (const FString& Key : Remove)
		{
			if (Key.Len() > 1024 || !PsDataTools::IsValidKey(Key)) return Finish({EError::Type, Map});
			if (Upserts[Key].IsValid() || Removed.Contains(Key)) return Finish({EError::Conflict, Map});
			Removed.Add(Key);
			Next.Remove(Key);
		}
		for (auto Member : Upserts.Members()) Next.Set(Member.Key, Member.Value);
		return Deliver(FVaRestJson::Object().Set(Map, Next), TEXT("Map delta"));
	}

	FResult FBinding::Replay(const FVaRestQueuedResult& Receipt, const FString& QueueId, bool bGraphQL) const
	{
		if (!IsInGameThread()) return {EError::WrongThread, {}};
		if (QueueId.IsEmpty() || Receipt.QueueId != QueueId || Receipt.bRetained) return Finish({EError::Stale, {}});
		if (!Receipt.bSuccess || Receipt.Error.IsError()) return Deliver({}, TEXT("Replay"), EError::Transport);
		if (Receipt.Response.Body.Num() > Wire::MaxBytes) return Finish({EError::Limit, {}});
		if (bGraphQL)
		{
			auto Reply = FVaRestGraphQLResponse::FromReplay(Receipt);
			return Deliver(Reply.Data, TEXT("GraphQL replay"), Reply.IsSuccess() ? EError::None : EError::GraphQL);
		}
		FVaRestJsonParseOptions Options;
		Options.MaxValues = Wire::MaxNodes;
		Options.MaxDepth = Wire::MaxDepth;
		auto Parsed = FVaRestJson::Parse(TConstArrayView<uint8>(Receipt.Response.Body), Options);
		if (!Parsed.HasValue()) return Deliver({}, TEXT("Replay"), EError::Malformed);
		return Deliver(Parsed.GetValue(), TEXT("Replay"));
	}

	void FBinding::operator()(const FVaRestJson& Json) const { Apply(Json); }

	void FBinding::operator()(const TVaRestResult<FVaRestJson>& Reply) const
	{
		if (!Reply.IsSuccess() || !Reply.Value) Deliver({}, TEXT("HTTP"), EError::Transport);
		else Deliver(Reply.GetValue(), TEXT("HTTP"));
	}

	void FBinding::operator()(const TVaRestGraphQLResult<FVaRestJson>& Reply) const
	{
		if (!Reply.IsSuccess() || !Reply.Value) Deliver({}, TEXT("GraphQL"), EError::GraphQL);
		else Deliver(Reply.Value.GetValue(), TEXT("GraphQL"));
	}

	void FBinding::operator()(const FVaRestServerEvent& Event) const
	{
		EError Failure = EError::None;
		auto Json = Parse(Event.Data, Failure);
		Deliver(Json, TEXT("SSE"), Failure);
	}
}
