// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSocketIOWorker.h"
#include "VaRestFraming.h"

#include "HAL/Event.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/RunnableThread.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

namespace VaRest::Sockets::Private
{
namespace
{
constexpr int32 ChannelLimit = 128;
constexpr int32 DatagramLimit = 65507;
constexpr int32 Batch = 32;
std::atomic<int32> Channels{0};
}

bool FConfig::Valid() const
{
	const auto& L = Limits();
	if (L.MaxQueuedBytes <= 0 || L.MaxQueuedBytes > 16 * 1024 * 1024 ||
		L.MaxQueuedMessages <= 0 || L.MaxQueuedMessages > 4096 ||
		L.MaxMessageBytes <= 0 || L.MaxMessageBytes > L.MaxQueuedBytes) return false;
	if (Mode == EMode::Datagram)
	{
		return L.MaxMessageBytes <= DatagramLimit &&
			(Udp.MulticastGroup == FIPv4Address::Any || Udp.MulticastGroup.IsMulticastAddress()) &&
			!Udp.MulticastInterface.IsMulticastAddress() && Udp.MulticastInterface != FIPv4Address::LanBroadcast;
	}
	if (Address.Address.IsMulticastAddress() || Address.Address == FIPv4Address::LanBroadcast) return false;
	if (Mode == EMode::Client && (!Address.Port || Address.Address == FIPv4Address::Any)) return false;
	if (Tcp.Framing == EFraming::Delimited && (Tcp.Delimiter.IsEmpty() || Tcp.Delimiter.Num() > 16)) return false;
	const int32 Header = HeaderSize(Tcp);
	return Header >= 0 && L.MaxMessageBytes + Header <= L.MaxQueuedBytes &&
		Tcp.MaxClients > 0 && Tcp.MaxClients < ChannelLimit && Tcp.MaxRetries >= 0 && Tcp.MaxRetries <= 16 &&
		Tcp.ConnectTimeout > 0 && Tcp.ConnectTimeout <= 300 && Tcp.RetryDelay >= 0.01 && Tcp.RetryDelay <= 30;
}

FMailbox::FMailbox(FConfig&& In) : Config(MoveTemp(In)) { ++Channels; }
FMailbox::~FMailbox() { --Channels; }

TSharedPtr<FMailbox> FMailbox::Create(FConfig&& In)
{
	auto Box = MakeShared<FMailbox>(MoveTemp(In));
	if (Channels.load() > ChannelLimit) return {};
	return Box;
}

bool FMailbox::Push(FDelivery&& Event)
{
	FScopeLock Guard(&Lock);
	if (Canceled.load()) return false;
	const auto& L = Config.Limits();
	// Reserve control events even under pressure. Attempts are bounded independently.
	if (Event.Notice.Kind == EEvent::Message || Event.Child)
	{
		if (Queued >= L.MaxQueuedMessages || Event.Notice.Bytes.Num() > L.MaxQueuedBytes - Buffered) return false;
		++Queued;
	}
	Buffered += Event.Notice.Bytes.Num();
	Input.PushLast(MoveTemp(Event));
	return true;
}

bool FMailbox::Pop(FDelivery& Event)
{
	FScopeLock Guard(&Lock);
	// Alternate under sustained overload. Never hide readiness or starve actual messages.
	if (Lost && (Input.IsEmpty() || Input.First().Notice.Kind == EEvent::Closed ||
		(!bReportedLoss && Input.First().Notice.Kind != EEvent::Ready)))
	{
		Event = {};
		Event.Notice.Kind = EEvent::Dropped;
		Event.Notice.Error = LastLoss;
		Event.Notice.Dropped = Lost;
		Lost = 0;
		bReportedLoss = true;
		return true;
	}
	if (!Input.TryPopFirst(Event)) return false;
	bReportedLoss = false;
	if (Event.Notice.Kind == EEvent::Message || Event.Child) --Queued;
	Buffered -= Event.Notice.Bytes.Num();
	return true;
}

void FMailbox::Drop(EError Reason)
{
	FScopeLock Guard(&Lock);
	++Lost;
	LastLoss = Reason;
}

void FMailbox::Enable(int32 Attempt)
{
	FScopeLock Guard(&Lock);
	Active = Attempt;
}

int32 FMailbox::Disconnect()
{
	FScopeLock Guard(&Lock);
	const int32 Abandoned = Writes;
	Active = Writes = Pending = 0;
	Output.Empty();
	return Abandoned;
}

bool FMailbox::Ready(int32 Attempt)
{
	FScopeLock Guard(&Lock);
	return Active != 0 && Active == Attempt && !Canceled.load();
}

ESend FMailbox::Queue(int32 Attempt, FWrite&& Write)
{
	FScopeLock Guard(&Lock);
	if (!Active || Active != Attempt || Canceled.load()) return ESend::NotReady;
	const auto& L = Config.Limits();
	if (Writes >= L.MaxQueuedMessages || Write.Data.Num() > L.MaxQueuedBytes - Pending) return ESend::QueueFull;
	++Writes;
	Pending += Write.Data.Num();
	Output.PushLast(MoveTemp(Write));
	return ESend::Queued;
}

bool FMailbox::NextWrite(FWrite& Write)
{
	FScopeLock Guard(&Lock);
	return Output.TryPopFirst(Write);
}

void FMailbox::Written(int32 Bytes)
{
	FScopeLock Guard(&Lock);
	--Writes;
	Pending -= Bytes;
}

namespace
{
// Owned exclusively by the IO thread. A listener and all its peers share the same cancellation flag.
struct FWire
{
	ISocketSubsystem& System;
	TSharedPtr<FMailbox> Box;
	const FConfig& Config;
	TSharedPtr<FMailbox> Parent;
	FUniqueSocket Socket;
	TSharedRef<FInternetAddr> Address;
	FIPv4Endpoint Local{FIPv4Address::Any, 0};
	FDecoder Decoder;
	TOptional<FWrite> Current;
	int32 Offset = 0;
	int32 Attempt = 1;
	double Started = 0, RetryAt = 0;
	bool bConnecting = false;

