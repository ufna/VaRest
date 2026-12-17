// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "DuoFlight.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Net/UnrealNetwork.h"
#include <emscripten/threading.h>

namespace Duo
{
using namespace VaRest::Net;

class FWire final : public IWire
{
public:
	bool Ready() const override { return true; }
	void Close() override {}
	bool Send(TConstArrayView<uint8> Bytes) override
	{
		return MAIN_THREAD_EM_ASM_INT({
			const room = parent.duoFlight(window);
			return room && room.write(HEAPU8.slice(Number($0), Number($0) + $1)) ? 1 : 0;
		}, Bytes.GetData(), Bytes.Num()) == 1;
	}

	bool Pump(TArray<TArray<uint8>>& Packets) override
	{
		// Copy only bounded, complete WebSocket frames into shared Wasm memory.
		if (!MAIN_THREAD_EM_ASM_INT({const r = parent.duoFlight(window); return !r || r.inbox.length ? 1 : 0;}))
			return true;
		Buffer.SetNumUninitialized(MaxSignal);
		for (int32 I = 0; I < 64; ++I)
		{
			const int32 N = MAIN_THREAD_EM_ASM_INT({
				const room = parent.duoFlight(window);
				if (!room) return -1;
				const data = room.inbox.shift();
				if (!data) return 0;
				if (!data.length || data.length > $1) return -1;
				HEAPU8.set(data, Number($0));
				return data.length;
			}, Buffer.GetData(), Buffer.Num());
			if (N < 0 || N > Buffer.Num()) return false;
			if (!N) break;
			Packets.Emplace(Buffer.GetData(), N);
		}
		return true;
	}
private:
	TArray<uint8> Buffer;
};

class FRoom final : public IListener
{
	bool bPaired = false;
public:
	void Poll(int32 Available, TArray<TSharedPtr<IWire>>& Incoming) override
	{
		if (!bPaired && Available > 0)
		{
			bPaired = true;
			Incoming.Add(MakeShared<FWire>());
		}
	}
};
}

TSharedPtr<VaRest::Net::IWire> UDuoSocketDriver::CreateWire(const FString&, int32) { return MakeShared<Duo::FWire>(); }
TSharedPtr<VaRest::Net::IWire> UDuoRtcDriver::CreateWire(const FString&, int32) { return MakeShared<Duo::FWire>(); }
TSharedPtr<VaRest::Net::IListener> UDuoSocketDriver::CreateListener(int32, const FString&, int32, FString&) { return MakeShared<Duo::FRoom>(); }
TSharedPtr<VaRest::Net::IListener> UDuoRtcDriver::CreateListener(int32, const FString&, int32, FString&) { return MakeShared<Duo::FRoom>(); }

ADuoFlight::EStartup ADuoFlight::Activate(UWorld* World)
{
	const int32 Mode = MAIN_THREAD_EM_ASM_INT({
		try {
			const room = parent !== window && parent.duoFlight && parent.duoFlight(window);
			if (!room) return 0;
			if (!room.ready()) return -1;
			return (room.host ? 1 : 2) + (room.rtc ? 2 : 0);
		} catch { return 0; }
	});
	// Both browsers must be ready before starting Unreal's admission timeout.
	if (Mode < 0) return EStartup::Waiting;
	if (!Mode) return EStartup::Relay;
	const auto* Class = Mode > 2 ? UDuoRtcDriver::StaticClass() : UDuoSocketDriver::StaticClass();
	for (auto& Def : GEngine->NetDriverDefinitions)
	{
		if (Def.DefName == NAME_GameNetDriver)
			Def.DriverClassName = Def.DriverClassNameFallback = FName(*Class->GetPathName());
	}
	if (Mode & 1)
	{
		FURL Url = World->URL;
		Url.Port = 7777;
		if (World->Listen(Url)) World->SpawnActor<ADuoFlight>();
		else MAIN_THREAD_EM_ASM({parent.duoFlight(window)?.failed();});
	}
	else GEngine->SetClientTravel(World, TEXT("127.0.0.1:7777"), TRAVEL_Absolute);
	return EStartup::Playing;
}

ADuoFlight::ADuoFlight()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickInterval = .05f;
	SetNetUpdateFrequency(20.f);
}

void ADuoFlight::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ADuoFlight, Snapshot);
}

void ADuoFlight::ServerFly_Implementation(int32 Position, int32 Stamp, int32 Echo)
{
	if (Position < 0 || Position >= (1 << 30) || Stamp < 0 || Echo < 0) return;
	GuestPosition = Position;
	GuestStamp = Stamp;
	GuestEcho = Echo;
}

void ADuoFlight::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	auto* Driver = GetWorld()->GetNetDriver();
	if (!Driver) return;
	UNetConnection* Conn = Driver->ServerConnection;
	if (HasAuthority())
	{
		if (Driver->ClientConnections.IsEmpty()) return;
		Conn = Driver->ClientConnections[0];
		if (!Conn || !Conn->PlayerController) return;
		if (!GetOwner()) SetOwner(Conn->PlayerController);
	}
	if (!Conn || !GetOwner()) return;
	int32 Local[3]{};
	const int32 RemotePosition = HasAuthority() ? GuestPosition : Snapshot.X;
	const int32 Echo = HasAuthority() ? GuestEcho : Snapshot.W;
	MAIN_THREAD_EM_ASM({
		const room = parent.duoFlight(window);
		if (!room) return;
		const input = room.frame($1, $2, $3, $4, $5, $6);
		HEAP32.set(input, Number($0) >> 2);
	}, Local, RemotePosition, Snapshot.Y, Echo, Conn->InTotalBytes, Conn->OutTotalBytes,
		HasAuthority() ? GuestStamp : Snapshot.Z);
	if (HasAuthority())
		Snapshot = FIntVector4(Local[0], Local[1], Local[2], GuestStamp);
	else ServerFly(Local[0], Local[2], Snapshot.Z);
}
