// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"

enum class EVaRestPeerDelivery : uint8 { ReliableOrdered, UnreliableUnordered };

enum class EVaRestPeerEvent : uint8 { Offer, Answer, Open, Message, Error, Closed };

struct FVaRestPeerEvent
{
	EVaRestPeerEvent Kind = EVaRestPeerEvent::Closed;
	FString Description;
	TArray<uint8> Bytes;
};

struct FVaRestIceServer
{
	FString Url;
	FString Username;
	FString Credential;
};

/**
 * One negotiated binary DataChannel (id 0). Game-thread only.
 * Forward Offer/Answer descriptions over your authenticated signaling service.
 * Poll both peers each frame. Close and destroy before unloading the module.
 */
class VARESTWEBRTC_API IVaRestPeer
{
public:
	/** Use the project's STUN URLs. Invalid project entries fail creation. */
	static TUniquePtr<IVaRestPeer> Create();
	/** Both ends must choose the same delivery policy for this negotiated channel. */
	static TUniquePtr<IVaRestPeer> CreateWithProjectDefaults(EVaRestPeerDelivery Delivery);
	/** Override project discovery, including an explicit empty list for local-only tests. Pass the Hub scope to group peers with that game instance in the Inspector. */
	static TUniquePtr<IVaRestPeer> Create(TConstArrayView<FVaRestIceServer> Servers, uint64 ScopeId = 0,
		EVaRestPeerDelivery Delivery = EVaRestPeerDelivery::ReliableOrdered);
	virtual ~IVaRestPeer() = default;
	virtual bool StartOffer() = 0;
	virtual bool AcceptOffer(const FString& Sdp) = 0;
	virtual bool AcceptAnswer(const FString& Sdp) = 0;
	virtual bool Poll(FVaRestPeerEvent& Event) = 0;
	/** False for closed, empty, over the project message limit, or backpressured sends. */
	virtual bool Send(TConstArrayView<uint8> Payload) = 0;
	virtual void Close() = 0;
};
