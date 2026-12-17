// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"

namespace VaRest::Net
{
constexpr int32 PacketSize = 1024;
constexpr int32 MaxSignal = 64 * 1024;
constexpr int32 MaxPending = 128 * 1024;

struct IWire
{
	virtual ~IWire() = default;
	virtual void Close() = 0;
	virtual bool Send(TConstArrayView<uint8> Bytes) = 0;
	virtual bool Pump(TArray<TArray<uint8>>& Packets) = 0;
	virtual bool Ready() const = 0;
};

struct IListener
{
	virtual ~IListener() = default;
	virtual void Poll(int32 Available, TArray<TSharedPtr<IWire>>& Incoming) = 0;
};

#if VAREST_NET_LISTEN
TSharedPtr<IListener> Listen(int32 Port, const FString& Path, const TArray<FString>& Origins, int32 Limit);
#endif
}
