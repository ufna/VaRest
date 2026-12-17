// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "NetProbe.generated.h"

UCLASS()
class ANetProbeMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ANetProbeMode();
	void PostLogin(APlayerController* Player) override;
};

UCLASS()
class ANetProbePlayer : public APlayerController
{
	GENERATED_BODY()
public:
	UPROPERTY(ReplicatedUsing=OnRep_Challenge)
	int32 Challenge = 0;
	UFUNCTION()
	void OnRep_Challenge();
	UFUNCTION(Server, Reliable)
	void ServerEcho(int32 Value);
	UFUNCTION(Client, Reliable)
	void ClientConfirm(int32 Value);
};
