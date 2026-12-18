// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSockets.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "VaRestFraming.h"
#include "VaRestSocketIOWorker.h"
#include "VaRestTrace.h"
#include "Curves/CurveFloat.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UObject/Package.h"

namespace VaRest::Sockets::Testing
{
using namespace VaRest::Sockets::Private;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FFramingTest, "VaRest.Sockets.Framing",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FFramingTest::RunTest(const FString&)
{
	FTcpOptions O;
	O.Limits.MaxMessageBytes = 4;
	O.Delimiter = {'\r', '\n'};
	const TArray<uint8> Payload{0, 0xff, '\r', 'x'};
	for (EFraming Mode : {EFraming::Length32, EFraming::Delimited})
	{
		O.Framing = Mode;
		auto Wire = Encode(O, Payload);
		Wire.Append(Encode(O, {}));
		Wire.Append(Encode(O, Payload));
		for (int32 Split = 0; Split <= Wire.Num(); ++Split)
		{
			FDecoder Decoder;
			TArray<TArray<uint8>> Out;
			auto Receive = [&](TArray<uint8>&& V) { Out.Add(MoveTemp(V)); return true; };
			const TConstArrayView<uint8> All(Wire);
			TestTrue(TEXT("split prefix or delimiter"), Decoder.Feed(O, All.Left(Split), Receive) == EError::None);
			TestTrue(TEXT("coalesced frames"), Decoder.Feed(O, All.RightChop(Split), Receive) == EError::None);
			TestTrue(TEXT("exact binary boundaries"), Out.Num() == 3 && Out[0] == Payload && Out[1].IsEmpty() && Out[2] == Payload);
			TestFalse(TEXT("fully consumed"), Decoder.HasPartial());
		}
		FDecoder Partial;
		auto Accept = [](TArray<uint8>&&) { return true; };
		Partial.Feed(O, TConstArrayView<uint8>(Wire).Left(2), Accept);
		TestTrue(TEXT("truncated input stays partial"), Partial.HasPartial());
		const TArray<uint8> Oversize{255, 255, 255, 255, 1, 2};
		FDecoder Malformed;
		TestTrue(TEXT("bounded without allocating declared length"), Malformed.Feed(O, Oversize, Accept) == EError::MessageTooLarge);
	}
	TestFalse(TEXT("delimiter collision"), CanDelimit(TArray<uint8>{'x','a'}, TArray<uint8>{'a','a'}));
	TestTrue(TEXT("non-overlapping suffix"), CanDelimit(TArray<uint8>{'x','\r'}, O.Delimiter));
	FDecoder Raw;
	O.Framing = EFraming::Raw;
	TestTrue(TEXT("backpressure propagates"), Raw.Feed(O, Payload, [](TArray<uint8>&&) { return false; }) == EError::QueueFull);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FQueuesTest, "VaRest.Sockets.Bounds",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FQueuesTest::RunTest(const FString&)
{
	const FIPv4Endpoint Local(FIPv4Address::InternalLoopback, 0);
	FConfig C{EMode::Datagram, Local, {}, {}};
	C.Udp.Limits = {4, 4, 2};
	TestTrue(TEXT("valid limits"), C.Valid());
	auto M = FMailbox::Create(MoveTemp(C));
	if (!M) return false;
	M->Enable(1);
	TestTrue(TEXT("outbound accepted"), M->Queue(1, {Local, {1, 2, 3}}) == ESend::Queued);
	FWrite W;
	TestTrue(TEXT("write acquired"), M->NextWrite(W));
	TestTrue(TEXT("partial write still counts"), M->Queue(1, {Local, {1, 2}}) == ESend::QueueFull);
	TestEqual(TEXT("abandoned write counted"), M->Disconnect(), 1);
	M->Enable(2);
	TestTrue(TEXT("stale send rejected"), M->Queue(1, {Local, {1}}) == ESend::NotReady);
	TestFalse(TEXT("no implicit resend"), M->NextWrite(W));
	auto Push = [&]()
	{
		FDelivery D;
		D.Notice.Kind = EEvent::Message;
		D.Notice.Bytes = {0, 1};
		return M->Push(MoveTemp(D));
	};
	TestTrue(TEXT("inbound bounded"), Push() && Push() && !Push());
	M->Drop(EError::QueueFull);
	M->Drop(EError::QueueFull);
	TestTrue(TEXT("terminal event reserved"), M->Push(FDelivery{}));
	FDelivery D;
	TestTrue(TEXT("coalesced drops"), M->Pop(D) && D.Notice.Kind == EEvent::Dropped && D.Notice.Dropped == 2);
	TestTrue(TEXT("ordered terminal event"), M->Pop(D) && M->Pop(D) && M->Pop(D) && D.Notice.Kind == EEvent::Closed && !M->Pop(D));
	FTcpOptions Invalid;
	Invalid.Framing = EFraming::Delimited;
	Invalid.Delimiter.Reset();
	TestFalse(TEXT("reject invalid framing"), Listen(GetTransientPackage(), Local, [](FHandle, const FNotice&) {}, Invalid).IsValid());
	return true;
}

class FMetadataSink final : public IVaRestTraceSink
{
public:
	int32 Messages = 0;
	bool bLeaked = false;
	FVaRestTraceDetailSettings GetDetail() const override
	{
		return {EVaRestTraceDetail::Metadata | EVaRestTraceDetail::Bodies, 1024, 1024, 1024};
	}
	void OnAttached(const FVaRestTraceSnapshot&) override {}
	void OnEvent(const FVaRestTraceEvent& Event) override
	{
		if (Event.Kind != EVaRestTraceKind::SocketFrame) return;
		const auto& F = Event.Payload.Get<FVaRestTraceSocketFrame>();
		if (F.ProtocolTag != TEXT("TCP") && F.ProtocolTag != TEXT("UDP")) return;
		++Messages;
		bLeaked |= F.Excerpt.Bytes.IsValid() || F.Excerpt.bBinaryCaptured || F.bExcerptPending;
	}
};

class FLoopback final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	const FIPv4Endpoint Local{FIPv4Address::InternalLoopback, 0};
	const TArray<uint8> Binary{0, 1, 255, 0};
	FHandle Listener, Peer, Client, Sender, Receiver, Group, Orphan;
	TSharedPtr<FMetadataSink> Sink;
	FTcpOptions Options;
	TArray<uint8> Large;
	double Deadline = 0;
	int32 Accepted = 0, Replies = 0, Echoes = 0;
	bool bRetry = false, bTcp = false, bUdp = false, bDrop = false, bDiscovery = false, bFailed = false;
	bool bBroadcast = false, bMulticast = false;

	void Fail(const FString& Stage, const FNotice& N)
	{
		Test.AddError(Stage + TEXT(" / ") + Describe(N.Error));
		bFailed = true;
	}

	void Sent(ESend Result)
	{
		if (!Test.TestTrue(TEXT("admitted"), Result == ESend::Queued)) bFailed = true;
	}

	void OnServer(FHandle H, const FNotice& N)
	{
		Test.TestTrue(TEXT("callback on game thread"), IsInGameThread());
		switch (N.Kind)
		{
		case EEvent::Ready:
			Test.TestTrue(TEXT("ephemeral listener address"), N.Local.Port && N.Local.Address.IsLoopbackAddress());
			Test.TestTrue(TEXT("listener cannot send"), H.Send(Binary) == ESend::WrongMode);
			Client = Connect(GetTransientPackage(), N.Local, [this](FHandle C, const FNotice& In) { OnClient(C, In); }, Options);
			break;
		case EEvent::Accepted:
			Peer = H;
			++Accepted;
			Test.TestTrue(TEXT("new connected handle"), H.Id != Listener.Id && H.IsReady() && N.Remote.Port);
			break;
		case EEvent::Message:
			Test.TestTrue(TEXT("accepted peer receives"), H.Id == Peer.Id);
			Sent(H.Send(N.Bytes));
			break;
		default: Fail(TEXT("listener"), N); break;
		}
	}

	void OnClient(FHandle H, const FNotice& N)
	{
		switch (N.Kind)
		{
		case EEvent::Ready:
		{
			Test.TestTrue(TEXT("ready"), H.IsReady());
			const auto Snapshot = FVaRestTrace::BuildSnapshot();
			const auto* Row = Snapshot.Sockets.FindByPredicate([H](const auto& R) { return R.SocketId == H.Id; });
			Test.TestTrue(TEXT("late attach omits endpoint"), Row && Row->Protocol == TEXT("TCP") && Row->Entry == TEXT("Length32")
				&& Row->bReady && Row->bPartial && Row->ScopeId == 987 && Row->Url.StartsWith(TEXT("tcp://client/")));
			if (N.Attempt == 1) { Sent(H.Send({})); Sent(H.Send(Large)); }
			else Sent(H.Send(Binary));
			break;
		}
		case EEvent::Retrying:
			bRetry = N.Attempt == 1 && N.RetryInSeconds > 0;
			Test.TestTrue(TEXT("no commands during backoff"), H.Send(Binary) == ESend::NotReady);
			break;
		case EEvent::Message:
			++Replies;
			if (Replies == 1) Test.TestTrue(TEXT("empty framed echo"), N.Bytes.IsEmpty());
			else if (Replies == 2)
			{
				Test.TestTrue(TEXT("large partial writes reassembled"), N.Bytes == Large);
				Peer.Close();
			}
			else
			{
				Test.TestTrue(TEXT("second peer, no replay"), bRetry && Accepted == 2 && N.Attempt == 2 && N.Bytes == Binary);
				Listener.Close();
				Test.TestFalse(TEXT("listener owns accepted handles"), Peer.IsValid());
				H.Close();
				bTcp = true;
			}
			break;
		default: Fail(TEXT("client"), N); break;
		}
	}

	void OnUdp(FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
		{
			const auto To = N.Local;
			Sender = BindUdp(GetTransientPackage(), Local, [this, To](FHandle S, const FNotice& In)
			{
				if (In.Kind == EEvent::Ready)
				{
					Test.TestTrue(TEXT("UDP requires destination"), S.Send(Binary) == ESend::WrongMode);
					Test.TestTrue(TEXT("broadcast opt in"), S.SendTo({FIPv4Address::LanBroadcast, To.Port}, Binary) == ESend::InvalidAddress);
					Sent(S.SendTo(To, TArray<uint8>{1,2,3,4,5}));
					Sent(S.SendTo(To, Binary));
					Sent(S.SendTo(To, {}));
				}
				else if (In.Kind == EEvent::Message)
				{
					Test.TestTrue(TEXT("datagram source"), To == In.Remote);
					Test.TestTrue(TEXT("datagram boundaries"), Echoes == 0 ? In.Bytes == Binary : In.Bytes.IsEmpty());
					bUdp = ++Echoes == 2;
				}
				else Fail(TEXT("UDP sender"), In);
			});
		}
		else if (N.Kind == EEvent::Message) Sent(H.SendTo(N.Remote, N.Bytes));
		else if (N.Kind == EEvent::Dropped) bDrop = N.Error == EError::MessageTooLarge && N.Dropped == 1;
		else Fail(TEXT("UDP receiver"), N);
	}

	void Discovery()
	{
		FUdpOptions U;
		U.bBroadcast = true;
		U.MulticastGroup = FIPv4Address(239, 255, 89, 11);
		U.MulticastInterface = Local.Address;
		U.MulticastTtl = 0;
		Group = BindUdp(GetTransientPackage(), {FIPv4Address::Any, 0}, [this, U](FHandle H, const FNotice& N)
		{
			if (N.Kind == EEvent::Ready)
			{
				Sent(H.SendTo({U.MulticastGroup, N.Local.Port}, TArray<uint8>{1}));
				Sent(H.SendTo({FIPv4Address(127, 255, 255, 255), N.Local.Port}, TArray<uint8>{2}));
			}
			else if (N.Kind == EEvent::Message && N.Remote.Address.IsLoopbackAddress())
			{
				bMulticast |= N.Bytes == TArray<uint8>{1};
				bBroadcast |= N.Bytes == TArray<uint8>{2};
				bDiscovery = bBroadcast && bMulticast;
			}
			else Fail(TEXT("UDP discovery"), N);
		}, U);
	}

public:
	explicit FLoopback(FAutomationTestBase& In) : Test(In) {}
	~FLoopback() override
	{
		Listener.Close();
		Client.Close();
		Receiver.Close();
		Sender.Close();
		Group.Close();
		Orphan.Close();
		if (Sink) FVaRestTrace::RemoveSink(Sink.ToSharedRef());
	}

	bool Update() override
	{
		if (Deadline == 0)
		{
			Deadline = FPlatformTime::Seconds() + 15;
			Sink = MakeShared<FMetadataSink>();
			FVaRestTrace::AddSink(Sink.ToSharedRef());
			auto* Owner = NewObject<UCurveFloat>(GetTransientPackage(), NAME_None, RF_Transient);
			Orphan = BindUdp(Owner, Local, [this](FHandle, const FNotice&) { Test.AddError(TEXT("callback after owner expiry")); });
			Test.TestTrue(TEXT("weak owner starts valid"), Orphan.IsValid());
			Owner->MarkAsGarbage();
			Options.Framing = EFraming::Length32;
			Options.MaxRetries = 1;
			Options.RetryDelay = 0.02;
			Options.Limits.ScopeId = 987;
			Large.SetNumUninitialized(300 * 1024);
			for (int32 I = 0; I < Large.Num(); ++I) Large[I] = uint8(I);
			Listener = Listen(GetTransientPackage(), Local, [this](FHandle H, const FNotice& N) { OnServer(H, N); }, Options);
			FUdpOptions U;
			U.Limits.MaxMessageBytes = 4;
			Receiver = BindUdp(GetTransientPackage(), Local, [this](FHandle H, const FNotice& N) { OnUdp(H, N); }, U);
			auto Canceled = BindUdp(GetTransientPackage(), Local, [this](FHandle, const FNotice&) { Test.AddError(TEXT("callback after close")); });
			Canceled.Close();
			if (FParse::Param(FCommandLine::Get(), TEXT("VaRestLoopbackDiscovery"))) Discovery();
			else bDiscovery = true;
			return false;
		}
		if (bFailed) return true;
		if (bTcp && bUdp && bDrop && bDiscovery)
		{
			Test.TestFalse(TEXT("weak owner cancels"), Orphan.IsValid());
			Test.TestTrue(TEXT("metadata delivered with binary capture enabled"), Sink->Messages >= 16);
			Test.TestFalse(TEXT("no native excerpts"), Sink->bLeaked);
			return true;
		}
		if (FPlatformTime::Seconds() <= Deadline) return false;
		Test.AddError(FString::Printf(TEXT("TCP %d accepts, %d echoes. UDP %d echoes, drop %d, multicast %d, broadcast %d"),
			Accepted, Replies, Echoes, bDrop, bMulticast, bBroadcast));
		return true;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLoopbackTest, "VaRest.Sockets.Loopback",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FLoopbackTest::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(FLoopback(*this));
	return true;
}

// A raw peer checks the actual bytes of a different framing mode over a real TCP stream.
class FStreamInterop final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	FHandle Server, Client;
	TArray<uint8> Reply;
	double Deadline = 0;
	bool bDone = false;
	const TArray<uint8> Payload{0, 0xff, 'a'};
	const TArray<uint8> Wire{0, 0xff, 'a', '\r', '\n'};

	void OnRaw(FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
		{
			Test.TestTrue(TEXT("raw cannot send an empty chunk"), H.Send({}) == ESend::InvalidMessage);
			Test.TestTrue(TEXT("delimiter start"), H.Send(TConstArrayView<uint8>(Wire).Left(4)) == ESend::Queued);
			Test.TestTrue(TEXT("delimiter end"), H.Send(TConstArrayView<uint8>(Wire).Right(1)) == ESend::Queued);
		}
		else if (N.Kind == EEvent::Message)
		{
			Reply.Append(N.Bytes);
			if (Reply.Num() < Wire.Num()) return;
			Test.TestTrue(TEXT("exact wire format"), Reply == Wire);
			Test.TestTrue(TEXT("oversized unterminated frame"), H.Send(TArray<uint8>{1,2,3,4,5}) == ESend::Queued);
		}
		else if (N.Kind != EEvent::Closed) Test.AddError(Describe(N.Error));
	}

	void OnServer(FHandle H, const FNotice& N)
	{
		if (N.Kind == EEvent::Ready)
			Client = Connect(GetTransientPackage(), N.Local, [this](FHandle C, const FNotice& In) { OnRaw(C, In); });
		else if (N.Kind == EEvent::Message)
		{
			Test.TestTrue(TEXT("stripped delimiter"), N.Bytes == Payload);
			Test.TestTrue(TEXT("delimiter in payload rejected"), H.Send(TArray<uint8>{'\r','\n'}) == ESend::InvalidMessage);
			Test.TestTrue(TEXT("echo"), H.Send(N.Bytes) == ESend::Queued);
		}
		else if (N.Kind == EEvent::Closed)
		{
			Test.TestTrue(TEXT("malformed peer isolated"), N.Error == EError::MessageTooLarge && !H.IsValid() && Server.IsReady());
			bDone = true;
		}
	}

public:
	explicit FStreamInterop(FAutomationTestBase& In) : Test(In) {}
	~FStreamInterop() override { Server.Close(); Client.Close(); }
	bool Update() override
	{
		if (!Deadline)
		{
			Deadline = FPlatformTime::Seconds() + 10;
			FTcpOptions O;
			O.Framing = EFraming::Delimited;
			O.Delimiter = {'\r', '\n'};
			O.Limits.MaxMessageBytes = 3;
			Server = Listen(GetTransientPackage(), {FIPv4Address::InternalLoopback, 0},
				[this](FHandle H, const FNotice& N) { OnServer(H, N); }, O);
		}
		if (FPlatformTime::Seconds() > Deadline) { Test.AddError(TEXT("framing interop timeout")); return true; }
		return bDone;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FStreamInteropTest, "VaRest.Sockets.StreamInterop",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FStreamInteropTest::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(FStreamInterop(*this));
	return true;
}
}
#endif
