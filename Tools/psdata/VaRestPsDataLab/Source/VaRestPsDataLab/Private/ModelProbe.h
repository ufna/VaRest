// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "PsDataAPI.h"
#include "PsNetworkData.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "ModelProbe.generated.h"

UCLASS()
class URelayNetworkState : public UPsNetworkData
{
	GENERATED_BODY()
public:
	DMETA(Event)
	DPROP(int32, Challenge);
};

UCLASS()
class URelayNetworkRoot : public UPsDataRoot
{
	GENERATED_BODY()
public:
	DMETA(Strict)
	DPROP(URelayNetworkState*, State);
};

UCLASS()
class ARelayModelMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ARelayModelMode();
};

UCLASS()
class ARelayModelPlayer : public APlayerController
{
	GENERATED_BODY()
public:
	void BeginPlay() override;
	void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	UPROPERTY() TObjectPtr<URelayNetworkRoot> Model;
	int32 Initial = 0;
	FPsDataBind Listener;
	void Synchronized();
	void Changed(UPsDataEvent* Event);
	UFUNCTION(Server, Reliable)
	void ServerReceived(int32 Value);
	UFUNCTION(Client, Reliable)
	void ClientConfirmed(int32 Value);
};
