// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayGameMode.h"

#if RELAY_NATIVE_SOCKETS
#include "Engine/World.h"
#include "TimerManager.h"
void ARelayGameMode::RunSocketEcho(bool bUdp)
{
	using namespace VaRest::Sockets;
	const FIPv4Endpoint Local{FIPv4Address::InternalLoopback, 0};
	FTcpOptions Tcp;
	Tcp.Framing = EFraming::Length32;
	FUdpOptions Udp;
	Tcp.Limits.ScopeId = Udp.Limits.ScopeId = Api.GetScopeId();
	Status = TEXT("Opening a loopback socket...");

	// The server owns accepted connections. Closing it also retires the echo peer.
	auto Server = [this, bUdp, Local, Tcp, Udp](FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
		{
			const auto Target = N.Local;
			Status = FString::Printf(TEXT("Echo server listening on 127.0.0.1:%d"), Target.Port);
			auto Client = [this, bUdp, Target](FHandle C, const FNotice& Reply)
			{
				const uint8 Ping[] = {0x56, 0x41, 0x00, 0xff};
				if (Reply.Kind == EEvent::Ready)
				{
					const auto Sent = bUdp ? C.SendTo(Target, Ping) : C.Send(Ping);
					if (Sent != ESend::Queued) Finish(false, TEXT("Client write rejected."));
				}
				else if (Reply.Kind == EEvent::Message)
				{
					const bool Match = Reply.Remote == Target && Reply.Bytes.Num() == sizeof(Ping) &&
						FMemory::Memcmp(Reply.Bytes.GetData(), Ping, sizeof(Ping)) == 0;
					Finish(Match, Match ? FString::Printf(TEXT("127.0.0.1:%d   /   %s   /   56 41 00 FF returned"), Target.Port,
						bUdp ? TEXT("one datagram") : TEXT("one framed message")) : FString(TEXT("Unexpected sender or bytes.")));
				}
				else Finish(false, Describe(Reply.Error));
			};
			EchoClient = bUdp ? BindUdp(this, Local, Client, Udp) : Connect(this, Target, Client, Tcp);
			if (!EchoClient.IsValid()) Finish(false, TEXT("Client creation failed."));
		}
		else if (N.Kind == EEvent::Message)
		{
			const auto Sent = bUdp ? H.SendTo(N.Remote, N.Bytes) : H.Send(N.Bytes);
			if (Sent != ESend::Queued) Finish(false, TEXT("Echo write rejected."));
		}
		else if (N.Kind != EEvent::Accepted) Finish(false, Describe(N.Error));
	};
	EchoServer = bUdp ? BindUdp(this, Local, Server, Udp) : Listen(this, Local, Server, Tcp);
	if (!EchoServer.IsValid()) Finish(false, TEXT("Server creation failed."));
}

// A fixed-size advertisement carries a protocol version, room number and free seats.
// No replies to unknown senders and no auto-connect to an advertised address.
void ARelayGameMode::RunDiscovery()
{
	using namespace VaRest::Sockets;
	const FIPv4Address Group(239, 255, 42, 62);
	BeaconAddress = {Group, 38772};
	Room = uint8(FMath::RandRange(10, 99));
	Sample = 0;
	FUdpOptions U;
	U.Limits = {32, 2048, 64, Api.GetScopeId()};
	if (!bLan)
	{
		U.MulticastInterface = FIPv4Address::InternalLoopback;
		U.MulticastTtl = 0;
	}
	auto Advertise = [this, U]
	{
		EchoClient = BindUdp(this, {bLan ? FIPv4Address::Any : FIPv4Address::InternalLoopback, 0},
			[this](FHandle H, const FNotice& N)
			{
				if (N.Kind == EEvent::Ready)
				{
					GetWorldTimerManager().SetTimer(PeerTimer, this, &ThisClass::BroadcastRoom, .5f, true, .05f);
				}
				else if (N.Kind == EEvent::Closed) Finish(false, Describe(N.Error));
			}, U);
		if (!EchoClient.IsValid()) Finish(false, TEXT("Could not open the beacon sender."));
	};
	if (bAdvertise) { Advertise(); return; }
	Status = bLan ? TEXT("Listening for a Relay room on this LAN...") : TEXT("Starting a local room...");
	U.bReuseAddress = bLan;
	U.MulticastGroup = Group;
	EchoServer = BindUdp(this, {FIPv4Address::Any, uint16(bLan ? BeaconAddress.Port : 0)},
		[this, Advertise](FHandle H, const FNotice& N)
		{
			if (N.Kind == EEvent::Ready && !bLan)
			{
				BeaconAddress.Port = N.Local.Port;
				Advertise();
			}
			else if (N.Kind == EEvent::Message)
			{
				const auto& B = N.Bytes;
				if (B.Num() != 6 || B[0] != 'V' || B[1] != 'R' || B[2] != 1 || B[3] < 10 || B[3] > 99 ||
					B[4] > 8 || B[5] != 8 || (!bLan && (!N.Remote.Address.IsLoopbackAddress() || B[3] != Room))) return;
				Finish(true, FString::Printf(TEXT("Found room %d   /   %d of 8 seats free   /   %s"), B[3], B[4],
					bLan ? TEXT("LAN") : TEXT("local multicast")));
			}
			else if (N.Kind == EEvent::Closed) Finish(false, Describe(N.Error));
		}, U);
	if (!EchoServer.IsValid()) Finish(false, TEXT("Could not open the discovery socket."));
}

