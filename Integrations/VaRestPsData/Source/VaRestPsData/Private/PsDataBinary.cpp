// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "PsDataWire.h"

#include "PsData.h"
#include "Serialize/PsDataBinarySerialization.h"
#include "Serialize/Stream/PsDataBufferOutputStream.h"
#include "VaRestJsonUtf8.h"

namespace VaRest::PsData::Wire
{
	// PsData's buffer stream uses signed magnitude. Neither signed minimum has a wire value.
	struct FOutput final : FPsDataBufferOutputStream
	{
		bool bValid = true;
		void WriteInt32(int32 V) override
		{
			if (V == MIN_int32) bValid = false;
			else FPsDataBufferOutputStream::WriteInt32(V);
		}
		void WriteInt64(int64 V) override
		{
			if (V == MIN_int64) bValid = false;
			else FPsDataBufferOutputStream::WriteInt64(V);
		}
		void WriteFloat(float V) override
		{
			if (!FMath::IsFinite(V)) bValid = false;
			else FPsDataBufferOutputStream::WriteFloat(V);
		}
		void WriteDouble(double V) override
		{
			if (!FMath::IsFinite(V)) bValid = false;
			else FPsDataBufferOutputStream::WriteDouble(V);
		}
	};

	// Only the self-contained standard format. The native trusted-buffer reader assumes
	// lengths are correct. Never pass network buffers to it or follow imprint redirects.
	struct FInput
	{
		TConstArrayView<uint8> Bytes;
		int32 I = 0, Remaining = MaxNodes;

		bool Take(uint8 Tag)
		{
			if (I >= Bytes.Num() || Bytes[I] != Tag) return false;
			++I;
			return true;
		}

		uint64 Word(int32 Size)
		{
			uint64 V = 0;
			for (int32 J = 0; J < Size; ++J) V = (V << 8) | Bytes[I++];
			return V;
		}

		bool String(FString& Out, int32 Limit = MaxBytes)
		{
			if (Bytes.Num() - I < 4) return false;
			const uint64 Length = Word(4);
			if (Length > uint64(FMath::Min(Limit, Bytes.Num() - I))) return false;
			FUtf8StringView Text(reinterpret_cast<const UTF8CHAR*>(Bytes.GetData() + I), int32(Length));
			if (!VaRest::Json::IsValidUtf8(Text)) return false;
			Out = FString::ConstructFromPtrSize(Text.GetData(), Text.Len());
			I += int32(Length);
			return true;
		}

		bool Read(FVaRestJson& V, int32 Depth)
		{
			using namespace EBinaryTokens;
			using FJson = FVaRestJson;
			if (Depth > MaxDepth || --Remaining < 0 || I >= Bytes.Num()) return false;
			const uint8 Tag = Bytes[I++];
			switch (Tag)
			{
			case ObjectBegin:
				V = FJson::Object();
				while (!Take(ObjectEnd))
				{
					FString Key;
					FJson Item;
					if (!Take(KeyBegin) || !String(Key, 1024) || V[Key].IsValid() ||
						!Read(Item, Depth + 1) || !Take(KeyEnd)) return false;
					V.Set(Key, Item);
				}
				return true;
			case ArrayBegin:
				V = FJson::Array();
				while (!Take(ArrayEnd))
				{
					FJson Item;
					if (!Read(Item, Depth + 1)) return false;
					V.Add(Item);
				}
				return true;
			case Value_null: V = FJson::Null(); return true;
			case Value_bool:
				if (I >= Bytes.Num() || Bytes[I] > 1) return false;
				V = FJson::From(Bytes[I++] != 0);
				return true;
			case Value_uint8:
				if (I >= Bytes.Num()) return false;
				V = FJson::From(int32(Bytes[I++]));
				return true;
			case Value_FName:
			case Value_FString:
			{
				FString Text;
				if (!String(Text)) return false;
				V = FJson::From(Text);
				return true;
			}
			case Value_int32:
			case Value_int64:
			{
				const int32 N = Tag == Value_int32 ? 4 : 8;
				if (Bytes.Num() - I < N) return false;
				const uint64 W = Word(N), Sign = uint64(1) << (8 * N - 1);
				if (W == Sign) return false;
				V = FJson::From((W & Sign) ? -int64(W ^ Sign) : int64(W));
				return true;
			}
			case Value_float:
			{
				if (Bytes.Num() - I < 4) return false;
				const uint32 Bits = uint32(Word(4));
				float F;
				FMemory::Memcpy(&F, &Bits, 4);
				if (!FMath::IsFinite(F)) return false;
				V = FJson::From(F);
				return true;
			}
			case Value_double:
			{
				if (Bytes.Num() - I < 8) return false;
				const uint64 Bits = Word(8);
				double D;
				FMemory::Memcpy(&D, &Bits, 8);
				if (!FMath::IsFinite(D)) return false;
				V = FJson::From(D);
				return true;
			}
			default: return false;
			}
		}
	};

	FVaRestJson DecodeBinary(TConstArrayView<uint8> Bytes)
	{
		FInput Input{Bytes};
		FVaRestJson Value;
		return Bytes.Num() <= MaxBytes && Input.Read(Value, 0) && Input.I == Bytes.Num() ? Value : FVaRestJson{};
	}
}

namespace VaRest::PsData
{
	TArray<uint8> Binary(const UPsData* Model, bool bWriteDefaults)
	{
		if (!Wire::Ready(Model)) return {};
		auto Out = MakeShared<Wire::FOutput>();
		FPsDataBinarySerializer Writer(Out);
		Writer.bWriteDefaults = bWriteDefaults;
		Model->DataSerialize(&Writer);
		if (!Out->bValid || Out->Size() > Wire::MaxBytes) return {};
		return MoveTemp(Out->GetBuffer());
	}
}
