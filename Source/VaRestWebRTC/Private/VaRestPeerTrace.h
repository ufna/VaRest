// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "VaRestTrace.h"

namespace VaRest::Rtc
{
// Game thread only. Keep the same identity across late attachment and live messages.
// No session descriptions, ICE addresses, server URLs or credentials enter these records.
class FPeerTrace
{
	using EPhase = EVaRestTraceSocketAttemptPhase;
	uint64 Id = 0, Scope = 0;
	double Started = 0, ConnectMs = 0;
	EPhase Phase = EPhase::Connecting;
	FDelegateHandle Snapshot;
	FString Role, Path;
	double Rtt = -1;

	template<class T> static void Emit(EVaRestTraceKind Kind, T Record)
	{
		FVaRestTrace::EmitAfterAttachmentOnGT(Kind, FPlatformTime::Seconds(),
			FVaRestTracePayload(TInPlaceType<T>(), MoveTemp(Record)), EVaRestTraceSource::Socket);
	}

	FVaRestTraceSocket Record(bool bPartial) const
	{
		FVaRestTraceSocket S;
		S.SocketId = Id;
		S.ScopeId = Scope;
		S.Protocol = TEXT("WebRTC");
		S.Name = TEXT("DataChannel");
		S.Entry = TEXT("varest");
		S.Url = FString::Printf(TEXT("webrtc://peer/%llu/varest"), Id);
		S.bReady = Phase == EPhase::Open;
		S.State = S.bReady ? TEXT("Connected") : Phase == EPhase::Closed ? TEXT("Closed") : TEXT("Connecting");
		S.CurrentAttemptId = 1;
		S.bPartial = bPartial;
		return S;
	}

	FVaRestTraceSocketAttempt Attempt(bool bPartial) const
	{
		FVaRestTraceSocketAttempt A;
		A.SocketId = Id;
		A.AttemptId = 1;
		A.Phase = Phase;
		A.Protocol = Role;
		A.ConnectMs = ConnectMs;
		A.bPartial = bPartial;
		return A;
	}

	FVaRestTraceSocketNote Note(const FString& Text, double Seconds = -1) const
	{
		FVaRestTraceSocketNote N;
		N.Kind = EVaRestTraceSocketNoteKind::Peer;
		N.SocketId = Id;
		N.AttemptId = 1;
		N.Message = Text;
		N.Rtt = Seconds;
		return N;
	}

public:
	bool Active() const { return Id && (FVaRestTrace::Detail() != EVaRestTraceDetail::None || FVaRestTrace::IsAttachingOnGT()); }

	void Begin(uint64 ScopeId)
	{
		Id = FVaRestTrace::NewSocketId();
		if (!Id) return;
		Scope = ScopeId;
		Snapshot = FVaRestTrace::OnBuildSnapshot().AddLambda([this](FVaRestTraceSnapshot& Out)
		{
			Out.Sockets.Add(Record(true));
			Out.SocketAttempts.Add(Attempt(true));
			if (!Path.IsEmpty()) Out.SocketNotes.Add(Note(Path, Rtt));
		});
		if (Active())
		{
			Emit(EVaRestTraceKind::Socket, Record(false));
			Emit(EVaRestTraceKind::SocketAttempt, Attempt(false));
		}
	}

	void Signal(const TCHAR* Text) const
	{
		if (Active()) Emit(EVaRestTraceKind::SocketNote, Note(Text));
	}

	void Start(bool bCaller)
	{
		Role = bCaller ? TEXT("Offerer") : TEXT("Answerer");
		Started = FPlatformTime::Seconds();
		Signal(bCaller ? TEXT("Creating offer") : TEXT("Received offer"));
	}

	void Open()
	{
		Phase = EPhase::Open;
		ConnectMs = (FPlatformTime::Seconds() - Started) * 1000;
		if (Active()) Emit(EVaRestTraceKind::SocketAttempt, Attempt(false));
	}

	void UpdatePath(FString Route, double Seconds)
	{
		if (Route == Path && Seconds == Rtt) return;
		Path = MoveTemp(Route);
		Rtt = Seconds;
		if (Active()) Emit(EVaRestTraceKind::SocketNote, Note(Path, Seconds));
	}

	void Message(TConstArrayView<uint8> Bytes, EVaRestTraceSocketDirection Dir) const
	{
		if (!Active()) return;
		FVaRestTraceSocketFrame F;
		F.SocketId = Id;
		F.AttemptId = 1;
		F.FrameId = FVaRestTrace::NewSocketFrameId();
		if (!F.FrameId) return;
		F.Dir = Dir;
		F.Kind = EVaRestTraceSocketFrameKind::Binary;
		F.Channel = TEXT("varest");
		F.ProtocolTag = TEXT("WebRTC");
		const double Now = FPlatformTime::Seconds();
		if (Dir == EVaRestTraceSocketDirection::In) F.ReceivedAt = Now;
		else F.CalledAt = Now;
		FVaRestTrace::EmitSocketFrame(Now, MoveTemp(F), Bytes, nullptr);
	}

	bool Drop(const TCHAR* Reason) const
	{
		if (Active())
		{
			auto N = Note(Reason);
			N.Kind = EVaRestTraceSocketNoteKind::SendDropped;
			N.Count = 1;
			N.Channel = TEXT("varest");
			Emit(EVaRestTraceKind::SocketNote, MoveTemp(N));
		}
		return false;
	}

	void Finish(const FString& Reason, bool bLocal, bool bError)
	{
		if (!Id) return;
		FVaRestTrace::OnBuildSnapshot().Remove(Snapshot);
		Phase = EPhase::Closed;
		if (Active())
		{
			auto A = Attempt(false);
			A.Close.By = bLocal ? EVaRestTraceSocketCloseBy::Client : EVaRestTraceSocketCloseBy::Transport;
			A.Close.bClean = !bError;
			A.Close.Reason = Reason;
			if (bError)
			{
				A.Close.Failure = TEXT("PeerError");
				A.Close.ErrorKind = EVaRestErrorKind::Connection;
			}
			auto S = Record(false);
			S.Phase = EVaRestTraceSocketLifecycle::Released;
			Id = 0;
			Emit(EVaRestTraceKind::SocketAttempt, MoveTemp(A));
			Emit(EVaRestTraceKind::Socket, MoveTemp(S));
		}
		Id = 0;
	}
};
}
