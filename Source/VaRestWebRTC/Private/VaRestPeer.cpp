// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestPeer.h"
#include "VaRestPeerTrace.h"
#include "VaRestWebRTCSettings.h"
#include "Containers/Queue.h"
#include "Modules/ModuleManager.h"
#if defined(__EMSCRIPTEN__)
#include "VaRestBrowser.h"
#include "Serialization/JsonWriter.h"
#else
#include <atomic>

THIRD_PARTY_INCLUDES_START
#include "PreWebRTCApi.h"
#include "api/peer_connection_interface.h"
#include "api/stats/rtcstats_objects.h"
#include "api/task_queue/default_task_queue_factory.h"
#include "rtc_base/ref_counted_object.h"
#include "rtc_base/ssl_adapter.h"
#include "rtc_base/thread.h"
#include "PostWebRTCApi.h"
THIRD_PARTY_INCLUDES_END
#endif

IMPLEMENT_MODULE(FDefaultModuleImpl, VaRestWebRTC)

namespace VaRest::Rtc
{
using EEvent = EVaRestPeerEvent;
constexpr int32 MaxSdp = 64 * 1024;
#if defined(__EMSCRIPTEN__)
#include "VaRestWasmPeer.inl"
#else
using FPeer = webrtc::PeerConnectionInterface;
using FChannel = webrtc::DataChannelInterface;
// Network and worker threads belong to the factory. Signaling must pump even when the game is idle.
struct FService
{
	std::unique_ptr<rtc::Thread> Signaling;
	rtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> Factory;
	bool bSsl = false;

	FService()
	{
		bSsl = rtc::InitializeSSL();
		Signaling = rtc::Thread::Create();
		if (!bSsl || !Signaling || !Signaling->Start()) return;
		webrtc::PeerConnectionFactoryDependencies Deps;
		Deps.signaling_thread = Signaling.get();
		Deps.task_queue_factory = webrtc::CreateDefaultTaskQueueFactory();
		Factory = webrtc::CreateModularPeerConnectionFactory(std::move(Deps));
	}
	~FService()
	{
		Factory = nullptr;
		if (Signaling) Signaling->Stop();
		if (bSsl) rtc::CleanupSSL();
	}
};

struct FRouteSample
{
	FString Path;
	double Seconds = -1;
};

struct FInbox
{
	explicit FInbox(int32 Limit) : MaxPending(FMath::Clamp(Limit, 4, 1024)) {}
	const int32 MaxPending;
	TQueue<FVaRestPeerEvent, EQueueMode::Mpsc> Events;
	// Only one stats request can be outstanding, independent of the application's event budget.
	TQueue<FRouteSample> Samples;
	std::atomic<int32> Pending{0};
	std::atomic<bool> Overflow{false};
	std::atomic<bool> AnswerDue{false};
	std::atomic<bool> Gathered{false};

