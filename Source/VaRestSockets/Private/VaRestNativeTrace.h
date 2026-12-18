// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestSocketIOWorker.h"
#include "VaRestTrace.h"
#include "HAL/PlatformTime.h"

namespace VaRest::Sockets::Private
{
// Metadata only. A binary protocol can carry arbitrary secrets, even in the first few bytes.
struct FNativeTrace
{
	using EPhase = EVaRestTraceSocketAttemptPhase;
	uint64 Id;
	const FConfig& Config;
	EPhase Phase = EPhase::Connecting;
	int32 Number = 1;
	double ConnectMs = 0, Delay = 0;

	bool Active() const { return FVaRestTrace::Detail() != EVaRestTraceDetail::None || FVaRestTrace::IsAttachingOnGT(); }

	template<class T> static void Emit(EVaRestTraceKind Kind, T Record)
	{
		FVaRestTrace::EmitAfterAttachmentOnGT(Kind, FPlatformTime::Seconds(),
			FVaRestTracePayload(TInPlaceType<T>(), MoveTemp(Record)), EVaRestTraceSource::Socket);
	}

	const TCHAR* Codec() const
	{
		if (Config.Mode == EMode::Datagram) return TEXT("Datagram");
		switch (Config.Tcp.Framing)
		{
		case EFraming::Length32: return TEXT("Length32");
		case EFraming::Delimited: return TEXT("Delimited");
		default: return TEXT("Raw");
		}
	}

	FVaRestTraceSocket Record(bool bPartial) const
	{
		FVaRestTraceSocket S;
		S.SocketId = Id;
		S.ScopeId = Config.Limits().ScopeId;
		S.Protocol = Config.Mode == EMode::Datagram ? TEXT("UDP") : TEXT("TCP");
		switch (Config.Mode)
		{
		case EMode::Client: S.Name = TEXT("Client"); break;
		case EMode::Listener: S.Name = TEXT("Listener"); break;
		case EMode::Peer: S.Name = TEXT("Accepted"); break;
		case EMode::Datagram: S.Name = TEXT("Datagram"); break;
		}
		S.Entry = Codec();
		S.Url = FString::Printf(TEXT("%s://%s/%llu"), Config.Mode == EMode::Datagram ? TEXT("udp") : TEXT("tcp"),
			*S.Name.ToString().ToLower(), Id);
		S.bReady = Phase == EPhase::Open;
		S.State = S.bReady ? TEXT("Ready") : Phase == EPhase::Closed ? TEXT("Closed") : TEXT("Opening");
		S.CurrentAttemptId = Number;
		S.bPartial = bPartial;
		return S;
	}

	FVaRestTraceSocketAttempt Attempt(bool bPartial = false) const
	{
		FVaRestTraceSocketAttempt A;
		A.SocketId = Id;
		A.AttemptId = Number;
		A.Phase = Phase;
		A.Protocol = Codec();
		A.ConnectMs = ConnectMs;
		A.bPartial = bPartial;
		A.GapBefore = Delay > 0 ? EVaRestTraceSocketGap::Backoff : EVaRestTraceSocketGap::None;
		A.GapSeconds = Delay;
		return A;
	}

	void Begin() const
	{
		if (!Active()) return;
		Emit(EVaRestTraceKind::Socket, Record(false));
		Emit(EVaRestTraceKind::SocketAttempt, Attempt());
	}

	void Ready(double Ms)
	{
		Phase = EPhase::Open;
		ConnectMs = Ms;
		if (Active()) Emit(EVaRestTraceKind::SocketAttempt, Attempt());
	}

	void Message(int32 Bytes, EVaRestTraceSocketDirection Direction) const
	{
		if (!Active()) return;
		FVaRestTraceSocketFrame F;
		F.SocketId = Id;
		F.AttemptId = Number;
		F.FrameId = FVaRestTrace::NewSocketFrameId();
		F.Dir = Direction;
		F.Kind = EVaRestTraceSocketFrameKind::Binary;
		F.Excerpt.Kind = EVaRestExcerptKind::Binary;
		F.Bytes = F.Excerpt.TotalBytes = Bytes;
		F.Channel = Codec();
		F.ProtocolTag = Config.Mode == EMode::Datagram ? TEXT("UDP") : TEXT("TCP");
		if (Direction == EVaRestTraceSocketDirection::In) F.ReceivedAt = FPlatformTime::Seconds();
		else F.CalledAt = FPlatformTime::Seconds();
		Emit(EVaRestTraceKind::SocketFrame, MoveTemp(F));
	}

	void Loss(const TCHAR* Reason, uint64 Count, bool bIncoming = false) const
	{
		if (!Active() || !Count) return;
		FVaRestTraceSocketNote N;
		N.SocketId = Id;
		N.AttemptId = Number;
		N.Kind = bIncoming ? EVaRestTraceSocketNoteKind::ReceiveDropped : EVaRestTraceSocketNoteKind::SendDropped;
		N.Message = Reason;
		N.Count = int64(FMath::Min(Count, uint64(MAX_int64)));
		Emit(EVaRestTraceKind::SocketNote, MoveTemp(N));
	}

	void End(EError Error = EError::None, double RetryDelay = 0)
	{
		Phase = EPhase::Closed;
		if (Active())
		{
			auto A = Attempt();
			A.Close.By = Error == EError::None ? EVaRestTraceSocketCloseBy::Client : EVaRestTraceSocketCloseBy::Transport;
			A.Close.bClean = Error == EError::None || Error == EError::PeerClosed;
			A.Close.Reason = Describe(Error);
			A.Close.bWillReconnect = RetryDelay > 0;
			A.Close.Delay = RetryDelay;
			if (!A.Close.bClean)
			{
				A.Close.Failure = FName(Describe(Error));
				A.Close.ErrorKind = EVaRestErrorKind::Connection;
			}
			Emit(EVaRestTraceKind::SocketAttempt, MoveTemp(A));
		}
		if (RetryDelay > 0)
		{
			Phase = EPhase::Connecting;
			++Number;
			ConnectMs = 0;
			Delay = RetryDelay;
			if (Active()) Emit(EVaRestTraceKind::SocketAttempt, Attempt());
		}
		else if (Active())
		{
			auto S = Record(false);
			S.Phase = EVaRestTraceSocketLifecycle::Released;
			Emit(EVaRestTraceKind::Socket, MoveTemp(S));
		}
	}
};
}
