// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSockets.h"
#include "VaRestFraming.h"
#include "VaRestNativeTrace.h"

#include "Containers/Ticker.h"
#include "Engine/World.h"
#include "Misc/CoreDelegates.h"
#include "Modules/ModuleManager.h"
#include "SocketSubsystem.h"

namespace VaRest::Sockets
{
const TCHAR* Describe(EError Error)
{
	switch (Error)
	{
	case EError::None: return TEXT("Local close");
	case EError::Socket: return TEXT("Socket creation failed");
	case EError::Configure: return TEXT("Socket option failed");
	case EError::Bind: return TEXT("Bind failed");
	case EError::Listen: return TEXT("Listen failed");
	case EError::Connect: return TEXT("Connection failed");
	case EError::Timeout: return TEXT("Connection timed out");
	case EError::Accept: return TEXT("Accept failed");
	case EError::Receive: return TEXT("Receive failed");
	case EError::Send: return TEXT("Send failed");
	case EError::PeerClosed: return TEXT("Peer disconnected");
	case EError::TruncatedFrame: return TEXT("Incomplete frame at disconnect");
	case EError::MessageTooLarge: return TEXT("Message too large");
	case EError::QueueFull: return TEXT("Queue full");
	case EError::ClientLimit: return TEXT("Client limit reached");
	case EError::Multicast: return TEXT("Multicast configuration failed");
	default: return TEXT("Unknown socket error");
	}
}

namespace Private
{
struct FSession
{
	TSharedPtr<FMailbox> Box;
	TWeakObjectPtr<const UObject> Owner;
	TWeakObjectPtr<UWorld> World;
	TSharedPtr<FHandler> Handler;
	uint64 Parent;
	FNativeTrace Trace;
	FIPv4Endpoint Local{FIPv4Address::Any, 0};

	FSession(TSharedPtr<FMailbox> InBox, const UObject* InOwner, TSharedPtr<FHandler> InHandler, uint64 InParent)
		: Box(MoveTemp(InBox)), Owner(InOwner), World(InOwner->GetWorld()), Handler(MoveTemp(InHandler)),
		  Parent(InParent), Trace{FVaRestTrace::NewSocketId(), Box->Config} {}

	bool Live() const { return Owner.IsValid() && !World.IsStale() && !Box->Canceled.load(); }
	bool Ready() const { return Live() && Trace.Phase == FNativeTrace::EPhase::Open && Box->Ready(Trace.Number); }

	ESend Send(bool bUdp, FIPv4Endpoint To, TConstArrayView<uint8> Bytes)
	{
		const auto& C = Box->Config;
		if (C.Mode == EMode::Listener || bUdp != (C.Mode == EMode::Datagram)) return ESend::WrongMode;
		if (!Ready()) return ESend::NotReady;
		if (bUdp && (!To.Port || To.Address == FIPv4Address::Any ||
			(To.Address == FIPv4Address::LanBroadcast && !C.Udp.bBroadcast))) return ESend::InvalidAddress;
		if (Bytes.Num() > C.Limits().MaxMessageBytes ||
			(!bUdp && ((C.Tcp.Framing == EFraming::Raw && Bytes.IsEmpty()) ||
			 (C.Tcp.Framing == EFraming::Delimited && !CanDelimit(Bytes, C.Tcp.Delimiter))))) return ESend::InvalidMessage;
		FWrite Write{To, {}};
		if (bUdp) Write.Data.Append(Bytes.GetData(), Bytes.Num());
		else Write.Data = Encode(C.Tcp, Bytes);
		return Box->Queue(Trace.Number, MoveTemp(Write));
	}
};

class FNativeModule;
static FNativeModule* Module = nullptr;

class FNativeModule final : public IModuleInterface
{
	TUniquePtr<FWorker> Worker;
	TMap<uint64, TSharedPtr<FSession>> Sessions;
	FTSTicker::FDelegateHandle Ticker;
	int32 Cursor = 0;

	void StartupModule() override
	{
		Module = this;
		// The platform socket subsystem can be loaded on the first Start, after this module.
		FCoreDelegates::OnEnginePreExit.AddRaw(this, &FNativeModule::Shutdown);
	}

