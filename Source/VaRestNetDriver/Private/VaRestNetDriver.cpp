// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestNetDriver.h"
#include "NetWire.h"
#include "Algo/AllOf.h"
#include "VaRestSocketTransport.h"
#include "VaRestWebRTCSettings.h"
#include "Engine/World.h"
#include "Modules/ModuleManager.h"
#include "UObject/Package.h"
#include "Net/DataChannel.h"
#include "IPAddress.h"
#include "SocketSubsystem.h"
#include "PacketHandler.h"
#include "PacketHandlers/StatelessConnectHandlerComponent.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, VaRestNetDriver)
DEFINE_LOG_CATEGORY_STATIC(LogVaRestNet, Log, All);

namespace VaRest::Net
{
class FClientWire final : public IWire
{
	TSharedPtr<IVaRestSocketConnection> Socket;
	bool bOpen = false;
public:
	FClientWire(const FString& Url, int32 Limit)
	{
		FVaRestSocketConnectRequest Request;
		Request.Url = Url;
		Request.MaxMessageBytes = Limit;
		Request.MaxPendingInboundBytes = MaxPending;
		Request.Origin = FString();
		Socket = VaRest::WebSocket::GetDefaultTransport()->Connect(MoveTemp(Request));
	}
	void Close() override { Socket->Close(1000, TEXT("")); }
	bool Ready() const override { return bOpen; }
	bool Send(TConstArrayView<uint8> Bytes) override
	{
		return Socket->GetBufferedAmount() + Bytes.Num() <= MaxPending && Socket->Send(FVaRestSocketFrame::Binary(Bytes));
	}
	bool Pump(TArray<TArray<uint8>>& Packets) override
	{
		TArray<FVaRestSocketEvent> Events;
		Socket->PopEvents(Events);
		for (auto& Event : Events)
		{
			if (Event.IsTerminal()) return false;
			if (Event.Type == EVaRestSocketEventType::Open) bOpen = true;
			if (Event.Type != EVaRestSocketEventType::Message) continue;
			Socket->Consumed(Event.Bytes.Num());
			if (Event.Kind != EVaRestSocketFrameKind::Binary || Packets.Num() >= 256) return false;
			Packets.Add(MoveTemp(Event.Bytes));
		}
		return true;
	}
};

static TSharedRef<FInternetAddr> Address(int32 Id, bool bLocal = false)
{
	auto Addr = ISocketSubsystem::Get()->CreateInternetAddr();
	// The proxy address is not a player's identity. Never report peers as trusted localhost.
	if (bLocal) Addr->SetLoopbackAddress();
	else Addr->SetIp(0xc6120000u | uint32(Id));
	Addr->SetPort(Id);
	return Addr;
}

struct FLink
{
	TSharedRef<FInternetAddr> Addr;
	TSharedPtr<IWire> Wire;
	TUniquePtr<IVaRestPeer> Peer;
	TWeakObjectPtr<UNetConnection> Connection;
	const double Created = FPlatformTime::Seconds();
	bool bOpen = false, bAccepted = false, bRemoteSdp = false, bFailed = false;
	TArray<TArray<uint8>> Initial;

	FLink(int32 Id, TSharedPtr<IWire> InWire) : Addr(Address(Id)), Wire(MoveTemp(InWire)) {}
	~FLink() { if (Wire) Wire->Close(); }

	void Send(TConstArrayView<uint8> Packet)
	{
		if (bFailed) return;
		if (Packet.IsEmpty() || Packet.Num() > PacketSize) { bFailed = true; return; }
		if (!bOpen)
		{
			// Unreal can send its initial challenge before ICE or the upgrade finishes.
			if (Initial.Num() >= 32) { bFailed = true; return; }
			Initial.Emplace(Packet.GetData(), Packet.Num());
			return;
		}
		if (Peer)
		{
			// Dropping on congestion lets Unreal retransmit reliable bunches on its own schedule.
			Peer->Send(Packet);
		}
		else if (!Wire->Send(Packet)) bFailed = true;
	}