	void Push(EEvent Kind, TArray<uint8> Data = {}, FString Description = {})
	{
		if (Pending.fetch_add(1) >= MaxPending)
		{
			--Pending;
			Overflow = true;
			return;
		}
		Events.Enqueue({Kind, MoveTemp(Description), MoveTemp(Data)});
	}
};

using FMailbox = TSharedRef<FInbox, ESPMode::ThreadSafe>;

// Copy only the selected pair's candidate classes and RTT on the signaling thread.
struct FStats : webrtc::RTCStatsCollectorCallback
{
	explicit FStats(FMailbox In) : Inbox(In) {}
	static const TCHAR* Type(const webrtc::RTCIceCandidateStats* Candidate)
	{
		if (!Candidate || !Candidate->candidate_type.is_defined()) return TEXT("unknown");
		const auto& Value = *Candidate->candidate_type;
		if (Value == "relay") return TEXT("relay");
		if (Value == "host") return TEXT("host");
		if (Value == "srflx") return TEXT("srflx");
		if (Value == "prflx") return TEXT("prflx");
		return TEXT("unknown");
	}
	void OnStatsDelivered(const rtc::scoped_refptr<const webrtc::RTCStatsReport>& Report) override
	{
		FRouteSample Sample;
		for (const auto* Transport : Report->GetStatsOfType<webrtc::RTCTransportStats>())
		{
			if (!Transport->selected_candidate_pair_id.is_defined()) continue;
			const auto* Pair = Report->GetAs<webrtc::RTCIceCandidatePairStats>(*Transport->selected_candidate_pair_id);
			if (!Pair || !Pair->local_candidate_id.is_defined() || !Pair->remote_candidate_id.is_defined()) continue;
			const TCHAR* From = Type(Report->GetAs<webrtc::RTCLocalIceCandidateStats>(*Pair->local_candidate_id));
			const TCHAR* To = Type(Report->GetAs<webrtc::RTCRemoteIceCandidateStats>(*Pair->remote_candidate_id));
			const bool bRelay = FCString::Strcmp(From, TEXT("relay")) == 0 || FCString::Strcmp(To, TEXT("relay")) == 0;
			const bool bUnknown = FCString::Strcmp(From, TEXT("unknown")) == 0 || FCString::Strcmp(To, TEXT("unknown")) == 0;
			Sample.Path = FString::Printf(TEXT("ICE %s (%s to %s)"), bRelay ? TEXT("via TURN") : bUnknown ? TEXT("pair") : TEXT("direct"), From, To);
			if (Pair->current_round_trip_time.is_defined()) Sample.Seconds = *Pair->current_round_trip_time;
			break;
		}
		Inbox->Samples.Enqueue(MoveTemp(Sample));
	}
	FMailbox Inbox;
};

struct FLocal : webrtc::SetLocalDescriptionObserverInterface
{
	explicit FLocal(FMailbox In) : Inbox(In) {}
	void OnSetLocalDescriptionComplete(webrtc::RTCError Error) override
	{
		if (!Error.ok()) Inbox->Push(EEvent::Error, {}, TEXT("Cannot set local description"));
	}
	FMailbox Inbox;
};

struct FRemote : webrtc::SetRemoteDescriptionObserverInterface
{
	FRemote(FMailbox In, bool bOffer) : Inbox(In), bAnswer(bOffer) {}
	void OnSetRemoteDescriptionComplete(webrtc::RTCError Error) override
	{
		if (!Error.ok()) Inbox->Push(EEvent::Error, {}, TEXT("Remote description rejected"));
		else if (bAnswer) Inbox->AnswerDue = true;
	}
	FMailbox Inbox;
	bool bAnswer;
};

class FConnection final : public IVaRestPeer, private webrtc::PeerConnectionObserver, private webrtc::DataChannelObserver
{
public:
	FConnection(TSharedRef<FService> InService, const UVaRestWebRTCSettings& Settings)
		: Service(InService)
		, Inbox(MakeShared<FInbox, ESPMode::ThreadSafe>(Settings.MaxPendingEvents))
		, MaxPayload(FMath::Clamp(Settings.MaxMessageBytes, 1, 16384))
		, MaxBuffered(FMath::Clamp(Settings.MaxBufferedBytes, 16384, 16777216))
	{}
	~FConnection() override { Close(); }

	bool Initialize(TConstArrayView<FVaRestIceServer> Servers, uint64 ScopeId, EVaRestPeerDelivery Delivery)
	{
		if (!Service->Factory) return false;
		FPeer::RTCConfiguration Config;
		Config.sdp_semantics = webrtc::SdpSemantics::kUnifiedPlan;
		for (const auto& Item : Servers)
		{
			FPeer::IceServer Ice;
			Ice.urls.emplace_back(TCHAR_TO_UTF8(*Item.Url));
			Ice.username = TCHAR_TO_UTF8(*Item.Username);
			Ice.password = TCHAR_TO_UTF8(*Item.Credential);
			Config.servers.push_back(std::move(Ice));
		}
		auto Result = Service->Factory->CreatePeerConnectionOrError(Config, webrtc::PeerConnectionDependencies(this));
		if (!Result.ok()) return false;
		Peer = Result.MoveValue();
		webrtc::DataChannelInit Init;
		Init.negotiated = true;
		Init.id = 0;
		if (Delivery == EVaRestPeerDelivery::UnreliableUnordered)
		{
			Init.ordered = false;
			Init.maxRetransmits = 0;
		}
		auto Created = Peer->CreateDataChannelOrError("varest", &Init);
		if (!Created.ok()) return false;
		Channel = Created.MoveValue();
		Channel->RegisterObserver(this);
		Trace.Begin(ScopeId);
		return true;
	}

	bool StartOffer() override
	{
		check(IsInGameThread());
		if (bClosing || !Peer || bStarted) return false;
		bStarted = bCaller = true;
		Trace.Start(true);
		if (!Peer) return false;
		Local();
		return true;
	}

	bool AcceptOffer(const FString& Sdp) override { return Remote(Sdp, true); }
	bool AcceptAnswer(const FString& Sdp) override { return Remote(Sdp, false); }