	FWire(ISocketSubsystem& In, TSharedPtr<FMailbox> InBox)
		: System(In), Box(MoveTemp(InBox)), Config(Box->Config), Address(In.CreateInternetAddr(FNetworkProtocolTypes::IPv4))
	{
	}

	bool Stopped() const { return Box->Canceled.load() || (Parent && Parent->Canceled.load()); }

	FDelivery Event(EEvent Kind, EError Error = EError::None) const
	{
		FDelivery D;
		D.Notice.Kind = Kind;
		D.Notice.Local = Local;
		if (Config.Mode == EMode::Client || Config.Mode == EMode::Peer) D.Notice.Remote = Config.Address;
		D.Notice.Error = Error;
		D.Notice.Attempt = Attempt;
		return D;
	}

	FInternetAddr& SetAddress(FIPv4Endpoint Endpoint)
	{
		Address->SetIp(Endpoint.Address.Value);
		Address->SetPort(Endpoint.Port);
		return Address.Get();
	}

	FIPv4Endpoint Endpoint() const
	{
		uint32 Ip = 0;
		Address->GetIp(Ip);
		return FIPv4Endpoint(FIPv4Address(Ip), uint16(Address->GetPort()));
	}

	void Open()
	{
		bConnecting = false;
		Socket->GetAddress(*Address);
		Local = Endpoint();
		Box->Enable(Attempt);
		if (Parent) return;
		auto D = Event(EEvent::Ready);
		D.ElapsedMs = (FPlatformTime::Seconds() - Started) * 1000;
		Box->Push(MoveTemp(D));
	}

	EError Begin()
	{
		Started = FPlatformTime::Seconds();
		const bool Udp = Config.Mode == EMode::Datagram;
		Socket = System.CreateUniqueSocket(Udp ? NAME_DGram : NAME_Stream, TEXT("VaRestSockets"), FNetworkProtocolTypes::IPv4);
		if (!Socket) return EError::Socket;
		if (!Socket->SetNonBlocking(true)) return EError::Configure;
		if (Config.Mode == EMode::Client)
		{
			if (Config.Tcp.bNoDelay && !Socket->SetNoDelay(true)) return EError::Configure;
			if (!Socket->Connect(SetAddress(Config.Address))) return EError::Connect;
			bConnecting = true;
			return EError::None;
		}

		const auto& U = Config.Udp;
		if (Udp && U.bReuseAddress && !Socket->SetReuseAddr()) return EError::Configure;
		if (!Socket->Bind(SetAddress(Config.Address))) return EError::Bind;
		if (Udp)
		{
			if (U.bBroadcast && !Socket->SetBroadcast()) return EError::Configure;
			if (U.MulticastInterface != FIPv4Address::Any &&
				!Socket->SetMulticastInterface(SetAddress({U.MulticastInterface, 0}))) return EError::Multicast;
			if (U.MulticastTtl != 1 && !Socket->SetMulticastTtl(U.MulticastTtl)) return EError::Multicast;
			if (!U.bMulticastLoopback && !Socket->SetMulticastLoopback(false)) return EError::Multicast;
			if (U.MulticastGroup != FIPv4Address::Any)
			{
				auto Group = System.CreateInternetAddr(FNetworkProtocolTypes::IPv4);
				Group->SetIp(U.MulticastGroup.Value);
				if (!Socket->JoinMulticastGroup(*Group, SetAddress({U.MulticastInterface, 0}))) return EError::Multicast;
			}
		}
		else if (!Socket->Listen(Config.Tcp.MaxClients)) return EError::Listen;
		Open();
		return EError::None;
	}

