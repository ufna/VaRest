// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Modules/ModuleManager.h"
#include "VaRestBrowser.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Text/STextBlock.h"

class FWebRelayModule final : public FDefaultGameModuleImpl
{
	using EEvent = FVaRestBrowser::EEvent;
	enum class EStep { Profile, Socket, Lobby, Peers };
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
				.BorderBackgroundColor(FLinearColor(.025f, .036f, .055f))
				[SAssignNew(Label, STextBlock).ColorAndOpacity(FLinearColor(1.f, .75f, .08f))
					.Text(FText::FromString(TEXT("VaRest 2   /   Connecting to Relay")))], 10);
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
				if (Event != EEvent::Response || Status != 200 || !FCStringAnsi::Strstr(Text, "online")) return Finish(false);
				Client.Close();
				Step = EStep::Socket;
				if (!Client.Connect("ws", "ws://127.0.0.1:18773/ws/echo")) return Finish(false);
				break;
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
					if (Connection == &Client) return Finish(true);
					return Peer.Send(Bytes, Size) || Finish(false);
				default: return Finish(false);
				}
			}
		}
		return true;
	}

	bool Matches(int32 Size) const
	{
		return Size == sizeof Packet && FMemory::Memcmp(Bytes, Packet, sizeof Packet) == 0;
	}

	bool Finish(bool Ok)
	{
		Client.Close();
		Peer.Close();
		Label->SetText(FText::FromString(Ok
			? TEXT("VaRest 2   /   Unreal Engine Web\n\nHTTP 200     WebSocket echo     Socket.IO joined     WebRTC echo")
			: TEXT("VaRest 2   /   Relay connection failed")));
		UE_LOG(LogTemp, Display, TEXT("VAREST_WEB_RESULT %s step=%d"), Ok ? TEXT("PASS") : TEXT("FAIL"), int32(Step));
		return false;
	}
	FTSTicker::FDelegateHandle TickHandle;
	TSharedPtr<STextBlock> Label;
	EStep Step = EStep::Profile;
	double Deadline = 0;
	FVaRestBrowser Client, Peer;
	static constexpr uint8 Packet[] = {42, 0, 255, 7};
	uint8 Bytes[FVaRestBrowser::Capacity + 1]{};
};

IMPLEMENT_PRIMARY_GAME_MODULE(FWebRelayModule, WebRelay, "WebRelay");
