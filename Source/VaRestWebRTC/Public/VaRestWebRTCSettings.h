// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "VaRestWebRTCSettings.generated.h"

/** Defaults for new WebRTC peers. Changes leave existing connections alone. */
UCLASS(config = Engine, defaultconfig, meta = (DisplayName = "VaRest WebRTC"))
class VARESTWEBRTC_API UVaRestWebRTCSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UVaRestWebRTCSettings();

	/** Optional stun:host:port URLs for discovering public addresses. Supply TURN credentials at runtime only. */
	UPROPERTY(config, EditAnywhere, Category = "Peer discovery", meta = (DisplayName = "STUN servers"))
	TArray<FString> StunServers;

	/** The largest binary message accepted in either direction. Set the same limit on both peers. */
	UPROPERTY(config, EditAnywhere, Category = "Data channel", meta = (ClampMin = "1", ClampMax = "16384"))
	int32 MaxMessageBytes = 16384;

	/** Send returns false when this peer's outgoing buffer would exceed this budget. Retry after it drains. */
	UPROPERTY(config, EditAnywhere, Category = "Data channel", meta = (ClampMin = "16384", ClampMax = "16777216"))
	int32 MaxBufferedBytes = 262144;

	/** Maximum events waiting for Poll. Overflow closes the peer with an error. */
	UPROPERTY(config, EditAnywhere, Category = "Data channel", meta = (ClampMin = "4", ClampMax = "1024"))
	int32 MaxPendingEvents = 128;
};