	EError Accept(TArray<TUniquePtr<FWire>>& All)
	{
		int32 Peers = 0;
		for (const auto& Entry : All) if (Entry->Parent == Box) ++Peers;
		for (int32 I = 0; I < Batch && !Stopped(); ++I)
		{
			bool Pending = false;
			if (!Socket->WaitForPendingConnection(Pending, FTimespan::Zero())) return EError::Accept;
			if (!Pending) break;
			FUniqueSocket Client(Socket->Accept(*Address, TEXT("VaRest peer")), FSocketDeleter(&System));
			if (!Client) break;
			if (Peers >= Config.Tcp.MaxClients || Channels.load() >= ChannelLimit)
			{
				Box->Drop(EError::ClientLimit);
				continue;
			}
			if (!Client->SetNonBlocking(true) || (Config.Tcp.bNoDelay && !Client->SetNoDelay(true)))
			{
				Box->Drop(EError::Configure);
				continue;
			}
			FConfig Settings = Config;
			Settings.Mode = EMode::Peer;
			Settings.Address = Endpoint();
			auto Child = FMailbox::Create(MoveTemp(Settings));
			if (!Child) { Box->Drop(EError::ClientLimit); continue; }
			auto Peer = MakeUnique<FWire>(System, Child);
			Peer->Parent = Box;
			Peer->Socket = MoveTemp(Client);
			Peer->Open();
			auto Notice = Peer->Event(EEvent::Accepted);
			Notice.Child = Child;
			if (!Box->Push(MoveTemp(Notice))) { Box->Drop(EError::QueueFull); continue; }
			++Peers;
			All.Add(MoveTemp(Peer));
		}
		return EError::None;
	}

	bool WouldBlock() const
	{
		const auto Code = System.GetLastErrorCode();
		return Code == SE_EWOULDBLOCK || Code == SE_EINTR;
	}

	EError Write()
	{
		int32 BytesLeft = 256 * 1024;
		for (int32 I = 0; I < Batch && BytesLeft > 0 && !Stopped(); ++I)
		{
			if (!Current)
			{
				FWrite Next;
				if (!Box->NextWrite(Next)) break;
				Current.Emplace(MoveTemp(Next));
				Offset = 0;
			}
			const auto& Data = Current->Data;
			int32 N = 0;
			if (Config.Mode == EMode::Datagram)
			{
				const uint8 Empty = 0;
				if (!Socket->SendTo(Data.IsEmpty() ? &Empty : Data.GetData(), Data.Num(), N, SetAddress(Current->To)))
				{
					if (WouldBlock()) break;
					return EError::Send;
				}
				if (N != Data.Num()) return EError::Send;
			}
			else if (!Socket->Send(Data.GetData() + Offset, FMath::Min(Data.Num() - Offset, BytesLeft), N))
			{
				if (WouldBlock()) break;
				return EError::Send;
			}
			else if (N <= 0) return EError::Send;
			Offset += N;
			BytesLeft -= N;
			if (Offset < Data.Num()) break;
			Box->Written(Data.Num());
			Current.Reset();
		}
		return EError::None;
	}

