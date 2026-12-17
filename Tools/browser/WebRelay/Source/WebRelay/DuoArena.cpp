// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "DuoArena.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/PlayerController.h"
#include "Widgets/SWidget.h"

TSharedRef<SWidget> MakeDuoView(UDuoArena& Match);

void UDuoArena::Mount(APlayerController* PC, bool bFirstPlayer, int32 SavedRound)
{
	if (!View)
	{
		Local = bFirstPlayer ? 0 : 1;
		Aim = Ships[Local];
		SetRound(SavedRound);
		View = MakeDuoView(*this);
		auto* Viewport = GetGameInstance()->GetGameViewportClient();
		// Slate covers the entire viewport. Skip the unused 3D scene, especially
		// when two local game windows share a GPU. The world still ticks.
		bWasWorldRenderingDisabled = Viewport->bDisableWorldRendering;
		Viewport->bDisableWorldRendering = true;
		Viewport->AddViewportWidgetContent(View.ToSharedRef(), 10);
	}
	if (Controller.Get() != PC)
	{
		Controller = PC;
		PC->SetShowMouseCursor(true);
		PC->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(View).SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock));
	}
}

void UDuoArena::WaitForPeer(bool bWaiting)
{
	// Chromium can share one GPU process between both players. Give the
	// second device time to initialize while our viewport waits for admission.
	if (!GEngine || bWaiting == PreviousMaxFPS.IsSet()) return;
	if (bWaiting)
	{
		PreviousMaxFPS = GEngine->GetMaxFPS();
		GEngine->SetMaxFPS(5.f);
	}
	else
	{
		GEngine->SetMaxFPS(PreviousMaxFPS.GetValue());
		PreviousMaxFPS.Reset();
	}
}

void UDuoArena::Deinitialize()
{
	WaitForPeer(false);
	if (View)
	{
		if (auto* Viewport = GetGameInstance()->GetGameViewportClient())
		{
			Viewport->RemoveViewportWidgetContent(View.ToSharedRef());
			Viewport->bDisableWorldRendering = bWasWorldRenderingDisabled;
		}
		View.Reset();
	}
	Super::Deinitialize();
}

FVector2f UDuoArena::Spark() const
{
	static const FVector2f Targets[] = {{.5f,.51f},{.72f,.31f},{.34f,.73f},{.21f,.36f},{.81f,.69f},
		{.45f,.29f},{.59f,.77f},{.22f,.58f},{.62f,.45f},{.4f,.6f}};
	return Targets[(Round >> 8) % UE_ARRAY_COUNT(Targets)];
}

void UDuoArena::SetRound(int32 Value)
{
	// Low nibbles are the two scores. The high byte selects the next spark.
	if (Value == Round || Value < 0 || Value > 65535 || (Value & 15) > 5 || ((Value >> 4) & 15) > 5) return;
	Burst = Spark();
	ChangedAt = FPlatformTime::Seconds();
	Round = Value;
}

void UDuoArena::AimAt(FVector2f Target)
{
	Aim.X = FMath::Clamp(Target.X, .09f, .91f);
	Aim.Y = FMath::Clamp(Target.Y, .23f, .84f);
}

static float ArenaDistance(FVector2f D)
{
	return FVector2f(1.5f * D.X, D.Y).Size();
}

static FVector2f FlyTowards(FVector2f From, FVector2f Target, float Seconds)
{
	const float Step = 1.55f * FMath::Clamp(Seconds, 0.f, .08f);
	const FVector2f Delta = Target - From;
	return From + Delta * FMath::Min(1.f, Step / FMath::Max(.001f, ArenaDistance(Delta)));
}

FVector2f UDuoArena::AdvanceLocal(float Seconds)
{
	// Slate samples input every frame, independently of the 20 Hz actor tick.
	Ships[Local] = FlyTowards(Ships[Local], Aim, Seconds);
	if (!bLive) return Ships[Local];

	// Keep just the recent frames. An ack older than this window is ignored.
	constexpr int32 MaxFrames = 256;
	if (Pending.Num() >= MaxFrames) Pending.RemoveAt(0, MaxFrames / 2, EAllowShrinking::No);
	Pending.Add(FLocalMove{Aim, Seconds, LastSent});
	Correction *= FMath::Exp(-18.f * Seconds);
	return Ships[Local] + Correction;
}

void UDuoArena::ReconcileGuest(FVector2f Position, int32 Acknowledged, int32 Sent)
{
	LastSent = Sent;
	if (Acknowledged <= LastAck) return;
	LastAck = Acknowledged;
	if (!Pending.IsEmpty() && Acknowledged < Pending[0].AfterSend) return;

	// The server already applied the target sent with this stamp. Replay all
	// input sampled since that send, including frames before the next RPC.
	Pending.RemoveAll([Acknowledged](const FLocalMove& Move) { return Move.AfterSend < Acknowledged; });
	for (const FLocalMove& Move : Pending)
		Position = FlyTowards(Position, Move.Target, Move.Seconds);

	// Correct the simulation now. Ease only the visual error, never new input.
	Correction += Ships[1] - Position;
	Ships[1] = Position;
}

void UDuoArena::AdvanceServer(float Seconds, FVector2f GuestTarget)
{
	// Only the listen server tests collisions, awards points and resets rounds.
	Ships[0] = FlyTowards(Ships[0], Aim, Seconds);
	Ships[1] = FlyTowards(Ships[1], GuestTarget, Seconds);
	const int32 Next = (Round + 256) & 0xff00;
	if (Winner())
	{
		if (FPlatformTime::Seconds() - ChangedAt >= 2.4) SetRound(Next);
		return;
	}
	const float A = ArenaDistance(Ships[0] - Spark());
	const float B = ArenaDistance(Ships[1] - Spark());
	if (FMath::Min(A, B) < .078f) SetRound(Next + (Round & 255) + (A <= B ? 1 : 16));
}
