// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "PsDataWire.h"

#include "PsDataAPI.h"

namespace VaRest::PsData::Wire
{
	using namespace PsDataTools;
	using FJson = FVaRestJson;

	// Walk every member, including free JSON and envelope keys. A lookup alone would silently
	// accept the last of two identical names and let an ambiguous document reach the model.
	struct FBudget
	{
		int32 Nodes = MaxNodes;
		int32 Bytes = MaxBytes;

		EError Check(const FJson& V, int32 Depth = 0)
		{
			if (Depth > MaxDepth || --Nodes < 0 || V.Num() > Nodes) return EError::Limit;
			if (V.IsString())
			{
				auto Text = V.AsUtf8View();
				if ((Bytes -= Text.Len()) < 0) return EError::Limit;
				for (auto C : Text) if (!C) return EError::Malformed;
			}
			else if (V.IsObject())
			{
				TSet<FString> Seen;
				for (auto M : V.Members())
				{
					if (M.Key.Len() > 1024 || (Bytes -= M.Key.Len()) < 0) return EError::Limit;
					for (auto C : M.Key) if (!C) return EError::Malformed;
					bool bDuplicate = false;
					Seen.Add(M.GetKey(), &bDuplicate);
					if (bDuplicate) return EError::Duplicate;
					const EError E = Check(M.Value, Depth + 1);
					if (E != EError::None) return E;
				}
			}
			else if (V.IsArray())
			{
				for (int32 I = 0; I < V.Num(); ++I)
				{
					const EError E = Check(V.At(I), Depth + 1);
					if (E != EError::None) return E;
				}
			}
			else if (!V.IsValid()) return EError::Missing;
			return EError::None;
		}
	};

	EError CheckTree(const FJson& Value) { return FBudget().Check(Value); }

	// The PsData numeric constructors treat malformed text as fatal. Accept only plain decimal
	// syntax and bound work and scaled magnitude before ever calling their deserializers.
	static bool Decimal(FString Text, bool bFixed)
	{
		if (Text.Len() > (bFixed ? 21 : 1024)) return false;
		Text.RemoveFromStart(TEXT("-"));
		int32 Dot = 0;
		const bool bFraction = Text.FindChar('.', Dot);
		if (bFraction)
		{
			if (!bFixed || Dot == 0 || Dot == Text.Len() - 1 || Text.Len() - Dot - 1 > FIXED_POINT_PRECISION) return false;
			Text.RemoveAt(Dot, 1);
		}
		if (Text.IsEmpty()) return false;
		for (TCHAR C : Text) if (C < '0' || C > '9') return false;
		if (!bFixed) return true;
		for (int32 I = bFraction ? Text.Len() - Dot : 0; I < FIXED_POINT_PRECISION; ++I) Text.AppendChar('0');
		return Text.Len() < 19 || (Text.Len() == 19 && Text.Compare(TEXT("9223372036854775807")) <= 0);
	}

	static FResult Object(const UClass* Class, const FJson& Doc, const FString& Path, const TOptional<TArray<FString>>& Allowed);

	template<typename T>
	static const FString& TypeName()
	{
		static const FString Name = FType<T>::ContentType();
		return Name;
	}

	static FResult Scalar(const FDataField& Field, const FJson& V, const FString& Path)
	{
		auto* C = Field.Context;
		if (C->IsData())
		{
			if (V.IsNull() && !C->IsContainer() && !Field.Meta.bStrict) return {};
			const UClass* Type = Cast<UClass>(C->GetUEType());
			if (!Type || Type->HasAnyClassFlags(CLASS_Abstract) || !FDataReflection::HasClass(Type))
				return {EError::Unsupported, Path};
			return Object(Type, V, Path, {});
		}
		bool bValid = false;
		const FString Type = C->GetCppContentType();
		if (C->IsEnum())
		{
			const auto* Enum = Cast<UEnum>(C->GetUEType());
			if (!Enum) return {EError::Unsupported, Path};
			auto Number = V.TryGet<uint8>();
			const FString Name = V.AsString();
			for (int32 I = 0; I < Enum->NumEnums(); ++I)
			{
				if ((Number && Number.GetValue() == Enum->GetValueByIndex(I)) ||
					(V.IsString() && Name == Enum->GetNameStringByIndex(I))) { bValid = true; break; }
			}
		}
		else if (Type == TypeName<int32>()) bValid = V.TryGet<int32>().IsSet();
		else if (Type == TypeName<int64>()) bValid = V.TryGet<int64>().IsSet();
		else if (Type == TypeName<uint8>()) bValid = V.TryGet<uint8>().IsSet();
		else if (Type == TypeName<bool>()) bValid = V.IsBool();
		else if (Type == TypeName<float>()) bValid = V.TryGet<float>().IsSet();
		else if (Type == TypeName<FString>()) bValid = V.IsString();
		else if (Type == TypeName<FName>()) bValid = V.IsString() && V.AsString().Len() < NAME_SIZE;
		else if (Type == TEXT("FPsDataFixedPoint")) bValid = V.IsString() && V.AsUtf8View().Len() <= 21 && Decimal(V.AsString(), true);
		else if (Type == TEXT("FPsDataBigInteger")) bValid = V.IsString() && V.AsUtf8View().Len() <= 1024 && Decimal(V.AsString(), false);
		else if (Type == TEXT("FPsDataJson")) bValid = true;
		else return {EError::Unsupported, Path};
		return bValid ? FResult{} : FResult{EError::Type, Path};
	}

	static FResult Object(const UClass* Class, const FJson& Doc, const FString& Path, const TOptional<TArray<FString>>& Allowed)
	{
		if (!Doc.IsObject()) return {EError::Type, Path};
		const auto* Schema = FDataReflection::GetFieldsByClass(Class);
		for (auto Member : Doc.Members())
		{
			const FString Key = Member.GetKey();
			const FDataField* Field = Schema->GetFieldByAlias(Key);
			if (!Field) return {EError::Unknown, Path};
			if (Field->Meta.bHidden || (Allowed && !Allowed->Contains(Key))) return {EError::Forbidden, Path};
			const FString Child = Path.IsEmpty() ? Key : Path + TEXT(".") + Key;
			if (Field->Meta.bCustomType) return {EError::Unsupported, Child};
			const auto& V = Member.Value;
			if (Field->Context->IsArray())
			{
				if (!V.IsArray()) return {EError::Type, Child};
				for (int32 I = 0; I < V.Num(); ++I)
				{
					auto R = Scalar(*Field, V.At(I), Child + TEXT("[]"));
					if (!R.IsSuccess()) return R;
				}
			}
			else if (Field->Context->IsMap())
			{
				if (!V.IsObject()) return {EError::Type, Child};
				for (auto Item : V.Members())
				{
					if (!IsValidKey(Item.GetKey())) return {EError::Type, Child};
					auto R = Scalar(*Field, Item.Value, Child + TEXT("{}"));
					if (!R.IsSuccess()) return R;
				}
			}
			else
			{
				auto R = Scalar(*Field, V, Child);
				if (!R.IsSuccess()) return R;
			}
		}
		return {};
	}

	FResult Validate(const UClass* Type, const FJson& Json, const TOptional<TArray<FString>>& Allowed)
	{
		return Object(Type, Json, {}, Allowed);
	}
}
