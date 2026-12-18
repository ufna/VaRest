// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IPv4/IPv4Endpoint.h"

/** Native IPv4 sockets. All public calls and notifications run on the game thread. */
namespace VaRest::Sockets
{
enum class EFraming : uint8
{
	Raw,        // One callback per read. TCP may split or combine writes.
	Length32,   // Four-byte big-endian payload length, excluding the prefix.
	Delimited   // The delimiter is appended on send and removed on receive.
};

struct FLimits
{
	int32 MaxMessageBytes = 1024 * 1024;
	int32 MaxQueuedBytes = 4 * 1024 * 1024; // Per direction, per socket. Includes outbound framing.
	int32 MaxQueuedMessages = 256;
	uint64 ScopeId = 0; // Inspector scope. Use the same ID as your VaRest hub.
};

struct FTcpOptions
{
	FLimits Limits;
	EFraming Framing = EFraming::Raw;
	TArray<uint8> Delimiter = { '\n' };
	bool bNoDelay = true;
	int32 MaxClients = 32;          // Listener only. Accepted connections inherit framing and limits.
	double ConnectTimeout = 10.0; // Seconds per attempt.
	int32 MaxRetries = 0;          // Outgoing connections only, total budget over the handle's lifetime.
	double RetryDelay = 0.25;      // Initial delay in seconds. Doubles up to 30 seconds.
};

struct FUdpOptions
{
	FLimits Limits{65507, 1024 * 1024, 256};
	bool bBroadcast = false;
	bool bReuseAddress = false;
	/** Optional receive group. Bind to Any and the group port to receive multicast. */
	FIPv4Address MulticastGroup = FIPv4Address::Any;
	FIPv4Address MulticastInterface = FIPv4Address::Any;
	uint8 MulticastTtl = 1;
	bool bMulticastLoopback = true;
};

enum class EEvent : uint8 { Ready, Accepted, Message, Retrying, Dropped, Closed };
enum class EError : uint8
{
	None, Socket, Configure, Bind, Listen, Connect, Timeout, Accept, Receive, Send,
	PeerClosed, TruncatedFrame, MessageTooLarge, QueueFull, ClientLimit, Multicast
};
enum class ESend : uint8 { Queued, NotReady, WrongMode, InvalidMessage, InvalidAddress, QueueFull };

struct FNotice
{
	EEvent Kind = EEvent::Closed;
	EError Error = EError::None;
	FIPv4Endpoint Local{FIPv4Address::Any, 0};
	FIPv4Endpoint Remote{FIPv4Address::Any, 0}; // UDP sender or TCP peer.
	TArray<uint8> Bytes;
	int32 Attempt = 1;
	double RetryInSeconds = 0;
	uint64 Dropped = 0; // Dropped datagrams, refused peers, or outstanding writes abandoned on disconnect.
};

/**
 * Copyable identity. Keep it to send or cancel. The module owns the socket until
 * Close(), a terminal event, world cleanup or expiration of the weak owner.
 */
struct VARESTSOCKETS_API FHandle
{
	uint64 Id = 0;
	bool IsValid() const;
	bool IsReady() const;
	ESend Send(TConstArrayView<uint8> Bytes) const;
	ESend SendTo(FIPv4Endpoint Destination, TConstArrayView<uint8> Bytes) const;
	/** Cancel immediately, including queued callbacks and listener children. Does not flush writes. */
	void Close() const;
};

/** Accepted and subsequent client events carry that client's handle. Copy data needed after return. */
using FHandler = TFunction<void(FHandle, const FNotice&)>;

/** Invalid options or lack of capacity return an invalid handle. Socket errors arrive asynchronously. */
VARESTSOCKETS_API FHandle Connect(const UObject* Owner, FIPv4Endpoint Server, FHandler Handler, FTcpOptions Options = {});
VARESTSOCKETS_API FHandle Listen(const UObject* Owner, FIPv4Endpoint Local, FHandler Handler, FTcpOptions Options = {});
VARESTSOCKETS_API FHandle BindUdp(const UObject* Owner, FIPv4Endpoint Local, FHandler Handler, FUdpOptions Options = {});
VARESTSOCKETS_API const TCHAR* Describe(EError Error);
}