	EError Read(TArrayView<uint8> Scratch)
	{
		const bool Udp = Config.Mode == EMode::Datagram;
		int32 BytesLeft = 256 * 1024;
		for (int32 I = 0; I < Batch && BytesLeft > 0 && !Stopped(); ++I)
		{
			if (!Socket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::Zero())) break;
			int32 N = 0;
			if (Udp)
			{
				if (!Socket->RecvFrom(Scratch.GetData(), Scratch.Num(), N, *Address))
				{
					if (WouldBlock()) break;
					return EError::Receive;
				}
				if (N > Config.Limits().MaxMessageBytes) { Box->Drop(EError::MessageTooLarge); continue; }
				auto D = Event(EEvent::Message);
				D.Notice.Remote = Endpoint();
				D.Notice.Bytes.Append(Scratch.GetData(), N);
				if (!Box->Push(MoveTemp(D))) Box->Drop(EError::QueueFull);
			}
			else
			{
				if (!Socket->Recv(Scratch.GetData(), Scratch.Num(), N))
					return Decoder.HasPartial() ? EError::TruncatedFrame : EError::PeerClosed;
				if (N == 0) break;
				const EError Result = Decoder.Feed(Config.Tcp, Scratch.Left(N), [this](TArray<uint8>&& Bytes)
				{
					auto D = Event(EEvent::Message);
					D.Notice.Bytes = MoveTemp(Bytes);
					return Box->Push(MoveTemp(D));
				});
				if (Result != EError::None) return Result;
			}
			BytesLeft -= N;
		}
		return EError::None;
	}

	EError Poll(TArray<TUniquePtr<FWire>>& All, TArrayView<uint8> Scratch)
	{
		if (!Socket)
		{
			if (FPlatformTime::Seconds() < RetryAt) return EError::None;
			return Begin();
		}
		if (bConnecting)
		{
			// Writability alone can also mean ECONNREFUSED.
			if (Socket->Wait(ESocketWaitConditions::WaitForWrite, FTimespan::Zero()))
			{
				if (!Socket->GetPeerAddress(*Address)) return EError::Connect;
				Open();
			}
			else if (FPlatformTime::Seconds() - Started >= Config.Tcp.ConnectTimeout) return EError::Timeout;
			return EError::None;
		}
		if (Config.Mode == EMode::Listener) return Accept(All);
		const auto Result = Write();
		return Result == EError::None ? Read(Scratch) : Result;
	}

	bool Fail(EError Error)
	{
		const int32 Abandoned = Box->Disconnect();
		const bool Retry = Config.Mode == EMode::Client && Attempt <= Config.Tcp.MaxRetries &&
			(Error == EError::Connect || Error == EError::Timeout || Error == EError::PeerClosed ||
			 Error == EError::TruncatedFrame || Error == EError::Send || Error == EError::Receive);
		auto D = Event(Retry ? EEvent::Retrying : EEvent::Closed, Error);
		D.Notice.Dropped = Abandoned;
		if (Retry)
		{
			D.Notice.RetryInSeconds = FMath::Min(30.0, Config.Tcp.RetryDelay * double(1u << (Attempt - 1)));
			RetryAt = FPlatformTime::Seconds() + D.Notice.RetryInSeconds;
			++Attempt;
			Socket.Reset();
			Current.Reset();
			Decoder = {};
			Local = {FIPv4Address::Any, 0};
			bConnecting = false;
		}
		Box->Push(MoveTemp(D));
		return Retry;
	}
};
}

FWorker::FWorker(ISocketSubsystem& In) : System(In), Signal(FPlatformProcess::GetSynchEventFromPool(false)) {}

FWorker::~FWorker()
{
	Stop();
	if (Thread) Thread->WaitForCompletion();
	delete Thread;
	FPlatformProcess::ReturnSynchEventToPool(Signal);
}

bool FWorker::Start()
{
	Thread = FRunnableThread::Create(this, TEXT("VaRestSockets"));
	return Thread != nullptr;
}

void FWorker::Stop() { Stopping = true; Wake(); }
void FWorker::Wake() { Signal->Trigger(); }

void FWorker::Add(TSharedPtr<FMailbox> Box)
{
	FScopeLock Guard(&Lock);
	NewChannels.Add(MoveTemp(Box));
	Wake();
}

uint32 FWorker::Run()
{
	TArray<uint8> Scratch;
	Scratch.SetNumUninitialized(DatagramLimit);
	TArray<TUniquePtr<FWire>> Active;
	while (!Stopping.load())
	{
		{
			FScopeLock Guard(&Lock);
			for (auto& Box : NewChannels) Active.Add(MakeUnique<FWire>(System, MoveTemp(Box)));
			NewChannels.Reset();
		}
		// New peers join on the next pass. The pointees stay stable when Accept grows Active.
		for (int32 I = Active.Num() - 1; I >= 0; --I)
		{
			FWire& Wire = *Active[I];
			if (!Wire.Stopped())
			{
				const EError Error = Wire.Poll(Active, Scratch);
				if (Error == EError::None || Wire.Fail(Error)) continue;
			}
			Active.RemoveAtSwap(I, EAllowShrinking::No);
		}
		Signal->Wait(Active.IsEmpty() ? MAX_uint32 : 2);
	}
	return 0;
}
}
