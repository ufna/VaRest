// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "DuoFlight.h"
#include "DuoArena.h"
#include "Engine/GameInstance.h"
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
	auto* Instance = World->GetGameInstance();
	auto* Game = Instance->GetSubsystem<UDuoArena>();
	const int32 Mode = MAIN_THREAD_EM_ASM_INT({
		try {
			const room = parent !== window && parent.duoFlight && parent.duoFlight(window);
			if (!room) return 0;
			const start = $0 && room.ready("slate");
			// Bits 4..19 hold the round. Bit 20 marks a loaded game waiting for its peer.
			return (room.host ? 1 : 2) | (room.rtc ? 4 : 0) | (start ? 8 : 0) |
				(room.savedRound << 4) | (room.loaded && !start ? 1 << 20 : 0);
		} catch { return 0; }
	}, Game->bPainted ? 1 : 0);
	if (!Mode) return EStartup::Relay;
	Game->Mount(Instance->GetFirstLocalPlayerController(), (Mode & 1) != 0, (Mode >> 4) & 65535);
	Game->WaitForPeer((Mode & (1 << 20)) != 0);
	// Start admission once both instances have painted their first Slate frame.
	if (!(Mode & 8)) return EStartup::Waiting;
	const auto* Class = (Mode & 4) ? UDuoRtcDriver::StaticClass() : UDuoSocketDriver::StaticClass();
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
	DOREPLIFETIME(ADuoFlight, GuestLocation);
}

static int32 PackDuoPoint(FVector2f P)
{
	return (FMath::RoundToInt(P.X * 32767) << 15) | FMath::RoundToInt(P.Y * 32767);
}

static FVector2f UnpackDuoPoint(int32 Packed)
{
	return FVector2f((Packed >> 15) & 32767, Packed & 32767) / 32767.f;
}

void ADuoFlight::ServerFly_Implementation(int32 Target, int32 Stamp, int32 Echo)
{
	if (Target < 0 || Target >= (1 << 30) || Stamp <= GuestStamp || Echo < 0) return;
	const FVector2f Destination = UnpackDuoPoint(Target);
	if (Destination.X < .089f || Destination.X > .911f || Destination.Y < .229f || Destination.Y > .841f) return;
	GuestTarget = Target;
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
	auto* Instance = GetWorld()->GetGameInstance();
	auto* Game = Instance->GetSubsystem<UDuoArena>();
	if (HasAuthority())
	{
		Game->bLive = GuestStamp != 0;
		if (Game->bLive) Game->AdvanceServer(DeltaSeconds, UnpackDuoPoint(GuestTarget));
		GuestLocation = PackDuoPoint(Game->Ships[1]);
	}
	else
	{
		// Client travel can replace the controller while the game instance survives.
		if (auto* PC = Instance->GetFirstLocalPlayerController()) Game->Mount(PC, false, Snapshot.Y);
		Game->bLive = Snapshot.Z != 0;
		if (Game->bLive)
		{
			Game->Ships[0] = UnpackDuoPoint(Snapshot.X);
			Game->SetRound(Snapshot.Y);
		}
	}
	// The page displays transport statistics and keeps an opaque round checkpoint
	// across driver restarts. It supplies no movement, scoring or render input.
	const int32 Stamp = MAIN_THREAD_EM_ASM_INT({
		const room = parent.duoFlight(window);
		return room ? room.frame($0, $1, $2, $3, $4, $5, $6) : 0;
	}, Game->Round, HasAuthority() ? GuestEcho : Snapshot.W, Conn->InTotalBytes, Conn->OutTotalBytes,
		HasAuthority() ? GuestStamp : Snapshot.Z, Game->Score(0), Game->Score(1));
	if (HasAuthority())
		Snapshot = FIntVector4(PackDuoPoint(Game->Ships[0]), Game->Round, Stamp, GuestStamp);
	else
	{
		ServerFly(PackDuoPoint(Game->Aim), Stamp, Snapshot.Z);
		if (Game->bLive && GuestLocation)
			Game->ReconcileGuest(UnpackDuoPoint(GuestLocation), Snapshot.W, Stamp);
	}
}
