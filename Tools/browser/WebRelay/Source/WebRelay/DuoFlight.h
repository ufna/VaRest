// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "VaRestNetDriver.h"
#include "DuoFlight.generated.h"

// A browser can't accept TCP sockets. Both clients dial the room service.
// Only the two demo subclasses substitute the room for the default socket.
UCLASS(Transient)
class UDuoSocketDriver final : public UVaRestWebSocketNetDriver
{
	GENERATED_BODY()
protected:
	TSharedPtr<VaRest::Net::IWire> CreateWire(const FString&, int32) override;
	TSharedPtr<VaRest::Net::IListener> CreateListener(int32, const FString&, int32, FString&) override;
};

UCLASS(Transient)
class UDuoRtcDriver final : public UVaRestWebRTCNetDriver
{
	GENERATED_BODY()
protected:
	TSharedPtr<VaRest::Net::IWire> CreateWire(const FString&, int32) override;
	TSharedPtr<VaRest::Net::IListener> CreateListener(int32, const FString&, int32, FString&) override;
};

UCLASS()
class ADuoFlight final : public AActor
{
	GENERATED_BODY()
public:
	ADuoFlight();
	void Tick(float DeltaSeconds) override;
	enum class EStartup { Relay, Waiting, Playing };
	static EStartup Activate(UWorld* World);
private:
	// Position packs two 15-bit coordinates. The board contains both scores.
	UPROPERTY(Replicated)
	FIntVector4 Snapshot = FIntVector4(0, 0, 0, 0);

	UFUNCTION(Server, Unreliable)
	void ServerFly(int32 Position, int32 Stamp, int32 Echo);

	int32 GuestPosition = 0, GuestStamp = 0, GuestEcho = 0;
};
