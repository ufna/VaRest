// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "ModelProbe.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "VaRestPsData.h"

ARelayModelMode::ARelayModelMode()
{
	PlayerControllerClass = ARelayModelPlayer::StaticClass();
	DefaultPawnClass = nullptr;
}

void ARelayModelPlayer::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() != NM_DedicatedServer && GetNetMode() != NM_Client) return;
	Model = NewObject<URelayNetworkRoot>(this);
	auto* State = *Model->State;
	if (HasAuthority())
	{
		Initial = FMath::RandRange(1, MAX_int32 / 2);
		State->Challenge = Initial;
	}
	State->OpenConnection(this);
	if (!HasAuthority())
		State->OnSynchronizePromise().Bind(FSimpleDelegate::CreateUObject(this, &ThisClass::Synchronized));
}

void ARelayModelPlayer::Synchronized()
{
	Initial = *Model->State->Challenge;
	if (Initial <= 0) return;
	Listener = Model->State->Challenge.Bind(FPsDataDelegate::CreateUObject(this, &ThisClass::Changed));
	ServerReceived(Initial);
}

void ARelayModelPlayer::Changed(UPsDataEvent*)
{
	if (*Model->State->Challenge == Initial + 1) ServerReceived(Initial + 1);
}

void ARelayModelPlayer::ServerReceived_Implementation(int32 Value)
{
	if (!Model || Value != *Model->State->Challenge) return;
	if (Value == Initial)
	{
		// Deliberately drive a replicated delta through the adapter after the snapshot ack.
		VaRest::PsData::PatchInto(*Model->State).Apply(FVaRestJson::Object().Set(TEXT("Challenge"), Initial + 1));
	}
	else if (Value == Initial + 1)
	{
		UE_LOG(LogTemp, Display, TEXT("VAREST_MODEL_SERVER %s %d"), *GetWorld()->GetNetDriver()->GetClass()->GetName(), Value);
		ClientConfirmed(Value);
	}
}

void ARelayModelPlayer::ClientConfirmed_Implementation(int32 Value)
{
	if (Model && Value == Initial + 1 && *Model->State->Challenge == Value)
		UE_LOG(LogTemp, Display, TEXT("VAREST_MODEL_CLIENT %s %d"), *GetWorld()->GetNetDriver()->GetClass()->GetName(), Value);
}

void ARelayModelPlayer::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Model)
	{
		Listener.Unbind();
		Model->State->CloseConnection(this);
		Model = nullptr;
	}
	Super::EndPlay(Reason);
}