void ARelayGameMode::BroadcastRoom()
{
	if (Sample == 20)
	{
		Finish(bAdvertise, bAdvertise ? TEXT("Sent 20 LAN beacons. Advertising stopped.") : TEXT("No local beacon received."));
		return;
	}
	const uint8 Bytes[] = {'V', 'R', 1, Room, 5, 8};
	if (EchoClient.SendTo(BeaconAddress, Bytes) != VaRest::Sockets::ESend::Queued)
	{
		Finish(false, TEXT("Beacon write rejected."));
		return;
	}
	Status = FString::Printf(TEXT("Room %d   /   5 free seats   /   beacon %d of 20"), Room, ++Sample);
}

void ARelayGameMode::RunTelemetry()
{
	using namespace VaRest::Sockets;
	Speeds.Reset();
	Sample = 0;
	FTcpOptions Tcp;
	Tcp.Framing = EFraming::Length32;
	Tcp.Limits = {3, 1024, 64, Api.GetScopeId()};
	Tcp.MaxClients = 1;
	Status = TEXT("Opening the flight recorder...");
	EchoServer = Listen(this, {FIPv4Address::InternalLoopback, 0}, [this, Tcp](FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
		{
			EchoClient = Connect(this, N.Local, [this](FHandle C, const FNotice& Flight)
			{
				if (Flight.Kind == EEvent::Ready)
					GetWorldTimerManager().SetTimer(PeerTimer, this, &ThisClass::SendSample, .1f, true);
				else if (Flight.Kind == EEvent::Closed) Finish(false, Describe(Flight.Error));
			}, Tcp);
			if (!EchoClient.IsValid()) Finish(false, TEXT("Ship connection failed."));
		}
		else if (N.Kind == EEvent::Message)
		{
			if (N.Bytes.Num() != 3 || N.Bytes[0] != Speeds.Num() || N.Bytes[1] > 180 || N.Bytes[2] > 100)
			{
				Finish(false, TEXT("Telemetry sequence or value out of range."));
				return;
			}
			Speeds.Add(N.Bytes[1]);
			Status = FString::Printf(TEXT("Flight ops   /   %d of 30 samples   /   %d m/s   /   fuel %d%%"), Speeds.Num(), N.Bytes[1], N.Bytes[2]);
			if (Speeds.Num() == 30) Finish(true, TEXT("30 ordered samples   /   90 payload bytes   /   flight complete"));
		}
		else if (N.Kind != EEvent::Accepted) Finish(false, Describe(N.Error));
	}, Tcp);
	if (!EchoServer.IsValid()) Finish(false, TEXT("Flight recorder failed to start."));
}

void ARelayGameMode::SendSample()
{
	const uint8 Speed = uint8(20 + 150 * FMath::Sin(UE_PI * Sample / 29.f));
	const uint8 Bytes[] = {Sample, Speed, uint8(100 - 2 * Sample)};
	if (EchoClient.Send(Bytes) != VaRest::Sockets::ESend::Queued) { Finish(false, TEXT("Sample rejected.")); return; }
	if (++Sample == 30) GetWorldTimerManager().ClearTimer(PeerTimer);
}
#endif
