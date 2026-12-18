// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "VaRestClient.h"
#include "VaRestGraphQL.h"
#include "VaRestConnectivity.h"
#include "VaRestSioSocket.h"
#include "VaRestPeer.h"
#if RELAY_NATIVE_SOCKETS
#include "VaRestSockets.h"
#endif
#include "RelayGameMode.generated.h"

USTRUCT()
struct FRelayPilot
{
	GENERATED_BODY()

	UPROPERTY() FString DisplayName;
	UPROPERTY() int32 Level = 0;
	UPROPERTY() bool bOnline = false;
};

/** Retain the three service handles across map travel for the lifetime of the Hub. */
UCLASS()
class URelayServices : public UGameInstanceSubsystem
{
	GENERATED_BODY()
public:
	FVaRestClient Api, Session, Outbox;
};

/** Local, single-player field guide. A single action runs at a time. */
UCLASS()
class ARelayGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	void BeginPlay() override;
	void EndPlay(const EEndPlayReason::Type Reason) override;

private:
	UPROPERTY() TObjectPtr<UObject> ProfileState;
	FVaRestGraphQLHandle Operation;
	void MountPanel();
	void Select(int32 Index);
	void Act();
	void Finish(bool bPassed, const FString& Message);
	void Failure(const FVaRestError& Error);
	void Replay(const FVaRestQueuedResult& Result);
	void SmokeStep();
	void TickWatchdog();
	void PumpPeers();
#if RELAY_NATIVE_SOCKETS
	void RunSocketEcho(bool bUdp);
	void RunDiscovery();
	void RunTelemetry();
	void BroadcastRoom();
	void SendSample();
	bool bLan = false, bAdvertise = false;
	uint8 Room = 0, Sample = 0;
	FIPv4Endpoint BeaconAddress{FIPv4Address::Any, 0};
	VaRest::Sockets::FHandle EchoServer, EchoClient;
	void CloseEcho() { EchoClient.Close(); EchoServer.Close(); }
#else
	void CloseEcho() {}
#endif

	TArray<uint8> Speeds;
	TUniquePtr<IVaRestPeer> Peers[2];
	FTimerHandle PeerTimer;
	double StartedAt = 0, FinishedAt = 0;
	bool bLastOk = false;

	FVaRestClient Api, Session, Outbox;
	TSharedPtr<FVaRestConnectivity> Link;
	TOptional<FVaRestQueuePause> SmokePause;
	double PauseDeadline = 0;
	FVaRestSocket Radio;
	FVaRestSioSocket Dispatch;
	FVaRestRequestHandle Survey;
	TSharedPtr<SWidget> Panel;
	FTimerHandle Watchdog, Driver;
	FString Status, QueueId, QueueError;
	TSet<int32> Passed;
	int32 Current = 0;
	bool bReconnected = false;
	bool bBusy = false;
	bool bPrompt = false;
	bool bSmoke = false;
	bool bWasCapturing = false;
	bool bStopped = false;
};
