// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestSockets.h"

namespace VaRest::Sockets::Private
{
inline int32 HeaderSize(const FTcpOptions& Options)
{
	switch (Options.Framing)
	{
	case EFraming::Raw: return 0;
	case EFraming::Length32: return 4;
	case EFraming::Delimited: return Options.Delimiter.Num();
	default: return -1;
	}
}

// A delimiter can overlap itself. Reject sends where appending it would end the message early.
inline bool CanDelimit(TConstArrayView<uint8> Bytes, TConstArrayView<uint8> Delimiter)
{
	for (int32 I = 0; I < Bytes.Num(); ++I)
	{
		if (Bytes[I] != Delimiter[0]) continue;
		const int32 N = FMath::Min(Delimiter.Num(), Bytes.Num() - I);
		if (FMemory::Memcmp(Bytes.GetData() + I, Delimiter.GetData(), N) == 0 &&
			FMemory::Memcmp(Delimiter.GetData(), Delimiter.GetData() + N, Delimiter.Num() - N) == 0) return false;
	}
	return true;
}

inline TArray<uint8> Encode(const FTcpOptions& Options, TConstArrayView<uint8> Bytes)
{
	TArray<uint8> Out;
	Out.Reserve(Bytes.Num() + HeaderSize(Options));
	if (Options.Framing == EFraming::Length32)
	{
		for (int Shift = 24; Shift >= 0; Shift -= 8) Out.Add(uint8(uint32(Bytes.Num()) >> Shift));
	}
	Out.Append(Bytes.GetData(), Bytes.Num());
	if (Options.Framing == EFraming::Delimited) Out.Append(Options.Delimiter);
	return Out;
}

/** One bounded partial message per TCP peer. Never rescan previously consumed input. */
struct FDecoder
{
	TArray<uint8> Buffer;
	uint32 Length = 0;
	int32 Prefix = 0;

	bool HasPartial() const { return Prefix || Buffer.Num(); }

	EError Feed(const FTcpOptions& Options, TConstArrayView<uint8> Data, TFunctionRef<bool(TArray<uint8>&&)> Deliver)
	{
		const int32 Max = Options.Limits.MaxMessageBytes;
		if (Options.Framing == EFraming::Raw)
		{
			while (!Data.IsEmpty())
			{
				const int32 N = FMath::Min(Max, Data.Num());
				if (!Deliver(TArray<uint8>(Data.GetData(), N))) return EError::QueueFull;
				Data = Data.RightChop(N);
			}
			return EError::None;
		}
		if (Options.Framing == EFraming::Delimited)
		{
			const int32 N = Options.Delimiter.Num();
			for (uint8 Byte : Data)
			{
				Buffer.Add(Byte);
				if (Buffer.Num() >= N && Byte == Options.Delimiter.Last() &&
					FMemory::Memcmp(Buffer.GetData() + Buffer.Num() - N, Options.Delimiter.GetData(), N) == 0)
				{
					Buffer.SetNum(Buffer.Num() - N, EAllowShrinking::No);
					if (!Deliver(MoveTemp(Buffer))) return EError::QueueFull;
					Buffer.Reset();
				}
				else if (Buffer.Num() >= Max + N) return EError::MessageTooLarge;
			}
			return EError::None;
		}

		while (!Data.IsEmpty())
		{
			while (Prefix < 4 && !Data.IsEmpty())
			{
				Length = (Length << 8) | Data[0];
				Data = Data.RightChop(1);
				++Prefix;
			}
			if (Prefix < 4) break;
			if (Length > uint32(Max)) return EError::MessageTooLarge;
			const int32 N = FMath::Min(int32(Length) - Buffer.Num(), Data.Num());
			Buffer.Append(Data.GetData(), N);
			Data = Data.RightChop(N);
			if (Buffer.Num() == int32(Length))
			{
				Prefix = 0;
				Length = 0;
				if (!Deliver(MoveTemp(Buffer))) return EError::QueueFull;
				Buffer.Reset();
			}
		}
		return EError::None;
	}
};
}