	bool Poll(FVaRestPeerEvent& Event) override
	{
		check(IsInGameThread());
		if (!Peer || bClosing || bPolling) return false;
		TGuardValue<bool> Polling(bPolling, true);
		if (Inbox->Overflow.exchange(false))
		{
			Event = {EEvent::Error, TEXT("Peer receive queue exceeded"), {}};
			Trace.Finish(Event.Description, false, true);
			Close();
			return true;
		}
		if (bOpen) SampleRoute();
		if (!Peer) return false;
		if (Inbox->AnswerDue.exchange(false)) Local();
		// Non-trickle ICE. Publish a single SDP after candidate collection finishes.
		if (!bPublished && Inbox->Gathered.exchange(false))
		{
			bPublished = true;
			std::string Sdp;
			const auto* Description = Peer->local_description();
			if (Description && Description->ToString(&Sdp) && Sdp.size() <= MaxSdp)
				Inbox->Push(bCaller ? EEvent::Offer : EEvent::Answer, {}, UTF8_TO_TCHAR(Sdp.c_str()));
			else Inbox->Push(EEvent::Error, {}, TEXT("Cannot serialize local description"));
		}
		if (!Inbox->Events.Dequeue(Event)) return false;
		--Inbox->Pending;
		switch (Event.Kind)
		{
		case EEvent::Offer: Trace.Signal(TEXT("Local offer ready")); break;
		case EEvent::Answer: Trace.Signal(TEXT("Local answer ready")); break;
		case EEvent::Open:
			bOpen = true;
			Trace.Open();
			SampleRoute();
			break;
		case EEvent::Message: Trace.Message(Event.Bytes, EVaRestTraceSocketDirection::In); break;
		case EEvent::Closed:
		case EEvent::Error:
			Trace.Finish(Event.Kind == EEvent::Closed ? FString(TEXT("DataChannel closed")) : Event.Description, false, Event.Kind == EEvent::Error);
			Close();
			break;
		}
		return true;
	}

	bool Send(TConstArrayView<uint8> Payload) override
	{
		check(IsInGameThread());
		if (bClosing || !Channel || Channel->state() != FChannel::kOpen) return Trace.Drop(TEXT("Channel is not open"));
		if (Payload.IsEmpty() || Payload.Num() > MaxPayload) return Trace.Drop(TEXT("Invalid message size"));
		if (Channel->buffered_amount() + Payload.Num() > MaxBuffered) return Trace.Drop(TEXT("Send buffer full"));
		if (!Channel->Send(webrtc::DataBuffer(rtc::CopyOnWriteBuffer(Payload.GetData(), Payload.Num()), true)))
			return Trace.Drop(TEXT("DataChannel rejected send"));
		Trace.Message(Payload, EVaRestTraceSocketDirection::Out);
		return true;
	}

	void Close() override
	{
		check(IsInGameThread());
		if (bClosing) return;
		bClosing = true;
		Trace.Finish(TEXT("Closed locally"), true, false);
		if (Channel)
		{
			Channel->UnregisterObserver();
			Channel->Close();
			Channel = nullptr;
		}
		if (Peer)
		{
			Peer->Close();
			Peer = nullptr;
		}
	}

private:
	void SampleRoute()
	{
		if (!Peer || !Trace.Active()) return;
		FRouteSample Sample;
		if (bSampling && Inbox->Samples.Dequeue(Sample))
		{
			bSampling = false;
			if (!Sample.Path.IsEmpty()) Trace.UpdatePath(MoveTemp(Sample.Path), Sample.Seconds);
		}
		const double Now = FPlatformTime::Seconds();
		if (!Peer || bSampling || Now < NextSample) return;
		bSampling = true;
		NextSample = Now + 1.0;
		Peer->GetStats(rtc::make_ref_counted<FStats>(Inbox).get());
	}
	void Local() { Peer->SetLocalDescription(rtc::make_ref_counted<FLocal>(Inbox)); }
	bool Remote(const FString& Sdp, bool bOffer)
	{
		check(IsInGameThread());
		if (bClosing || !Peer || bRemote || Sdp.IsEmpty() || Sdp.Len() > MaxSdp ||
			(bOffer ? bStarted : !bCaller || !bPublished)) return false;
		auto Type = bOffer ? webrtc::SdpType::kOffer : webrtc::SdpType::kAnswer;
		auto Description = webrtc::CreateSessionDescription(Type, TCHAR_TO_UTF8(*Sdp), nullptr);
		if (!Description) { Trace.Signal(TEXT("Invalid remote description")); return false; }
		bRemote = bStarted = true;
		if (bOffer) Trace.Start(false);
		else Trace.Signal(TEXT("Received answer"));
		if (!Peer) return false;
		Peer->SetRemoteDescription(std::move(Description), rtc::make_ref_counted<FRemote>(Inbox, bOffer));
		return true;
	}
	void OnSignalingChange(FPeer::SignalingState) override {}
	void OnIceCandidate(const webrtc::IceCandidateInterface*) override {}
	void OnDataChannel(rtc::scoped_refptr<FChannel> Extra) override { Extra->Close(); }
	void OnIceGatheringChange(FPeer::IceGatheringState State) override
	{
		if (State == FPeer::kIceGatheringComplete) Inbox->Gathered = true;
	}
	void OnConnectionChange(FPeer::PeerConnectionState State) override
	{
		if (State == FPeer::PeerConnectionState::kFailed) Inbox->Push(EEvent::Error, {}, TEXT("Peer connection failed"));
	}
	void OnStateChange() override
	{
		if (Channel->state() == FChannel::kOpen) Inbox->Push(EEvent::Open);
		else if (Channel->state() == FChannel::kClosed) Inbox->Push(EEvent::Closed);
	}
	void OnMessage(const webrtc::DataBuffer& Packet) override
	{
		if (!Packet.binary || Packet.size() == 0 || Packet.size() > SIZE_T(MaxPayload))
			Inbox->Push(EEvent::Error, {}, TEXT("Expected a non-empty binary message within the peer limit"));
		else Inbox->Push(EEvent::Message, TArray<uint8>(Packet.data.data(), int32(Packet.size())));
	}

