// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestGraphQL.h"
#include "VaRestStream.h"

class UPsData;

/** All entry points run on the game thread after PsData reflection has compiled. */
namespace VaRest::PsData
{
	enum class EError : uint8
	{
		None, WrongThread, NotReady, Expired, Stale, Transport, GraphQL, Missing,
		Malformed, Limit, Duplicate, Unknown, Forbidden, Type, Unsupported, Conflict
	};

	struct VARESTPSDATA_API FResult
	{
		EError Error = EError::None;
		/** Schema path only. Dynamic map keys, unknown names and values never appear here. */
		FString Path;
		bool IsSuccess() const { return Error == EError::None; }
		const TCHAR* Message() const;
	};

	/** Snapshot at call time, using PsData aliases. An invalid target returns a missing handle. */
	VARESTPSDATA_API FVaRestJson Encode(const UPsData* Model, bool bWriteDefaults = true);
	/** Select only these public top-level wire names for an outgoing command. */
	VARESTPSDATA_API FVaRestJson Select(const UPsData* Model, const TArray<FString>& Fields);
	/** Standard PsData binary. Empty on refusal, including unrepresentable signed minima. */
	VARESTPSDATA_API TArray<uint8> Binary(const UPsData* Model, bool bWriteDefaults = true);

	class VARESTPSDATA_API FBinding
	{
	public:
		explicit FBinding(UPsData* Model, bool bInPatch);

		/** Select a subtree of the response, or of GraphQL data after any request projection. */
		FBinding& Field(FString Path);
		/** Restrict a patch to the named top-level wire fields. Empty denies all. */
		FBinding& Only(TArray<FString> Fields);
		/** Optional generation/account check. Called immediately before processing a delivery. */
		FBinding& When(TFunction<bool()> Predicate);
		FBinding& OnResult(TFunction<void(const FResult&)> Callback);
		/** Opt into local Inspector snapshots. Only explicitly named numeric/boolean values are visible. */
		FBinding& Inspect(FString Label, TArray<FString> Visible = {}, uint64 Scope = 0);

		FResult Apply(const FVaRestJson& Json) const;
		FResult ApplyText(FStringView Text) const;
		FResult ApplyBinary(TConstArrayView<uint8> Bytes) const;
		/** On a patch binding, upsert entries and explicitly remove keys in one top-level map. */
		FResult MapDelta(const FString& Map, const FVaRestJson& Upserts, const TArray<FString>& Remove = {}) const;
		/** The caller must pass the durable ID of this command, never the global queue unfiltered. */
		FResult Replay(const FVaRestQueuedResult& Receipt, const FString& QueueId, bool bGraphQL = false) const;

		void operator()(const FVaRestJson& Json) const;
		void operator()(const TVaRestResult<FVaRestJson>& Reply) const;
		void operator()(const TVaRestGraphQLResult<FVaRestJson>& Reply) const;
		void operator()(const FVaRestServerEvent& Event) const;

	private:
		TWeakObjectPtr<UPsData> Target;
		bool bPatch;
		FString Projection;
		TOptional<TArray<FString>> Allowed;
		TFunction<bool()> Guard;
		TFunction<void(const FResult&)> Finished;
		FString Name;
		TArray<FString> Exposed;
		uint64 ScopeId = 0;

		FResult Deliver(const FVaRestJson& Json, const TCHAR* Source, EError Failure = EError::None) const;
		FResult Finish(FResult Result) const;
	};

	/** Full authoritative snapshot. Omitted fields reset to PsData defaults. */
	inline FBinding Into(UPsData* Model) { return FBinding(Model, false); }
	/** Absent fields survive. A supplied collection defines its complete membership. */
	inline FBinding PatchInto(UPsData* Model) { return FBinding(Model, true); }
}
