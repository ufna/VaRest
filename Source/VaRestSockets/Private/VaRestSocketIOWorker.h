// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestSockets.h"
#include "Containers/Deque.h"
#include "HAL/Runnable.h"
#include <atomic>

class ISocketSubsystem;

namespace VaRest::Sockets::Private
{
enum class EMode : uint8 { Client, Listener, Peer, Datagram };

struct FConfig
{
	EMode Mode;
	FIPv4Endpoint Address;
	FTcpOptions Tcp;
	FUdpOptions Udp;

	const FLimits& Limits() const { return Mode == EMode::Datagram ? Udp.Limits : Tcp.Limits; }
	bool Valid() const;
};

struct FMailbox;
struct FDelivery
{
	FNotice Notice;
	TSharedPtr<FMailbox> Child;
	double ElapsedMs = 0;
};

struct FWrite
{
	FIPv4Endpoint To;
	TArray<uint8> Data;
};

/** Only queues cross threads. No owner, callbacks or OS handles live here. */
struct FMailbox
{
	const FConfig Config;
	std::atomic<bool> Canceled{false};
	explicit FMailbox(FConfig&& In);
	~FMailbox();
	static TSharedPtr<FMailbox> Create(FConfig&& In);

	bool Push(FDelivery&& Event);
	bool Pop(FDelivery& Event);
	void Drop(EError Reason);
	void Enable(int32 Attempt);
	int32 Disconnect();
	bool Ready(int32 Attempt);
	ESend Queue(int32 Attempt, FWrite&& Write);
	bool NextWrite(FWrite& Write);
	void Written(int32 Bytes);

private:
	FCriticalSection Lock;
	TDeque<FDelivery> Input;
	TDeque<FWrite> Output;
	bool bReportedLoss = false;
	int32 Queued = 0, Active = 0, Buffered = 0, Writes = 0, Pending = 0;
	uint64 Lost = 0;
	EError LastLoss = EError::None;
};

class FWorker final : public FRunnable
{
public:
	explicit FWorker(ISocketSubsystem& In);
	~FWorker() override;
	bool Start();
	void Add(TSharedPtr<FMailbox> Box);
	void Wake();
	uint32 Run() override;
	void Stop() override;

private:
	ISocketSubsystem& System;
	FCriticalSection Lock;
	TArray<TSharedPtr<FMailbox>> NewChannels;
	std::atomic<bool> Stopping{false};
	FEvent* Signal;
	FRunnableThread* Thread = nullptr;
};
}