	FPeerTrace Trace;
	bool bOpen = false, bSampling = false, bClosing = false, bPolling = false;
	double NextSample = 0;
	TSharedRef<FService> Service;
	FMailbox Inbox;
	const int32 MaxPayload;
	const uint64 MaxBuffered;
	rtc::scoped_refptr<FPeer> Peer;
	rtc::scoped_refptr<FChannel> Channel;
	bool bStarted = false, bCaller = false, bRemote = false, bPublished = false;
};
#endif
// Trace observers run synchronously. A game can close or even release its
// handle from one. Keep the native observer alive through the outer call.
class FPeerHandle final : public IVaRestPeer
{
public:
	explicit FPeerHandle(TSharedRef<FConnection> InConnection) : Connection(MoveTemp(InConnection)) {}
	~FPeerHandle() override { Close(); }
	bool StartOffer() override { return Pin()->StartOffer(); }
	bool AcceptOffer(const FString& Sdp) override { return Pin()->AcceptOffer(Sdp); }
	bool AcceptAnswer(const FString& Sdp) override { return Pin()->AcceptAnswer(Sdp); }
	bool Poll(FVaRestPeerEvent& Event) override { return Pin()->Poll(Event); }
	bool Send(TConstArrayView<uint8> Bytes) override { return Pin()->Send(Bytes); }
	void Close() override { Pin()->Close(); }
private:
	TSharedRef<FConnection> Pin() const { return Connection; }
	TSharedRef<FConnection> Connection;
};
}

TUniquePtr<IVaRestPeer> IVaRestPeer::Create()
{
	return CreateWithProjectDefaults(EVaRestPeerDelivery::ReliableOrdered);
}

TUniquePtr<IVaRestPeer> IVaRestPeer::CreateWithProjectDefaults(EVaRestPeerDelivery Delivery)
{
	check(IsInGameThread());
	TArray<FVaRestIceServer> Servers;
	for (const FString& Entry : GetDefault<UVaRestWebRTCSettings>()->StunServers)
	{
		const FString Url = Entry.TrimStartAndEnd();
		if (Url.IsEmpty()) continue;
		if (!Url.StartsWith(TEXT("stun:"), ESearchCase::CaseSensitive) || Url.Contains(TEXT("@")) ||
			Url.Contains(TEXT("?")) || Url.Contains(TEXT("/")) || Url.Len() == 5) return nullptr;
		Servers.Add({Url, {}, {}});
	}
	return Create(Servers, 0, Delivery);
}

TUniquePtr<IVaRestPeer> IVaRestPeer::Create(TConstArrayView<FVaRestIceServer> Servers, uint64 ScopeId, EVaRestPeerDelivery Delivery)
{
	using namespace VaRest::Rtc;
	check(IsInGameThread());
#if defined(__EMSCRIPTEN__)
	auto Connection = MakeShared<FConnection>(*GetDefault<UVaRestWebRTCSettings>());
#else
	static TWeakPtr<FService> Shared;
	auto Service = Shared.Pin();
	if (!Service) Shared = Service = MakeShared<FService>();
	auto Connection = MakeShared<FConnection>(Service.ToSharedRef(), *GetDefault<UVaRestWebRTCSettings>());
#endif
	if (!Connection->Initialize(Servers, ScopeId, Delivery)) return nullptr;
	return MakeUnique<FPeerHandle>(MoveTemp(Connection));
}
