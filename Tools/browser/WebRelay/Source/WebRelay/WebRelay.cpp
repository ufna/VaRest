// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Modules/ModuleManager.h"
#include "VaRestBrowser.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBorder.h"
#include <emscripten/heap.h>
#include <emscripten/threading.h>
#include "Widgets/Text/STextBlock.h"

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
		Peer.Close();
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
			if (!Client.Get("http://127.0.0.1:18773/web-profile", R"({"timeout":10000})")) return Finish(false);
		}
		if (FPlatformTime::Seconds() >= Deadline) return Finish(false);

		for (auto* Connection : {&Client, &Peer})
		{
			int32 Size = 0, Status = 0;
			const EEvent Event = Connection->Poll(Bytes, sizeof Bytes, Size, Status);
			const char* Text = reinterpret_cast<const char*>(Bytes);
			if (Event == EEvent::None) continue;
			switch (Step)
			{
			case EStep::Profile:
			{
				if (Event != EEvent::Response || Status != 200 || Size <= 0 || Size >= int32(sizeof TransportOptions)
					|| !FCStringAnsi::Strstr(Text, "certificateHash") || !FCStringAnsi::Strstr(Text, "online")) return Finish(false);
				// The loopback fixture supplies the ephemeral HTTP/3 certificate pin.
				FMemory::Memcpy(TransportOptions, Bytes, Size + 1);
				Client.Close();
				const size_t Before = emscripten_get_heap_size();
				if (!emscripten_resize_heap(Before + 65536) || emscripten_get_heap_size() <= Before) return Finish(false);
				UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_WORKER isolated=1 grew=1"));
				Step = EStep::Socket;
				if (!Client.Connect("ws", "ws://127.0.0.1:18773/ws/echo")) return Finish(false);
				break;
			}
			case EStep::Socket:
				if (Event == EEvent::Open) return Client.Send(Packet, sizeof Packet) || Finish(false);
				if (Event != EEvent::Message || !Matches(Size)) return Finish(false);
				Client.Close();
				Step = EStep::Lobby;
				if (!Client.Connect("sio", "http://127.0.0.1:18773/")) return Finish(false);
				break;
			case EStep::Lobby:
				if (Event == EEvent::Open)
					return Client.SendText(R"({"name":"join","args":["lobby-02"],"ack":true})") || Finish(false);
				if (Event != EEvent::Ack || !FCStringAnsi::Strstr(Text, "joined")) return Finish(false);
				Client.Close();
				Step = EStep::Peers;
				if (!Client.Connect("rtc") || !Peer.Connect("rtc") || !Client.Signal("start")) return Finish(false);
				break;
			case EStep::Peers:
				switch (Event)
				{
				case EEvent::Offer: return Peer.Signal("offer", Text) || Finish(false);
				case EEvent::Answer: return Client.Signal("answer", Text) || Finish(false);
				case EEvent::Open: return Connection == &Peer || Client.Send(Packet, sizeof Packet) || Finish(false);
				case EEvent::Message:
					if (!Matches(Size)) return Finish(false);
					if (Connection == &Peer) return Peer.Send(Bytes, Size) || Finish(false);
					Peer.Close();
					Client.Close();
					Step = EStep::Datagram;
					return Client.Connect("datagram", TransportUrl, TransportOptions) || Finish(false);
				default: return Finish(false);
				}
			case EStep::Datagram:
			case EStep::Stream:
				if (Event == EEvent::Open) return Client.Send(Packet, sizeof Packet) || Finish(false);
				if (Event != EEvent::Message || !Matches(Size)) return Finish(false);
				if (Step == EStep::Stream) return Finish(true);
				Client.Close();
				Step = EStep::Stream;
				return Client.Connect("stream", TransportUrl, TransportOptions) || Finish(false);
			}
		}
		return true;
	}

	bool Matches(int32 Size) const
	{
		return Size == int32(sizeof Packet) && FMemory::Memcmp(Bytes, Packet, sizeof Packet) == 0;
	}

	bool Finish(bool Ok)
	{
		Client.Close();
		Peer.Close();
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
	FVaRestBrowser Client, Peer;
	static constexpr uint8 Packet[] = {42, 0, 255, 7};
	char TransportOptions[256]{};
	uint8 Bytes[FVaRestBrowser::Capacity + 1]{};
};

IMPLEMENT_PRIMARY_GAME_MODULE(FWebRelayModule, WebRelay, "WebRelay");
