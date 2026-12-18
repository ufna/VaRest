// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSockets.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UObject/Package.h"

namespace VaRest::Sockets::Testing
{
// Opt-in, outside the VaRest correctness suite. All traffic stays on loopback.
class FSocketLoad final : public IAutomationLatentCommand
{
	static constexpr int32 Size = 1024, Window = 8, Waves = 4;
	struct FClient
	{
		FHandle Socket;
		uint32 Sent = 0, Received = 0;
		double Times[Window]{};
	};
	FAutomationTestBase& Test;
	bool bUdp;
	int32 Seconds = 30;
	TArray<FClient> Clients;
	FHandle Server;
	FIPv4Endpoint Endpoint{FIPv4Address::InternalLoopback, 0};
	TArray<FHandle> Peers;
	TArray<uint8> Packet;
	// Fixed 0.1 ms bins. Last bin also includes samples above ten seconds.
	TArray<int64> Histogram;
	double Start = 0, Deadline = 0, NextSample = 0;
	int64 InitialRss = 0, PeakRss = 0, Count = 0;
	int32 Round = 1, Ready = 0, Pending = 0, Retries = 0;
	bool bFailed = false, bSending = false;

	void Fail(const TCHAR* What)
	{
		if (!bFailed) Test.AddError(FString::Printf(TEXT("Socket load round %d / %s"), Round, What));
		bFailed = true;
	}

	void Send(int32 Index)
	{
		auto& C = Clients[Index];
		const uint32 Id = C.Sent++;
		FMemory::Memcpy(Packet.GetData(), &Id, sizeof(Id));
		Packet[4] = uint8(Index);
		C.Times[Id % Window] = FPlatformTime::Seconds();
		if ((bUdp ? C.Socket.SendTo(Endpoint, Packet) : C.Socket.Send(Packet)) != ESend::Queued)
			Fail(TEXT("client write rejected"));
		++Pending;
	}

	void OnClient(int32 Index, const FNotice& N)
	{
		if (bFailed) return;
		if (N.Kind == EEvent::Retrying)
		{
			if (N.Dropped || Pending || N.Attempt != Round - 1) Fail(TEXT("unexpected disconnect"));
			++Retries;
			return;
		}
		if (N.Kind == EEvent::Ready)
		{
			if (N.Attempt != Round) Fail(TEXT("wrong attempt"));
			++Ready;
			return;
		}
		if (N.Kind != EEvent::Message) { Fail(Describe(N.Error)); return; }
		auto& C = Clients[Index];
		// Ordered delivery is an explicit expectation of this local benchmark only.
		const uint32 Id = C.Received++;
		if (N.Remote != Endpoint || N.Bytes.Num() != Size || N.Bytes[4] != Index ||
			FMemory::Memcmp(N.Bytes.GetData(), &Id, sizeof(Id)) ||
			FMemory::Memcmp(N.Bytes.GetData() + 5, Packet.GetData() + 5, Size - 5))
		{
			Fail(TEXT("missing, reordered or corrupt echo"));
			return;
		}
		const double Now = FPlatformTime::Seconds();
		const double Elapsed = Now - C.Times[Id % Window];
		++Histogram[FMath::Clamp(int32(Elapsed * 10000), 0, Histogram.Num() - 1)];
		++Count;
		--Pending;
		if (Now < Start + double(Seconds) * Round / (bUdp ? 1 : Waves)) Send(Index);
	}

	void OnServer(FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
		{
			Endpoint = N.Local;
			FTcpOptions O;
			O.Framing = EFraming::Length32;
			O.MaxRetries = Waves - 1;
			O.RetryDelay = .02;
			for (int32 I = 0; I < Clients.Num(); ++I)
			{
				auto Receive = [this, I](FHandle, const FNotice& In) { OnClient(I, In); };
				const FIPv4Endpoint Local(FIPv4Address::InternalLoopback, 0);
				Clients[I].Socket = bUdp ? BindUdp(GetTransientPackage(), Local, Receive) :
					Connect(GetTransientPackage(), Endpoint, Receive, O);
				if (!Clients[I].Socket.IsValid()) Fail(TEXT("client admission"));
			}
		}
		else if (N.Kind == EEvent::Accepted) Peers.Add(H);
		else if (N.Kind == EEvent::Message)
		{
			if ((bUdp ? H.SendTo(N.Remote, N.Bytes) : H.Send(N.Bytes)) != ESend::Queued)
				Fail(TEXT("echo write rejected"));
		}
		else Fail(Describe(N.Error));
	}

