// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "VaRestPeer.h"
#include "VaRestNetWire.h"
#include "VaRestNetDriver.generated.h"

class FVaRestNetState;

UCLASS(Transient)
class VARESTNETDRIVER_API UVaRestNetConnection final : public UNetConnection
{
	GENERATED_BODY()
public:
	void InitLocalConnection(UNetDriver*, FSocket*, const FURL&, EConnectionState, int32, int32) override;
	void InitRemoteConnection(UNetDriver*, FSocket*, const FURL&, const FInternetAddr&, EConnectionState, int32, int32) override;
	void LowLevelSend(void*, int32, FOutPacketTraits&) override;
	FString LowLevelGetRemoteAddress(bool bAppendPort = false) override;
	FString LowLevelDescribe() override;
};

/** One Unreal packet per binary message. Unreal owns the handshake, actor channels and RPC reliability. */
UCLASS(Abstract, Transient, Config=Engine)
class VARESTNETDRIVER_API UVaRestNetDriver : public UNetDriver
{
	GENERATED_BODY()
public:
	UVaRestNetDriver(const FObjectInitializer& Initializer);

	/** Exact browser origins permitted by the loopback listener. Empty permits loopback HTTP origins only. */
	UPROPERTY(Config)
	TArray<FString> AllowedOrigins;

	/** Limit includes handshakes and established peers. */
	UPROPERTY(Config)
	int32 MaxPeers = 32;

	bool IsAvailable() const override;
	bool InitConnect(FNetworkNotify*, const FURL&, FString&) override;
	bool InitListen(FNetworkNotify*, FURL&, bool, FString&) override;
	void TickDispatch(float) override;
	void LowLevelSend(TSharedPtr<const FInternetAddr>, void*, int32, FOutPacketTraits&) override;
	FString LowLevelGetNetworkNumber() override;
	void LowLevelDestroy() override;
	bool IsNetResourceValid() override;
	ISocketSubsystem* GetSocketSubsystem() override;

	/** Override to supply short-lived TURN credentials. Both endpoints must use UnreliableUnordered. */
	virtual TUniquePtr<IVaRestPeer> CreateReplicationPeer();

protected:
	/** Replace the default dialer and listener for an authenticated room or a custom signaling service. */
	virtual TSharedPtr<VaRest::Net::IWire> CreateWire(const FString& Endpoint, int32 Limit);
	virtual TSharedPtr<VaRest::Net::IListener> CreateListener(int32 Port, const FString& Path, int32 Limit, FString& Error);

private:
	friend class UVaRestNetConnection;
	TSharedPtr<FVaRestNetState> State;
	void Transmit(const FInternetAddr&, const uint8*, int32);
	void Receive(const TSharedRef<FInternetAddr>&, TArray<uint8>&);
};

/** Binary WebSocket replication. Use a TLS reverse proxy for remote clients. */
UCLASS(Transient, Config=Engine)
class VARESTNETDRIVER_API UVaRestWebSocketNetDriver : public UVaRestNetDriver
{
	GENERATED_BODY()
};

/** WebSocket signaling followed by an unordered WebRTC DataChannel. */
UCLASS(Transient, Config=Engine)
class VARESTNETDRIVER_API UVaRestWebRTCNetDriver : public UVaRestNetDriver
{
	GENERATED_BODY()
};
