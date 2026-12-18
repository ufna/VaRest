// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayGameMode.h"

#if RELAY_NATIVE_SOCKETS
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
#endif
