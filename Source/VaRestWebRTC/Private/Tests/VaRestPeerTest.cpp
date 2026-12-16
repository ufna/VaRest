// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestPeer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "VaRestWebRTCSettings.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "VaRestTrace.h"

namespace VaRest::Rtc
{
struct FPeerCapture final : IVaRestTraceSink
{
	TSet<uint64> Ids;
	int32 Open = 0, Released = 0, In = 0, Out = 0, Drops = 0;
	bool bValid = true;
	TFunction<void()> OnNote;
	FVaRestTraceDetailSettings GetDetail() const override { return {EVaRestTraceDetail::Metadata | EVaRestTraceDetail::Bodies, 0, 0, 4096}; }
	void OnAttached(const FVaRestTraceSnapshot& Snapshot) override
	{
		for (const auto& S : Snapshot.Sockets)
			if (S.Protocol == TEXT("WebRTC") && S.bPartial) Ids.Add(S.SocketId);
	}
	void OnEvent(const FVaRestTraceEvent& Event) override
	{
		if (Event.Source != EVaRestTraceSource::Socket || Event.Kind == EVaRestTraceKind::Excerpt) return;
		if (Event.Kind == EVaRestTraceKind::Socket)
		{
			const auto& S = Event.Payload.Get<FVaRestTraceSocket>();
			if (S.Protocol != TEXT("WebRTC")) return;
			if (S.Phase == EVaRestTraceSocketLifecycle::Created) Ids.Add(S.SocketId);
			else if (Ids.Contains(S.SocketId)) ++Released;
			bValid &= S.Url.StartsWith(TEXT("webrtc://peer/")) && !S.Url.Contains(TEXT("ice-"));
		}
		if (Event.Kind == EVaRestTraceKind::SocketAttempt)
		{
			const auto& A = Event.Payload.Get<FVaRestTraceSocketAttempt>();
			if (Ids.Contains(A.SocketId) && A.Phase == EVaRestTraceSocketAttemptPhase::Open) ++Open;
		}
		if (Event.Kind == EVaRestTraceKind::SocketNote)
		{
			const auto& N = Event.Payload.Get<FVaRestTraceSocketNote>();
			if (!Ids.Contains(N.SocketId)) return;
			if (OnNote) { auto Once = MoveTemp(OnNote); Once(); }
			if (N.Kind == EVaRestTraceSocketNoteKind::SendDropped) ++Drops;
			bValid &= !N.Message.Contains(TEXT("candidate:")) && !N.Message.Contains(TEXT("ice-pwd"));
		}
		if (Event.Kind == EVaRestTraceKind::SocketFrame)
		{
			const auto& F = Event.Payload.Get<FVaRestTraceSocketFrame>();
			if (!Ids.Contains(F.SocketId)) return;
			bValid &= F.FrameId && F.Kind == EVaRestTraceSocketFrameKind::Binary && F.Channel == TEXT("varest") && F.Bytes == 4;
			// The default binary descriptor must fit in the frame's single queue entry.
			bValid &= !F.bExcerptPending && !F.Excerpt.bBinaryCaptured;
#if VAREST_WITH_TRACE_EXCERPTS
			bValid &= F.Excerpt.Kind == EVaRestExcerptKind::Binary && F.Excerpt.TotalBytes == F.Bytes;
#endif
			if (F.Dir == EVaRestTraceSocketDirection::In) ++In;
			else ++Out;
		}
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestPeerTest, "VaRest.WebRTC.DataChannel.RoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FVaRestPeerTest::RunTest(const FString&)
{
	FVaRestTrace::FScopedSinkIsolation Isolation;
	auto* Settings = GetMutableDefault<UVaRestWebRTCSettings>();
	TGuardValue<TArray<FString>> RestoreServers(Settings->StunServers, {TEXT("turn:invalid")});
	TGuardValue<int32> RestoreLimit(Settings->MaxMessageBytes, 4);
	TestFalse(TEXT("Reject TURN in project discovery"), IVaRestPeer::Create().IsValid());
	auto A = IVaRestPeer::Create({}, 81);
	const auto Capture = MakeShared<VaRest::Rtc::FPeerCapture, ESPMode::ThreadSafe>();
	FVaRestTrace::AddSink(Capture);
	ON_SCOPE_EXIT { FVaRestTrace::RemoveSink(Capture); };
	TestEqual(TEXT("Late attachment finds the first peer"), Capture->Ids.Num(), 1);
	Settings->StunServers.Reset();
	auto B = IVaRestPeer::Create();
	Settings->MaxMessageBytes = 16384;
	if (!TestTrue(TEXT("Factory creates two peers"), A && B)) return false;
	const TArray<uint8> Packet{0, 7, 255, 0};
	TestFalse(TEXT("Reject a send before Open"), A->Send(Packet));
	TestFalse(TEXT("Reject invalid SDP"), B->AcceptOffer(TEXT("not sdp")));
	if (!TestTrue(TEXT("Offer admitted"), A->StartOffer())) return false;
	TestFalse(TEXT("Reject renegotiation"), A->StartOffer());
	bool bEchoed = false;
	// These peers pump their own network, worker and signaling threads. No public ICE servers.
	const double End = FPlatformTime::Seconds() + 15.0;
	while (FPlatformTime::Seconds() < End && !bEchoed)
	{
		for (IVaRestPeer* Peer : {A.Get(), B.Get()})
		{
			FVaRestPeerEvent Event;
			while (Peer->Poll(Event))
			{
				switch (Event.Kind)
				{
				case EVaRestPeerEvent::Offer:
					if (!TestTrue(TEXT("Offer reaches B"), B->AcceptOffer(Event.Description))) return false;
					break;
				case EVaRestPeerEvent::Answer:
					if (!TestTrue(TEXT("Answer reaches A"), A->AcceptAnswer(Event.Description))) return false;
					break;
				case EVaRestPeerEvent::Open:
					if (Peer == A.Get())
					{
						TArray<uint8> TooBig;
						TooBig.SetNumZeroed(Packet.Num() + 1);
						TestFalse(TEXT("Existing peer retains project payload limit"), A->Send(TooBig));
						if (!TestTrue(TEXT("Send over SCTP"), A->Send(Packet))) return false;
					}
					break;
				case EVaRestPeerEvent::Message:
					if (!TestTrue(TEXT("Binary payload retained"), Event.Bytes == Packet)) return false;
					if (Peer == A.Get()) bEchoed = true;
					else if (!TestTrue(TEXT("Echo over SCTP"), B->Send(Event.Bytes))) return false;
					break;
				default:
					AddError(TEXT("Peer ended before echo. ") + Event.Description);
					return false;
				}
			}
		}
		FPlatformProcess::Sleep(0.005f);
	}
	TestTrue(TEXT("Received real local echo"), bEchoed);
	A->Close();
	A->Close();
	TestFalse(TEXT("Reject a send after Close"), A->Send(Packet));
	B->Close();
	TestTrue(TEXT("DataChannel trace metadata excludes signaling secrets"), Capture->bValid);
	TestEqual(TEXT("Distinct IDs"), Capture->Ids.Num(), 2);
	TestEqual(TEXT("Open transitions"), Capture->Open, 2);
	TestEqual(TEXT("Incoming payloads"), Capture->In, 2);
	TestEqual(TEXT("Outgoing payloads"), Capture->Out, 2);
	TestEqual(TEXT("Rejected sends on live peers"), Capture->Drops, 2);
	TestEqual(TEXT("Released exactly once per peer"), Capture->Released, 2);
	auto Closing = IVaRestPeer::Create();
	if (!Closing) return false;
	Capture->OnNote = [&] { Closing->Close(); };
	TestFalse(TEXT("Close from offer note cancels before native signaling"), Closing->StartOffer());
	Closing->Close();
	auto Released = IVaRestPeer::Create();
	if (!Released) return false;
	Capture->OnNote = [&] { Released.Reset(); };
	TestFalse(TEXT("Owner may release the peer from a trace observer"), Released->StartOffer());
	TestEqual(TEXT("Reentrant close releases each peer once"), Capture->Released, 4);
	return bEchoed;
}
#endif