	bool Poll(UVaRestNetDriver& Driver, bool bClient, bool bRtc, TArray<TArray<uint8>>& Packets)
	{
		if (bFailed || (!bAccepted && FPlatformTime::Seconds() - Created > 30.0)) return false;
		if (bAccepted && (!Connection.IsValid() || Connection->GetConnectionState() == USOCK_Closed)) return false;
		if (Wire)
		{
			// A peer may finish ICE and close signaling while our Open event is still queued.
			if (!Wire->Pump(Packets) && !bRemoteSdp) return false;
			if (!Wire->Ready() && !bRemoteSdp) return true;
		}
		if (bRtc)
		{
			if (!Peer)
			{
				if (!bClient && Packets.IsEmpty()) return true;
				Peer = Driver.CreateReplicationPeer();
				if (!Peer || (bClient && !Peer->StartOffer())) return false;
			}
			for (const auto& Bytes : Packets)
			{
				if (bRemoteSdp || Bytes.IsEmpty() || Bytes.Num() > MaxSignal || Bytes.Contains(0)) return false;
				FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
				const FString Sdp(Text.Length(), Text.Get());
				if (!(bClient ? Peer->AcceptAnswer(Sdp) : Peer->AcceptOffer(Sdp))) return false;
				bRemoteSdp = true;
			}
			Packets.Reset();
			FVaRestPeerEvent Event;
			for (int32 I = 0; I < 128 && Peer->Poll(Event); ++I)
			{
				if (Event.Kind == EVaRestPeerEvent::Message)
				{
					if (!bOpen) return false;
					Packets.Add(MoveTemp(Event.Bytes));
				}
				else if (Event.Kind == EVaRestPeerEvent::Open)
				{
					if (!bRemoteSdp || !Wire) return false;
					bOpen = true;
					Wire->Close();
					Wire.Reset();
				}
				else if (Event.Kind == (bClient ? EVaRestPeerEvent::Offer : EVaRestPeerEvent::Answer))
				{
					FTCHARToUTF8 Utf8(*Event.Description);
					if (!Wire || Utf8.Length() > MaxSignal || !Wire->Send({reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()})) return false;
				}
				else return false;
			}
		}
		else bOpen = true;
		if (bOpen && !Initial.IsEmpty())
		{
			for (const auto& Packet : Initial) Send(Packet);
			Initial.Reset();
		}
		return !bFailed;
	}
};
}

class FVaRestNetState
{
public:
	TSharedPtr<VaRest::Net::IListener> Listener;
	TMap<int32, TSharedPtr<VaRest::Net::FLink>> Links;
	bool bRtc = false;
	int32 NextId = 1024;
	FString Path() const { return bRtc ? TEXT("/varest/rtc") : TEXT("/varest/ws"); }
	int32 Limit() const { return bRtc ? VaRest::Net::MaxSignal : VaRest::Net::PacketSize; }
};

static bool ValidateTransport(const UVaRestNetDriver& Driver, FString& Error)
{
	if (Driver.IsA<UVaRestWebRTCNetDriver>() && GetDefault<UVaRestWebRTCSettings>()->MaxMessageBytes < VaRest::Net::PacketSize)
	{
		Error = TEXT("VaRest WebRTC replication requires MaxMessageBytes of at least 1024");
		return false;
	}
	return true;
}

void UVaRestNetConnection::InitLocalConnection(UNetDriver* Owner, FSocket*, const FURL& Target, EConnectionState Status, int32, int32)
{
	RemoteAddr = VaRest::Net::Address(Target.Port);
	InitBase(Owner, nullptr, Target, Status, VaRest::Net::PacketSize, 28);
	InitSendBuffer();
}

void UVaRestNetConnection::InitRemoteConnection(UNetDriver* Owner, FSocket*, const FURL& Target,
	const FInternetAddr& Addr, EConnectionState Status, int32, int32)
{
	RemoteAddr = Addr.Clone();
	InitBase(Owner, nullptr, Target, Status, VaRest::Net::PacketSize, 28);
	InitSendBuffer();
	SetClientLoginState(EClientLoginState::LoggingIn);
	SetExpectedClientLoginMsgType(NMT_Hello);
}

FString UVaRestNetConnection::LowLevelGetRemoteAddress(bool Port)
{
	return RemoteAddr ? RemoteAddr->ToString(Port) : FString();
}

FString UVaRestNetConnection::LowLevelDescribe()
{
	return TEXT("VaRest ") + LowLevelGetRemoteAddress(true);
}

void UVaRestNetConnection::LowLevelSend(void* Buffer, int32 Bits, FOutPacketTraits& Traits)
{
	if (!Driver || !RemoteAddr || Bits <= 0) return;
	uint8* Data = static_cast<uint8*>(Buffer);
	if (Handler && !Handler->GetRawSend())
	{
		const auto Processed = Handler->Outgoing(Data, Bits, Traits);
		if (Processed.bError || Processed.CountBits <= 0) return;
		Data = Processed.Data;
		Bits = Processed.CountBits;
	}
	const int32 Size = FMath::DivideAndRoundUp(Bits, 8);
#if !UE_BUILD_SHIPPING
	bool bBlock = false;
	LowLevelSendDel.ExecuteIfBound(Data, Size, bBlock);
	if (bBlock) return;
#endif
	static_cast<UVaRestNetDriver*>(Driver.Get())->Transmit(*RemoteAddr, Data, Size);
}

