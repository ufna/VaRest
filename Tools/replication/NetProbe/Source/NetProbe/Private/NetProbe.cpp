// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "NetProbe.h"
#include "VaRestNetDriver.h"
#include "Net/UnrealNetwork.h"
#include "Engine/World.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, NetProbe)

ANetProbeMode::ANetProbeMode()
{
	PlayerControllerClass = ANetProbePlayer::StaticClass();
	DefaultPawnClass = nullptr;
}

void ANetProbeMode::PostLogin(APlayerController* Player)
{
	Super::PostLogin(Player);
	CastChecked<ANetProbePlayer>(Player)->Challenge = FMath::RandRange(1, MAX_int32 / 2);
}

void ANetProbePlayer::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ANetProbePlayer, Challenge);
}

void ANetProbePlayer::OnRep_Challenge()
{
	if (GetNetMode() == NM_Client && Challenge > 0) ServerEcho(Challenge);
}

void ANetProbePlayer::ServerEcho_Implementation(int32 Value)
{
	if (GetNetMode() == NM_DedicatedServer && Challenge > 0 && Challenge == Value)
	{
		UE_LOG(LogTemp, Display, TEXT("VAREST_NET_SERVER %s %d"), *GetWorld()->GetNetDriver()->GetClass()->GetName(), Challenge);
		ClientConfirm(Challenge + 1);
	}
}

void ANetProbePlayer::ClientConfirm_Implementation(int32 Value)
{
	if (GetNetMode() == NM_Client && Challenge > 0 && Value == Challenge + 1)
		UE_LOG(LogTemp, Display, TEXT("VAREST_NET_CLIENT %s %d"), *GetWorld()->GetNetDriver()->GetClass()->GetName(), Challenge);
}