	void ShutdownModule() override
	{
		FCoreDelegates::OnEnginePreExit.RemoveAll(this);
		Shutdown();
	}

	void Shutdown()
	{
		if (Module != this) return;
		Module = nullptr;
		if (!Worker) return;
		FTSTicker::RemoveTicker(Ticker);
		FWorldDelegates::OnWorldCleanup.RemoveAll(this);
		FVaRestTrace::OnBuildSnapshot().RemoveAll(this);
		TArray<uint64> Ids;
		Sessions.GetKeys(Ids);
		for (uint64 Id : Ids) Close(Id);
		Worker.Reset();
	}

	void Cleanup(UWorld* World, bool, bool)
	{
		TArray<uint64> Ids;
		for (const auto& Pair : Sessions)
			if (!Pair.Value->Owner.IsValid() || Pair.Value->World == World) Ids.Add(Pair.Key);
		for (uint64 Id : Ids) Close(Id);
	}

	void Snapshot(FVaRestTraceSnapshot& Out)
	{
		for (const auto& Pair : Sessions)
		{
			const auto& T = Pair.Value->Trace;
			Out.Sockets.Add(T.Record(true));
			Out.SocketAttempts.Add(T.Attempt(true));
		}
	}

	TSharedPtr<FSession> Register(TSharedPtr<FMailbox> Box, const UObject* Owner, TSharedPtr<FHandler> Handler, uint64 Parent)
	{
		auto S = MakeShared<FSession>(MoveTemp(Box), Owner, MoveTemp(Handler), Parent);
		Sessions.Add(S->Trace.Id, S);
		S->Trace.Begin();
		return S;
	}

	void Dispatch(TSharedPtr<FSession> S, FDelivery& D)
	{
		auto& N = D.Notice;
		if (D.Child)
		{
			const UObject* Owner = S->Owner.Get();
			if (!Owner) { D.Child->Canceled = true; return; }
			S = Register(MoveTemp(D.Child), Owner, S->Handler, S->Trace.Id);
		}
		auto& T = S->Trace;
		switch (N.Kind)
		{
		case EEvent::Ready:
		case EEvent::Accepted:
			S->Local = N.Local;
			T.Ready(D.ElapsedMs);
			break;
		case EEvent::Message:
			T.Message(N.Bytes.Num(), EVaRestTraceSocketDirection::In);
			break;
		case EEvent::Dropped:
			N.Local = S->Local;
			T.Loss(Describe(N.Error), N.Dropped, true);
			break;
		case EEvent::Retrying:
		case EEvent::Closed:
			T.Loss(TEXT("Abandoned on disconnect"), N.Dropped);
			if (N.Kind == EEvent::Retrying) T.End(N.Error, N.RetryInSeconds);
			else Close(T.Id, N.Error);
			break;
		}
		// Hold the session across reentrant Close / Connect, including in the terminal callback.
		if (S->Owner.IsValid() && (N.Kind == EEvent::Closed || S->Live()))
			(*S->Handler)(FHandle{T.Id}, N);
	}

	bool Tick(float)
	{
		if (Sessions.IsEmpty()) return true;
		TArray<uint64, TInlineAllocator<128>> Ids;
		for (const auto& Pair : Sessions) Ids.Add(Pair.Key);
		int32 Remaining = 512, Bytes = 1024 * 1024;
		for (int32 I = 0; I < Ids.Num() && Remaining > 0 && Bytes > 0; ++I)
		{
			Cursor %= Ids.Num();
			const uint64 Id = Ids[Cursor++];
			auto S = Sessions.FindRef(Id);
			if (!S) continue;
			for (int32 J = 0; J < 32 && Remaining > 0 && Bytes > 0; ++J)
			{
				if (!S->Live()) { Close(Id); break; }
				FDelivery D;
				if (!S->Box->Pop(D)) break;
				--Remaining;
				Bytes -= D.Notice.Bytes.Num();
				Dispatch(S, D);
			}
		}
		return true;
	}

public:
	TSharedPtr<FSession> Find(uint64 Id) const { return Sessions.FindRef(Id); }