	double Percentile(int32 Percent) const
	{
		int64 Sum = 0;
		for (int32 I = 0; I < Histogram.Num(); ++I)
		{
			Sum += Histogram[I];
			if (Sum * 100 >= Count * Percent) return (I + 1) * .1;
		}
		return 0;
	}

public:
	FSocketLoad(FAutomationTestBase& In, bool Udp) : Test(In), bUdp(Udp) {}
	~FSocketLoad() override
	{
		for (auto& C : Clients) C.Socket.Close();
		Server.Close();
	}

	bool Update() override
	{
		const double Now = FPlatformTime::Seconds();
		if (bFailed) return true;
		if (!Deadline)
		{
			FParse::Value(FCommandLine::Get(), TEXT("VaRestSocketSeconds="), Seconds);
			Seconds = FMath::Clamp(Seconds, 4, 3600);
			Deadline = Now + Seconds + 30;
			Clients.SetNum(bUdp ? 4 : 32);
			Histogram.SetNumZeroed(100000);
			Packet.Init(0xa5, Size);
			PeakRss = InitialRss = FPlatformMemory::GetStats().UsedPhysical;
			FTcpOptions O;
			O.Framing = EFraming::Length32;
			auto Echo = [this](FHandle H, const FNotice& N) { OnServer(H, N); };
			Server = bUdp ? BindUdp(GetTransientPackage(), Endpoint, Echo) : Listen(GetTransientPackage(), Endpoint, Echo, O);
			if (!Server.IsValid()) Fail(TEXT("server admission"));
			return false;
		}
		if (Now > Deadline) { Fail(TEXT("timeout waiting for connections or replies")); return true; }
		if (Now >= NextSample)
		{
			PeakRss = FMath::Max(PeakRss, int64(FPlatformMemory::GetStats().UsedPhysical));
			NextSample = Now + 1;
		}
		if (!bSending && Ready == Clients.Num() && (bUdp || Peers.Num() == Clients.Num()))
		{
			if (!Start) Start = Now;
			bSending = true;
			for (int32 I = 0; I < Clients.Num(); ++I)
				for (int32 J = 0; J < Window; ++J) Send(I);
		}
		if (!bSending || Pending) return false;
		if (!bUdp && Round < Waves)
		{
			++Round;
			bSending = false;
			Ready = 0;
			for (auto H : Peers) H.Close();
			Peers.Reset();
			return false;
		}
		const double Duration = Now - Start;
		const int64 EndRss = FPlatformMemory::GetStats().UsedPhysical;
		Test.TestEqual(TEXT("all reconnects"), Retries, bUdp ? 0 : (Waves - 1) * Clients.Num());
		for (const auto& C : Clients) Test.TestEqual(TEXT("all writes echoed"), C.Sent, C.Received);
		Test.AddInfo(FString::Printf(TEXT("VaRestSocketLoad %s clients=%d window=%d bytes=%d seconds=%.3f echoes=%lld echoesPerSec=%.1f p50ms=%.1f p95ms=%.1f p99ms=%.1f retries=%d rssStartMiB=%.2f rssPeakMiB=%.2f rssEndMiB=%.2f"),
			bUdp ? TEXT("UDP") : TEXT("TCP"), Clients.Num(), Window, Size, Duration, Count, Count / Duration,
			Percentile(50), Percentile(95), Percentile(99), Retries, InitialRss / 1048576., FMath::Max(PeakRss, EndRss) / 1048576., EndRss / 1048576.));
		return true;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSocketLoadTest, "Bench.VaRest.Sockets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSocketLoadTest::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(FSocketLoad(*this, false));
	ADD_LATENT_AUTOMATION_COMMAND(FSocketLoad(*this, true));
	return true;
}
}
#endif
