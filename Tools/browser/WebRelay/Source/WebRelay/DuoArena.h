// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "DuoArena.generated.h"

class APlayerController;
class SWidget;

/** The viewport persists across client travel. A new Wasm instance gets a new match. */
UCLASS()
class UDuoArena final : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	void Mount(APlayerController* PC, bool bFirstPlayer, int32 SavedRound);
	void WaitForPeer(bool bWaiting);
	void Deinitialize() override;
	void SetRound(int32 Value);
	void AdvanceServer(float Seconds, FVector2f GuestTarget);
	FVector2f AdvanceLocal(float Seconds);
	void ReconcileGuest(FVector2f Position, int32 Acknowledged, int32 Sent);
	void AimAt(FVector2f Target);
	FVector2f Spark() const;
	int32 Score(int32 Index) const { return (Round >> (Index * 4)) & 15; }
	int32 Winner() const { return Score(0) == 5 ? 1 : Score(1) == 5 ? 2 : 0; }

	FVector2f Ships[2] = {{.23f,.55f},{.77f,.55f}};
	FVector2f Aim = Ships[0];
	FVector2f Burst = FVector2f::ZeroVector;
	double ChangedAt = -10;
	int32 Local = 0;
	int32 Round = 0;
	bool bLive = false;
	bool bPainted = false;
private:
	struct FLocalMove
	{
		FVector2f Target;
		float Seconds;
		int32 AfterSend;
	};
	TArray<FLocalMove> Pending;
	int32 LastSent = 0;
	int32 LastAck = 0;
	FVector2f Correction = FVector2f::ZeroVector;

	TSharedPtr<SWidget> View;
	TWeakObjectPtr<APlayerController> Controller;
	bool bWasWorldRenderingDisabled = false;
	TOptional<float> PreviousMaxFPS;
};
