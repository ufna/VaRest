// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
// Public Shipping build. Standalone Relay uses same-origin fixtures. Duo supplies its paired transport.
// The Development harness, local ports and certificate bootstrap are excluded.
#include "GameFramework/PlayerController.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/Notifications/SProgressBar.h"

class FWebRelayModule final : public FDefaultGameModuleImpl
{
	using EPeer = EVaRestPeerEvent;
	FTSTicker::FDelegateHandle Handle;
	TWeakObjectPtr<UGameInstance> Owner;
	FVaRestClient Client;
	TUniquePtr<IVaRestPeer> Peers[2];
	FString Http = TEXT("Ready"), Peer = TEXT("Ready"), Pending, Storage = TEXT("Queue ready");
	bool Started = false, Offline = false, Waiting = false, Slow = false;
	int32 Score = 0, Sent = 0;
	double Pulse = -1, PeerDeadline = 0;
	FLinearColor Gold = FLinearColor(1.f,.72f,.018f);
	FLinearColor Navy = FLinearColor(.006f,.012f,.026f);
	FLinearColor Card = FLinearColor(.016f,.032f,.07f);
	FLinearColor Light = FLinearColor(.82f,.89f,1.f);

	TSharedRef<SWidget> Text(const FString& Label, int32 Size, FLinearColor Color)
	{
		return SNew(STextBlock).Text(FText::FromString(Label)).ColorAndOpacity(Color)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", Size));
	}
	TSharedRef<SWidget> Command(TFunction<FString()> Name, TFunction<void()> Action)
	{
		static const FButtonStyle Style = FButtonStyle()
			.SetNormal(FSlateRoundedBoxBrush(FLinearColor::White, 6.f))
			.SetHovered(FSlateRoundedBoxBrush(FLinearColor(1.f,1.3f,1.f), 6.f))
			.SetPressed(FSlateRoundedBoxBrush(FLinearColor(.8f,.8f,.8f), 6.f));
		return SNew(SButton).ButtonStyle(&Style).HAlign(HAlign_Center).VAlign(VAlign_Center).ContentPadding(FMargin(13,14))
			.ButtonColorAndOpacity(Gold)
			.OnClicked_Lambda([this, Action]() { if (Owner.IsValid()) Action(); return FReply::Handled(); })
			[SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold", 16)).ColorAndOpacity(Navy)
				.Text_Lambda([Name] { return FText::FromString(Name()); })];
	}
	TSharedRef<SWidget> Node(const FString& Label, TFunction<FString()> Status)
	{
		return SNew(SBorder).Padding(24).HAlign(HAlign_Center).BorderBackgroundColor(Card)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			[SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)[Text(Label, 16, Gold)]
				+ SVerticalBox::Slot().AutoHeight().Padding(0,12,0,0).HAlign(HAlign_Center)
				[SNew(STextBlock).ColorAndOpacity(Light).Font(FCoreStyle::GetDefaultFontStyle("Bold", 18))
					.Text_Lambda([Status] { return FText::FromString(Status()); })]];
	}
	void Mount()
	{
		static const FProgressBarStyle Bar = FProgressBarStyle()
			.SetBackgroundImage(FSlateRoundedBoxBrush(FLinearColor(.025f,.05f,.09f), 3.f))
			.SetFillImage(FSlateRoundedBoxBrush(FLinearColor::White, 3.f));
		GEngine->GameViewport->AddViewportWidgetContent(
			SNew(SBorder).Padding(20).BorderBackgroundColor(Navy).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			[SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
				[SNew(SBox).WidthOverride(980).HeightOverride(580)
					[SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("VAREST 2    /    RELAY    /    WEBGPU"), 17, Gold)]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,13,0,5)[Text(TEXT("Live in Unreal Engine 5.9"), 38, Light)]
						+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("Disconnect, save a point, then reconnect to send the score."), 18, Light)]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,32,0,0)
						[SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1)[Node(TEXT("UNREAL GAME"), [this] { return FString::Printf(TEXT("Score   %d"), Score); })]
							+ SHorizontalBox::Slot().FillWidth(1.25f).Padding(10,0)[Node(TEXT("HTTP   /   SERVICE"), [this] { return Http; })]
							+ SHorizontalBox::Slot().FillWidth(1)[Node(TEXT("WEBRTC   /   PEER"), [this] { return Peer; })]]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,10)
						[SNew(SBox).HeightOverride(7)[SNew(SProgressBar).Style(&Bar).FillColorAndOpacity(Gold)
							.Percent_Lambda([this] { return TOptional<float>(Pulse < 0 ? 0.f :
								FMath::Clamp(float((FPlatformTime::Seconds() - Pulse) * (Slow ? .85 : 2.5)), 0.f, 1.f)); })]]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,15,0,26)
						[SNew(STextBlock).Font(FCoreStyle::GetDefaultFontStyle("Bold",21)).ColorAndOpacity(Gold)
							.Text_Lambda([this] { return FText::FromString((Offline ? FString(TEXT("Offline    /    ")) : FString(TEXT("Online    /    "))) + Storage); })]
						+ SVerticalBox::Slot().AutoHeight()
						[SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1).Padding(0,0,6,0)[Command([this] { return FString(Offline ? TEXT("Reconnect") : TEXT("Disconnect")); }, [this] { Toggle(); })]
							+ SHorizontalBox::Slot().FillWidth(1).Padding(6,0)[Command([] { return FString(TEXT("Save +1")); }, [this] { Save(); })]
							+ SHorizontalBox::Slot().FillWidth(1).Padding(6,0)[Command([] { return FString(TEXT("Retry a 503")); }, [this] { Read(true); })]
							+ SHorizontalBox::Slot().FillWidth(1).Padding(6,0,0,0)[Command([] { return FString(TEXT("Ping peer")); }, [this] { Ping(); })]]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,14,0,25)
						[SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth()[Command([this] { return FString(Slow ? TEXT("Normal speed") : TEXT("Add 800 ms")); }, [this] { Slow = !Slow; Read(false); })]
							+ SHorizontalBox::Slot().VAlign(VAlign_Center).Padding(20,0)[Text(TEXT("The demo adds delay or returns a 503 on the first attempt."), 16, Light)]]
						+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("Profiles load over HTTP. Saves and both WebRTC peers stay in this tab."), 15, Light)]
					]
				]
			], 10);
	}
	void Read(bool Retry)
	{
		if (Waiting) return;
		if (Offline) { Http = TEXT("Reconnect first"); return; }
		Waiting = true;
		Pulse = FPlatformTime::Seconds();
		Http = Retry ? TEXT("Trying 503...") : TEXT("Loading...");
		const auto Url = FString::Printf(TEXT("/pilot.json?retry=%d&slow=%d&run=%s"), Retry, Slow, *FGuid::NewGuid().ToString(EGuidFormats::Digits));
		Client.Get(Url).Owner(Owner.Get()).Retry(FVaRestRetryPolicy::Exponential(2).WithDeadline(8.f))
			.OnSuccess([this](const FVaRestJson& Data, const FVaRestResponse& Reply)
			{
				Waiting = false;
				if (Offline) return;
				Http = !Data[TEXT("online")].AsBool() ? TEXT("Invalid profile") :
					Reply.Attempts == 2 ? TEXT("503  >  200") : TEXT("200   /   Profile");
			}).OnError([this](const FVaRestError&) { Waiting = false; Http = TEXT("Request failed"); }).Send();
	}
	void Toggle()
	{
		Offline = !Offline;
		if (Offline) Client.GetConnectivity()->ReportOffline();
		else Client.GetConnectivity()->ReportOnline();
		Http = Offline ? TEXT("Disconnected") : TEXT("Connected");
		Pulse = Offline ? -1 : FPlatformTime::Seconds();
	}
	void Save()
	{
		if (!Pending.IsEmpty()) { Storage = TEXT("One save at a time. Reconnect to send."); return; }
		Pulse = FPlatformTime::Seconds();
		Pending = TEXT("saving");
		Storage = TEXT("Saving...");
		Client.Put(TEXT("/relay-save")).Owner(Owner.Get()).Body(FVaRestJson::Object().Set(TEXT("score"), Score + 1))
			.QueueWhenOffline()
			.OnQueued([this](const FString& Id) { Pending = Id; Storage = TEXT("1 saved update waiting for a connection"); })
			.OnSuccess([this](const FVaRestJson&) { Complete(true); })
			.OnError([this](const FVaRestError&) { Complete(false); }).Send();
	}
	void Complete(bool Ok)
	{
		if (Ok) ++Score;
		Pending.Reset();
		Storage = Ok ? TEXT("Update delivered    /    Queue empty") : TEXT("Save failed");
		if (!Offline) Http = Ok ? TEXT("PUT   /   200") : TEXT("PUT failed");
	}
	void Ping()
	{
		if (PeerDeadline > 0) return;
		Pulse = FPlatformTime::Seconds();
		PeerDeadline = Pulse + 12;
		Peer = TEXT("Connecting...");
		for (auto& P : Peers) P = IVaRestPeer::Create({});
		if (!Peers[0] || !Peers[1] || !Peers[0]->StartOffer()) EndPeer(false);
	}
	void EndPeer(bool Ok)
	{
		for (auto& P : Peers) P.Reset();
		PeerDeadline = 0;
		Peer = Ok ? FString::Printf(TEXT("4 B echoed   /   %d"), ++Sent) : TEXT("Unavailable");
	}
	void PumpPeer()
	{
		const TArray<uint8> Packet{42, 0, 255, 7};
		if (FPlatformTime::Seconds() > PeerDeadline) return EndPeer(false);
		for (int32 I = 0; I < 2; ++I)
		{
			FVaRestPeerEvent Event;
			if (!Peers[I]->Poll(Event)) continue;
			switch (Event.Kind)
			{
			case EPeer::Offer: if (!Peers[1]->AcceptOffer(Event.Description)) return EndPeer(false); break;
			case EPeer::Answer: if (!Peers[0]->AcceptAnswer(Event.Description)) return EndPeer(false); break;
			case EPeer::Open: if (!I && !Peers[0]->Send(Packet)) return EndPeer(false); break;
			case EPeer::Message:
				if (Event.Bytes != Packet) return EndPeer(false);
				if (!I) return EndPeer(true);
				if (!Peers[I]->Send(Packet)) return EndPeer(false);
				break;
			default: return EndPeer(false);
			}
		}
	}
	bool Tick(float)
	{
		if (!Started)
		{
			if (!GEngine || !GEngine->GameViewport || !GEngine->GameViewport->GetGameInstance()) return true;
			Owner = GEngine->GameViewport->GetGameInstance();
			auto* PC = Owner->GetFirstLocalPlayerController();
			auto* Hub = UVaRestHub::Get(Owner.Get());
			if (!PC || !Hub) return true;
			const auto Startup = ADuoFlight::Activate(Owner->GetWorld());
			if (Startup == ADuoFlight::EStartup::Waiting) return true;
			Started = true;
			if (Startup == ADuoFlight::EStartup::Playing) return false;
			PC->SetShowMouseCursor(true);
			PC->SetInputMode(FInputModeUIOnly());
			Mount();
			char Root[1024]{};
			MAIN_THREAD_EM_ASM({
				const url = new URL('.', location.href).href.slice(0, -1);
				if (url.length < 1024) stringToUTF8(url, Number($0), 1024);
			}, &Root[0]);
			FString Name, Error;
			Client = Hub->MakeClient(UTF8_TO_TCHAR(Root));
			if (!Client.IsValid() || !Hub->MakeQueueName(TEXT("relay"), TEXT("web"), TEXT("guest"), Name, Error))
			{ Storage = TEXT("Could not start this session"); return false; }
			Client.WithOfflineQueue(Name);
			Client.OnQueuedResult().AddLambda([this](const FVaRestQueuedResult& Result)
			{
				if (Result.QueueId == Pending || Pending.IsEmpty()) Complete(Result.bSuccess);
			});
			if (!Client.ActivateOfflineQueue(Error)) Storage = TEXT("Offline storage unavailable");
			Read(false);
		}
		if (PeerDeadline > 0) PumpPeer();
		return true;
	}
public:
	void StartupModule() override
	{
		Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FWebRelayModule::Tick));
	}
	void ShutdownModule() override
	{
		FTSTicker::RemoveTicker(Handle);
		for (auto& P : Peers) P.Reset();
	}
};
