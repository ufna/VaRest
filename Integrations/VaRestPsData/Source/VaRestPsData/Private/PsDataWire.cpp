// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "PsDataWire.h"

#include "PsDataAPI.h"
#include "Serialize/PsDataSerialization.h"

namespace VaRest::PsData::Wire
{
	using namespace PsDataTools;
	using FJson = FVaRestJson;

	bool Ready(const UPsData* Model)
	{
		return IsInGameThread() && IsValid(Model) && FDataReflection::IsCompiled()
			&& FDataReflection::HasClass(Model->GetClass());
	}

	// Set/Add copy a subtree. Insert an empty container once, then fill its attached handle.
	class FWriter final : public FPsDataSerializer
	{
		TArray<FJson> Stack;
		FString Key;
		bool bFailed = false;

		void Put(const FJson& Value, bool bEnter = false)
		{
			if (!Value.IsValid()) bFailed = true;
			FJson Child;
			if (Stack.IsEmpty()) Root = Child = Value;
			else if (Stack.Last().IsArray())
			{
				Stack.Last().Add(Value);
				if (bEnter) Child = Stack.Last().At(Stack.Last().Num() - 1);
			}
			else
			{
				Stack.Last().Set(Key, Value);
				if (bEnter) Child = Stack.Last()[Key];
			}
			if (bEnter) Stack.Add(MoveTemp(Child));
		}

		FJson Root;

	public:
		explicit FWriter(bool bDefaults) { bWriteDefaults = bDefaults; }
		FJson Take() { return bFailed ? FJson() : MoveTemp(Root); }

		void WriteKey(const FString& In) override { Key = In; }
		void WriteObject() override { Put(FJson::Object(), true); }
		void WriteArray() override { Put(FJson::Array(), true); }
		void WriteValue(bool V) override { Put(FJson::From(V)); }
		void WriteValue(int32 V) override { Put(FJson::From(V)); }
		void WriteValue(int64 V) override { Put(FJson::From(V)); }
		void WriteValue(uint8 V) override { Put(FJson::From(V)); }
		void WriteValue(float V) override { WriteValue(double(V)); }
		void WriteValue(double V) override
		{
			if (!FMath::IsFinite(V)) bFailed = true;
			else Put(FJson::From(V));
		}
		void WriteValue(const FString& V) override { Put(FJson::From(V)); }
		void WriteValue(const FName& V) override { WriteValue(V.ToString().ToLower()); }
		void WriteValue(const UPsData* V) override
		{
			if (!V) { Put(FJson::Null()); return; }
			WriteObject();
			FPsDataFriend::Serialize(V, this);
			PopObject();
		}
		void PopKey(const FString&) override {}
		void PopArray() override { Stack.Pop(); }
		void PopObject() override { Stack.Pop(); }
	};

	// Validation has already accepted the complete tree. Iterate by index, including maps.
	class FReader final : public FPsDataDeserializer
	{
		struct FFrame { FJson Parent; int32 Index = 0; };
		TArray<FFrame> Stack;
		FJson Current;

		template<typename T> bool Read(T& Out)
		{
			auto Value = Current.TryGet<T>();
			if (!Value) return false;
			Out = MoveTemp(Value.GetValue());
			return true;
		}

	public:
		explicit FReader(const FJson& Value) : Current(Value) {}
		bool ReadObject() override
		{
			if (!Current.IsObject()) return false;
			Stack.Add(FFrame{Current});
			return true;
		}
		bool ReadArray() override
		{
			if (!Current.IsArray()) return false;
			Stack.Add(FFrame{Current});
			return true;
		}
		bool ReadKey(FString& Key) override
		{
			auto& Frame = Stack.Last();
			if (Frame.Index >= Frame.Parent.Num()) return false;
			auto Member = Frame.Parent.MemberAt(Frame.Index++);
			Key = Member.GetKey();
			Current = Member.Value;
			return true;
		}
		bool ReadIndex() override
		{
			auto& Frame = Stack.Last();
			if (Frame.Index >= Frame.Parent.Num()) return false;
			Current = Frame.Parent.At(Frame.Index++);
			return true;
		}
		void PopArray() override { Current = Stack.Pop().Parent; }
		void PopObject() override { Current = Stack.Pop().Parent; }
		void PopKey(const FString&) override { Current = Stack.Last().Parent; }
		void PopIndex() override { Current = Stack.Last().Parent; }
		bool ReadValue(bool& V) override { return Read(V); }
		bool ReadValue(int32& V) override { return Read(V); }
		bool ReadValue(int64& V) override { return Read(V); }
		bool ReadValue(uint8& V) override { return Read(V); }
		bool ReadValue(float& V) override { return Read(V); }
		bool ReadValue(double& V) override { return Read(V); }
		bool ReadValue(FString& V) override { return Read(V); }
		bool ReadValue(FName& V) override { return Read(V); }
		bool ReadValue(UPsData*& V, FPsDataAllocator Allocator) override
		{
			if (Current.IsNull()) { V = nullptr; return true; }
			if (!ReadObject()) return false;
			if (!V) V = Allocator();
			FPsDataFriend::Deserialize(V, this);
			PopObject();
			return true;
		}
		EPsDataDeserializedValueType NextValueType() override
		{
			using E = EPsDataDeserializedValueType;
			switch (Current.GetType())
			{
			case EVaRestJsonType::Null: return E::Null;
			case EVaRestJsonType::Array: return E::Array;
			case EVaRestJsonType::Object: return E::Object;
			case EVaRestJsonType::Bool: return E::Boolean;
			case EVaRestJsonType::String: return E::String;
			case EVaRestJsonType::Number: return Current.TryGet<int64>() ? E::Int64 : E::Double;
			default: return E::None;
			}
		}
	};

	void Commit(UPsData* Model, const FJson& Json, bool bPatch)
	{
		FReader Reader(Json);
		DEFERRED_EVENT_PROCESSING();
		Model->DataDeserialize(&Reader, bPatch);
	}

	FJson Property(const UPsData* Model, const FDataField& Field)
	{
		FWriter Writer(true);
		FPsDataFriend::GetProperty(Model, Field.Index)->Serialize(&Writer);
		return Writer.Take();
	}
}

namespace VaRest::PsData
{
	FVaRestJson Encode(const UPsData* Model, bool bWriteDefaults)
	{
		if (!Wire::Ready(Model)) return {};
		Wire::FWriter Writer(bWriteDefaults);
		Model->DataSerialize(&Writer);
		return Writer.Take();
	}

	FVaRestJson Select(const UPsData* Model, const TArray<FString>& Fields)
	{
		if (!Wire::Ready(Model)) return {};
		const auto* Schema = PsDataTools::FDataReflection::GetFieldsByClass(Model->GetClass());
		auto Doc = FVaRestJson::Object();
		for (const FString& Key : Fields)
		{
			const auto* Field = Schema->GetFieldByAlias(Key);
			if (!Field || Field->Meta.bHidden) return {};
			const auto Value = Wire::Property(Model, *Field);
			if (!Value.IsValid()) return {};
			Doc.Set(Key, Value);
		}
		return Doc;
	}
}
