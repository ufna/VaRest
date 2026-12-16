// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Modules/ModuleManager.h"
#include "VaRestBrowser.h"
#include "WebProfile.h"
#include "Engine/GameInstance.h"
#include "VaRestClient.h"
#include "VaRestConnectivity.h"
#include "VaRestHub.h"
#include "VaRestSioSocket.h"
#include "VaRestSioTyped.h"
#include "VaRestPeer.h"
#include "VaRestSocketHub.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include <emscripten/heap.h>
#include <emscripten/threading.h>
#include "Widgets/Text/STextBlock.h"

#if UE_BUILD_SHIPPING
#include "WebRelayPlay.inl"
#else
class FWebRelayModule final : public FDefaultGameModuleImpl
{
	using EEvent = FVaRestBrowser::EEvent;
	enum class EStep { Profile, Socket, Lobby, Peers, Datagram, Stream };
	static constexpr const char* TransportUrl = "https://127.0.0.1:18774/echo";
public:
	virtual void StartupModule() override
	{
		TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FWebRelayModule::Tick));
	}

	virtual void ShutdownModule() override
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
		Client.Close();
		for (auto& Peer : Peers) Peer.Reset();
	}
private:
	bool Tick(float)
	{
		if (!GEngine || !GEngine->GameViewport) return true;
		if (!Label)
		{
			GEngine->GameViewport->AddViewportWidgetContent(
				SNew(SBorder).HAlign(HAlign_Center).VAlign(VAlign_Center)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FLinearColor(.007f, .011f, .018f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 14)
					[
						SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold", 24))
						.ColorAndOpacity(FLinearColor(1.f, .75f, .08f))
						.Text(FText::FromString(TEXT("VaRest 2   /   Unreal Engine Web")))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SAssignNew(Label, STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Regular", 15))
						.Text(FText::FromString(TEXT("Connecting to Relay")))
					]
				], 10);
			if (emscripten_is_main_browser_thread() || !MAIN_THREAD_EM_ASM_INT({ return globalThis.crossOriginIsolated ? 1 : 0; }))
				return Finish(false);
			Deadline = FPlatformTime::Seconds() + 45;
			Context = GEngine->GameViewport->GetGameInstance();
			if (!Context.IsValid()) return Finish(false);
			auto* Core = UVaRestHub::Get(Context.Get());
			FString QueueError;
			if (!Core || !Core->MakeQueueName(TEXT("webrelay"), TEXT("local"), TEXT("pilot"), QueueName, QueueError))
				return Finish(false);
			Api = Core->MakeClient(TEXT("http://127.0.0.1:18773"));
			const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
			const FString Route = TEXT("/web-profile/") + Suffix;
			auto Fail = [this](const FVaRestError& Error)
			{
				UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_HTTP failed kind=%d status=%d %s %s"), int32(Error.Kind), Error.HttpStatus, *Error.Code, *Error.Message);
				bFailed = true;
			};
			Api.Get<FWebProfile>(Route).Owner(Context.Get()).Cache(FVaRestCachePolicy::MemoryAndDisk())
				.Retry(FVaRestRetryPolicy::Exponential(2).WithDeadline(8.f))
				.OnSuccess([this, Route, Fail](const FWebProfile& Profile, const FVaRestResponse& Reply)
				{
					if (!Profile.bOnline || Profile.CertificateHash.Len() != 44 || Reply.Status != 200 || Reply.Attempts != 2)
					{ bFailed = true; return; }
					UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_HTTP retry=2"));
					Api.Get<FWebProfile>(Route).Owner(Context.Get()).Cache(FVaRestCachePolicy::MemoryAndDisk())
						.OnSuccess([this, Fail](const FWebProfile& Cached, const FVaRestResponse& Hit)
						{
							if (!Hit.bFromCache || !Cached.bOnline) { bFailed = true; return; }
							UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_HTTP cache=hit"));
							CachedPin = Cached.CertificateHash;
							Api.WithOfflineQueue(QueueName);
							Api.OnQueuedResult().AddLambda([this](const FVaRestQueuedResult& Result)
							{
								if (Queued.IsEmpty() || Result.QueueId != Queued) return;
								if (!Result.bSuccess) { bFailed = true; return; }
								UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_HTTP replay=delivered"));
								Pin = CachedPin;
							});
							FString Error;
							if (!Api.ActivateOfflineQueue(Error))
							{
								UE_LOG(LogTemp, Display, TEXT("Queue unavailable: %s"), *Error);
								bFailed = true;
								return;
							}
							Api.GetConnectivity()->ReportOffline();
							Api.Put(TEXT("/web-presence")).Owner(Context.Get()).Body(FVaRestJson::Object().Set(TEXT("open"), true))
								.QueueWhenOffline().OnQueued([this](const FString& Id)
								{
									Queued = Id;
									UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_HTTP offline=queued"));
									Api.GetConnectivity()->ReportOnline();
								}).OnError(Fail).Send();
						}).OnError(Fail).Send();
				}).OnError(Fail).Send();
		}
		if (bFailed || FPlatformTime::Seconds() >= Deadline || !Context.IsValid()) return Finish(false);
		if (Step == EStep::Profile && !Pin.IsEmpty())
		{
			const size_t Before = emscripten_get_heap_size();
			if (!emscripten_resize_heap(Before + 65536) || emscripten_get_heap_size() <= Before) return Finish(false);
			UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_WORKER isolated=1 grew=1"));
			Step = EStep::Socket;
			auto* Hub = UVaRestSocketHub::Get(Context.Get());
			if (!Hub) return Finish(false);
			Radio = Hub->Make(TEXT("ws://127.0.0.1:18773/ws/echo")).NoReconnect()
				.OnReady(Context.Get(), [this](const FVaRestSocketOpen&) { Radio.SendBinary(TArray<uint8>(Packet, sizeof Packet)); })
				.OnMessage(Context.Get(), [this](const FVaRestSocketMessage& Reply)
				{
					bEcho = Reply.IsBinary() && Reply.Bytes() == TArray<uint8>(Packet, sizeof Packet);
					bFailed = !bEcho;
				})
				.OnGaveUp(Context.Get(), [this](const FVaRestError&, const FVaRestSocketClose&) { bFailed = true; }).Connect();
		}
		if (Step == EStep::Socket && bEcho)
		{
			UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_SOCKET echo"));
			Radio.Close();
			Step = EStep::Lobby;
			Dispatch = FVaRestSio::Make(Context.Get(), TEXT("ws://127.0.0.1:18773")).NoReconnect()
				.OnConnect(Context.Get(), [this](const FVaRestSioConnect&)
				{
					(void)Dispatch.EmitWithAck(TEXT("join"), FString(TEXT("lobby-02"))).Owner(Context.Get()).Timeout(4.)
						.OnSuccess([this](const FString& Reply) { bJoined = Reply == TEXT("joined"); })
						.OnError([this](const FVaRestError&) { bFailed = true; }).Send();
				}).OnError(Context.Get(), [this](const FVaRestError&) { bFailed = true; }).Connect();
		}
		if (Step == EStep::Lobby && bJoined)
		{
			UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_SIO joined"));
			Dispatch.Close();
			Step = EStep::Peers;
			for (auto& Peer : Peers) Peer = IVaRestPeer::Create();
			if (!Peers[0] || !Peers[1] || !Peers[0]->StartOffer()) return Finish(false);
		}
		if (Step == EStep::Peers)
		{
			for (int32 I = 0; I < 2; ++I)
			{
				FVaRestPeerEvent Event;
				if (!Peers[I]->Poll(Event)) continue;
				switch (Event.Kind)
				{
				case EVaRestPeerEvent::Offer: return Peers[1]->AcceptOffer(Event.Description) || Finish(false);
				case EVaRestPeerEvent::Answer: return Peers[0]->AcceptAnswer(Event.Description) || Finish(false);
				case EVaRestPeerEvent::Open: return I == 1 || Peers[0]->Send(Packet) || Finish(false);
				case EVaRestPeerEvent::Message:
					if (Event.Bytes != TArray<uint8>(Packet, sizeof Packet)) return Finish(false);
					if (I == 1) return Peers[I]->Send(Event.Bytes) || Finish(false);
					for (auto& Peer : Peers) Peer.Reset();
					Step = EStep::Datagram;
					TransportOptions = FString::Printf(TEXT("{\"certificateHash\":\"%s\"}"), *Pin);
					return Client.Connect("datagram", TransportUrl, TCHAR_TO_UTF8(*TransportOptions)) || Finish(false);
				default: return Finish(false);
				}
			}
		}
		if (Step == EStep::Datagram || Step == EStep::Stream)
		{
			int32 Size, Status;
			const EEvent Event = Client.Poll(Bytes, sizeof Bytes, Size, Status);
			if (Event == EEvent::None) return true;
			if (Event == EEvent::Open) return Client.Send(Packet, sizeof Packet) || Finish(false);
			if (Event != EEvent::Message || Size != sizeof Packet || FMemory::Memcmp(Bytes, Packet, Size)) return Finish(false);
			if (Step == EStep::Stream) return Finish(true);
			Client.Close();
			Step = EStep::Stream;
			return Client.Connect("stream", TransportUrl, TCHAR_TO_UTF8(*TransportOptions)) || Finish(false);
		}
		return true;
	}

	bool Finish(bool Ok)
	{
		Client.Close();
		for (auto& Peer : Peers) Peer.Reset();
		Label->SetText(FText::FromString(Ok
			? TEXT("HTTP 200      /      WebSocket echo      /      Socket.IO joined\nWebRTC echo      /      WebTransport datagram and stream\n\nAll checks passed")
			: TEXT("Network check failed. See the browser console.")));
		UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_RESULT %s step=%d"), Ok ? TEXT("PASS") : TEXT("FAIL"), int32(Step));
		return false;
	}
	FTSTicker::FDelegateHandle TickHandle;
	TSharedPtr<STextBlock> Label;
	EStep Step = EStep::Profile;
	double Deadline = 0;
	TWeakObjectPtr<UGameInstance> Context;
	FVaRestClient Api;
	FVaRestSocket Radio;
	FVaRestSioSocket Dispatch;
	TUniquePtr<IVaRestPeer> Peers[2];
	FVaRestBrowser Client;
	FString Pin, CachedPin, Queued, QueueName, TransportOptions;
	bool bEcho = false, bJoined = false, bFailed = false;
	static constexpr uint8 Packet[] = {42, 0, 255, 7};
	uint8 Bytes[FVaRestBrowser::Capacity + 1]{};
};

#endif
IMPLEMENT_PRIMARY_GAME_MODULE(FWebRelayModule, WebRelay, "WebRelay");