UVaRestNetDriver::UVaRestNetDriver(const FObjectInitializer& Initializer) : Super(Initializer)
{
	// These defaults live in the IpNetDriver config section in UE 5.9.
	InitialConnectTimeout = ConnectionTimeout = 60.f;
	TimeoutMultiplierForUnoptimizedBuilds = 1.f;
	KeepAliveTime = 0.2f;
	MaxClientRate = MaxInternetClientRate = 100000;
	RelevantTimeout = 5.f;
	SpawnPrioritySeconds = 1.f;
	ServerTravelPause = 4.f;
	MaxNetTickRate = 120;
	SetNetServerMaxTickRate(30);
}

bool UVaRestNetDriver::IsAvailable() const { return true; }
bool UVaRestNetDriver::IsNetResourceValid() { return State && (State->Listener || !State->Links.IsEmpty()); }
ISocketSubsystem* UVaRestNetDriver::GetSocketSubsystem() { return ISocketSubsystem::Get(); }
FString UVaRestNetDriver::LowLevelGetNetworkNumber() { return LocalAddr ? LocalAddr->ToString(true) : FString(); }
void UVaRestNetDriver::LowLevelDestroy() { State.Reset(); Super::LowLevelDestroy(); }

TUniquePtr<IVaRestPeer> UVaRestNetDriver::CreateReplicationPeer()
{
	return IVaRestPeer::CreateWithProjectDefaults(EVaRestPeerDelivery::UnreliableUnordered);
}

bool UVaRestNetDriver::InitConnect(FNetworkNotify* InNotify, const FURL& Target, FString& Error)
{
	using namespace VaRest::Net;
	const FString& Host = Target.Host;
	if (Host.IsEmpty() || Host.Len() > 253 || Target.Port <= 0 || Target.Port > 65535 ||
		!Algo::AllOf(Host, [](TCHAR C) { return C < 128 && (FChar::IsAlnum(C) || C == '.' || C == '-'); }))
	{
		Error = TEXT("VaRest requires a DNS name or IPv4 address and a valid port");
		return false;
	}
	NetConnectionClass = UVaRestNetConnection::StaticClass();
	if (!ValidateTransport(*this, Error) || !InitBase(true, InNotify, Target, false, Error)) return false;
	State = MakeShared<FVaRestNetState>();
	State->bRtc = IsA<UVaRestWebRTCNetDriver>();
	LocalAddr = Address(0, true);
	const bool bLocal = Host == TEXT("127.0.0.1") || Host == TEXT("localhost");
	const FString Endpoint = FString::Printf(TEXT("%s://%s:%d%s"), bLocal ? TEXT("ws") : TEXT("wss"), *Host, Target.Port, *State->Path());
	auto Wire = CreateWire(Endpoint, State->Limit());
	if (!Wire)
	{
		State.Reset();
		Error = TEXT("VaRest could not open the game transport");
		return false;
	}
	auto Link = MakeShared<FLink>(Target.Port, MoveTemp(Wire));
	State->Links.Add(Target.Port, Link);
	ServerConnection = NewObject<UNetConnection>(GetTransientPackage(), NetConnectionClass);
	ServerConnection->InitLocalConnection(this, nullptr, Target, USOCK_Pending);
	Link->Connection = ServerConnection;
	CreateInitialClientChannels();
	return true;
}

TSharedPtr<VaRest::Net::IWire> UVaRestNetDriver::CreateWire(const FString& Endpoint, int32 Limit)
{
	return MakeShared<VaRest::Net::FClientWire>(Endpoint, Limit);
}

TSharedPtr<VaRest::Net::IListener> UVaRestNetDriver::CreateListener(int32 Port, const FString& Path, int32 Limit, FString& Error)
{
#if VAREST_NET_LISTEN
	auto Result = VaRest::Net::Listen(Port, Path, AllowedOrigins, Limit);
	if (Result)
	{
		UE_LOG(LogVaRestNet, Display, TEXT("Listening on 127.0.0.1:%d%s"), Port, *Path);
	}
	else
	{
		Error = TEXT("VaRest could not listen on the requested loopback port");
	}
	return Result;
#else
	Error = TEXT("VaRest listeners require a desktop game or server target");
	return nullptr;
#endif
}