	FHandle Start(FConfig&& Config, const UObject* Owner, FHandler Handler)
	{
		if (!::IsValid(Owner) || !Handler || !Config.Valid()) return {};
		auto Box = FMailbox::Create(MoveTemp(Config));
		if (!Box) return {};
		if (!Worker)
		{
			auto* System = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
			if (!System) return {};
			Worker = MakeUnique<FWorker>(*System);
			if (!Worker->Start()) { Worker.Reset(); return {}; }
			FWorldDelegates::OnWorldCleanup.AddRaw(this, &FNativeModule::Cleanup);
			FVaRestTrace::OnBuildSnapshot().AddRaw(this, &FNativeModule::Snapshot);
			Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FNativeModule::Tick));
		}
		auto S = Register(Box, Owner, MakeShared<FHandler>(MoveTemp(Handler)), 0);
		Worker->Add(MoveTemp(Box));
		return {S->Trace.Id};
	}

	void Close(uint64 Id, EError Error = EError::None)
	{
		TSharedPtr<FSession> S;
		if (!Sessions.RemoveAndCopyValue(Id, S)) return;
		S->Box->Canceled = true;
		if (S->Box->Config.Mode == EMode::Listener)
		{
			TArray<uint64> Children;
			for (const auto& Pair : Sessions) if (Pair.Value->Parent == Id) Children.Add(Pair.Key);
			for (uint64 Child : Children) Close(Child);
		}
		S->Trace.End(Error);
		Worker->Wake();
	}

	ESend Send(uint64 Id, bool bUdp, FIPv4Endpoint To, TConstArrayView<uint8> Bytes)
	{
		auto S = Find(Id);
		if (!S) return ESend::NotReady;
		const ESend Result = S->Send(bUdp, To, Bytes);
		if (Result == ESend::Queued)
		{
			Worker->Wake();
			S->Trace.Message(Bytes.Num(), EVaRestTraceSocketDirection::Out);
		}
		else S->Trace.Loss(Result == ESend::QueueFull ? TEXT("Queue full") : TEXT("Send rejected"), 1);
		return Result;
	}
};
}

bool FHandle::IsValid() const
{
	check(IsInGameThread());
	auto S = Private::Module ? Private::Module->Find(Id) : nullptr;
	return S && S->Live();
}

bool FHandle::IsReady() const
{
	check(IsInGameThread());
	auto S = Private::Module ? Private::Module->Find(Id) : nullptr;
	return S && S->Ready();
}

ESend FHandle::Send(TConstArrayView<uint8> Bytes) const
{
	check(IsInGameThread());
	return Private::Module ? Private::Module->Send(Id, false, {FIPv4Address::Any, 0}, Bytes) : ESend::NotReady;
}

ESend FHandle::SendTo(FIPv4Endpoint To, TConstArrayView<uint8> Bytes) const
{
	check(IsInGameThread());
	return Private::Module ? Private::Module->Send(Id, true, To, Bytes) : ESend::NotReady;
}

void FHandle::Close() const
{
	check(IsInGameThread());
	if (Private::Module) Private::Module->Close(Id);
}

FHandle Connect(const UObject* Owner, FIPv4Endpoint Server, FHandler Handler, FTcpOptions Options)
{
	check(IsInGameThread());
	return Private::Module ? Private::Module->Start({Private::EMode::Client, Server, MoveTemp(Options), {}}, Owner, MoveTemp(Handler)) : FHandle{};
}

FHandle Listen(const UObject* Owner, FIPv4Endpoint Local, FHandler Handler, FTcpOptions Options)
{
	check(IsInGameThread());
	return Private::Module ? Private::Module->Start({Private::EMode::Listener, Local, MoveTemp(Options), {}}, Owner, MoveTemp(Handler)) : FHandle{};
}

FHandle BindUdp(const UObject* Owner, FIPv4Endpoint Local, FHandler Handler, FUdpOptions Options)
{
	check(IsInGameThread());
	return Private::Module ? Private::Module->Start({Private::EMode::Datagram, Local, {}, MoveTemp(Options)}, Owner, MoveTemp(Handler)) : FHandle{};
}
}

using FVaRestNativeSocketsModule = VaRest::Sockets::Private::FNativeModule;
IMPLEMENT_MODULE(FVaRestNativeSocketsModule, VaRestSockets)