bool UVaRestNetDriver::InitListen(FNetworkNotify* InNotify, FURL& Target, bool bReuse, FString& Error)
{
	NetConnectionClass = UVaRestNetConnection::StaticClass();
	if (!ValidateTransport(*this, Error) || !InitBase(false, InNotify, Target, bReuse, Error)) return false;
	InitConnectionlessHandler();
	State = MakeShared<FVaRestNetState>();
	State->bRtc = IsA<UVaRestWebRTCNetDriver>();
	if (Target.Port > 0 && Target.Port <= 65535)
		State->Listener = CreateListener(Target.Port, State->Path(), State->Limit(), Error);
	else Error = TEXT("VaRest requires a valid game port");
	if (!State->Listener)
	{
		State.Reset();
		return false;
	}
	LocalAddr = VaRest::Net::Address(Target.Port, true);
	return true;
}

void UVaRestNetDriver::Transmit(const FInternetAddr& Addr, const uint8* Data, int32 Size)
{
	if (!State || !Data || Size <= 0) return;
	if (auto* Link = State->Links.Find(Addr.GetPort())) (*Link)->Send({Data, Size});
}

void UVaRestNetDriver::LowLevelSend(TSharedPtr<const FInternetAddr> Addr, void* Buffer, int32 Bits, FOutPacketTraits& Traits)
{
	if (!Addr || !ConnectionlessHandler || Bits <= 0) return;
	const auto Packet = ConnectionlessHandler->OutgoingConnectionless(Addr, static_cast<uint8*>(Buffer), Bits, Traits);
	if (!Packet.bError) Transmit(*Addr, Packet.Data, FMath::DivideAndRoundUp(Packet.CountBits, 8));
}

void UVaRestNetDriver::Receive(const TSharedRef<FInternetAddr>& Addr, TArray<uint8>& Packet)
{
	auto Link = State->Links.FindChecked(Addr->GetPort());
	if (Packet.IsEmpty() || Packet.Num() > VaRest::Net::PacketSize) { Link->bFailed = true; return; }
	if (UNetConnection* Established = Link->Connection.Get())
	{
		Established->ReceivedRawPacket(Packet.GetData(), Packet.Num());
		return;
	}
	if (!State->Listener || Link->bAccepted || !Notify || !ConnectionlessHandler) return;
	auto Handshake = StatelessConnectComponent.Pin();
	if (!Handshake) return;
	const auto Result = ConnectionlessHandler->IncomingConnectionless(Addr, Packet.GetData(), Packet.Num());
	bool bRestart = false;
	if (Result.bError || !Handshake->HasPassedChallenge(Addr, bRestart)) return;
	int32 ServerSeq = 0, ClientSeq = 0;
	Handshake->GetChallengeSequence(ServerSeq, ClientSeq);
	if (bRestart || Notify->NotifyAcceptingConnection() != EAcceptConnection::Accept)
	{
		Handshake->ResetChallengeData();
		Link->bFailed = true;
		return;
	}
	auto* Accepted = NewObject<UNetConnection>(GetTransientPackage(), NetConnectionClass);
	Accepted->InitRemoteConnection(this, nullptr, GetWorld()->URL, *Addr, USOCK_Open);
	Accepted->InitSequence(ClientSeq, ServerSeq);
	if (Accepted->Handler) Accepted->Handler->BeginHandshaking();
	Handshake->ResetChallengeData();
	Link->Connection = Accepted;
	Link->bAccepted = true;
	Notify->NotifyAcceptedConnection(Accepted);
	AddClientConnection(Accepted);
}

void UVaRestNetDriver::TickDispatch(float Delta)
{
	using namespace VaRest::Net;
	Super::TickDispatch(Delta);
	auto Current = State;
	if (!Current) return;
	if (Current->Listener)
	{
		TArray<TSharedPtr<IWire>> Incoming;
		Current->Listener->Poll(FMath::Clamp(MaxPeers, 1, 256) - Current->Links.Num(), Incoming);
		for (auto& Wire : Incoming)
		{
			do { if (++Current->NextId > 65535) Current->NextId = 1025; }
			while (Current->Links.Contains(Current->NextId));
			Current->Links.Add(Current->NextId, MakeShared<FLink>(Current->NextId, MoveTemp(Wire)));
		}
	}
	for (auto It = Current->Links.CreateIterator(); It && State == Current; ++It)
	{
		auto& Link = *It.Value();
		TArray<TArray<uint8>> Packets;
		if (!Link.Poll(*this, !Current->Listener, Current->bRtc, Packets))
		{
			if (auto* Conn = Link.Connection.Get()) Conn->Close();
			It.RemoveCurrent();
			continue;
		}
		for (auto& Packet : Packets)
		{
			if (Link.bFailed || State != Current) break;
			Receive(Link.Addr, Packet);
		}
		if (!Current->Listener && ServerConnection && ServerConnection->GetConnectionState() == USOCK_Open)
			Link.bAccepted = true;
	}
	if (State == Current && Current->Listener) FlushHandler();
}
