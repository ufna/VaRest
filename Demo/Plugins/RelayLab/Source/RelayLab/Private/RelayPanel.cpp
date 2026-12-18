// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayGameMode.h"
#include "Brushes/SlateDynamicImageBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Rendering/SlateRenderer.h"
#include "Rendering/DrawElements.h"
#include "Widgets/SLeafWidget.h"
#include "Styling/CoreStyle.h"
#include "TimerManager.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScaleBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

DEFINE_LOG_CATEGORY_STATIC(LogRelayPanel, Log, All);
namespace
{
struct FLesson { const TCHAR* Title; const TCHAR* Tool; const TCHAR* Why; const TCHAR* Action; const TCHAR* Route; };
constexpr FLesson Lessons[] = {
	{TEXT("Player profile"), TEXT("HTTP   /   Typed JSON"), TEXT("Load a player before spawning. Decode the reply into a C++ struct and check the required fields."), TEXT("Load profile"), TEXT("GET  /profile")},
	{TEXT("Input errors"), TEXT("HTTP   /   Validation"), TEXT("Create a match with zero players. A 422 means the form needs a correction. Retrying the same input would waste a request."), TEXT("Send invalid form"), TEXT("POST  /matches")},
	{TEXT("Retry policy"), TEXT("HTTP   /   Backoff"), TEXT("The server returns 503 once. Let the client try again within a five-second deadline and check the attempt count."), TEXT("Test recovery"), TEXT("GET  /status/:id")},
	{TEXT("Response cache"), TEXT("HTTP   /   Memory + disk"), TEXT("Read the server tick rate twice. The response stays fresh for a minute. Check whether the second read crossed the network."), TEXT("Read twice"), TEXT("GET  /config")},
	{TEXT("Cancellation"), TEXT("HTTP   /   Priority"), TEXT("Start a two-second request at low priority. Cancel it before it finishes to free the only request slot."), TEXT("Start request"), TEXT("GET  /slow")},
	{TEXT("Offline queue"), TEXT("HTTP   /   Durable writes"), TEXT("Take this client offline and save your presence to disk. Restore the link to replay the same idempotent PUT."), TEXT("Go offline + save"), TEXT("PUT  /presence")},
	{TEXT("Session refresh"), TEXT("HTTP   /   Bearer auth"), TEXT("Sign in and expire a test token. A protected request triggers a refresh and retries with the new token."), TEXT("Expire token"), TEXT("GET  /protected")},
	{TEXT("File transfer"), TEXT("HTTP   /   File body"), TEXT("Download a profile to disk, upload the file and verify the echoed body against the saved bytes."), TEXT("Transfer file"), TEXT("GET  /profile   +   POST  /echo")},
	{TEXT("WebSocket"), TEXT("WebSocket   /   Reconnect"), TEXT("Force a server restart on the first connection. Reconnect automatically and verify both a text message and a binary echo."), TEXT("Drop connection"), TEXT("WS  /radio")},
	{TEXT("Socket.IO"), TEXT("Socket.IO   /   ACK"), TEXT("Join a lobby over WebSocket. Require the server to acknowledge this exact event within four seconds."), TEXT("Join lobby"), TEXT("EMIT  join   /   lobby-02")},
	{TEXT("WebRTC"), TEXT("WebRTC   /   DataChannel"), TEXT("Exchange an offer and answer locally. Send four binary bytes directly between two peers and verify the echo. No signaling server required here."), TEXT("Connect peers"), TEXT("SCTP   /   DTLS   /   channel 0")},
	{TEXT("Live orders"), TEXT("HTTP   /   Server-Sent Events"), TEXT("Watch three orders arrive on one open request. Each message updates the game before the mission feed closes."), TEXT("Receive orders"), TEXT("GET   /mission   /   SSE")},
	{TEXT("Partial profile"), TEXT("GraphQL   /   Query"), TEXT("Load a pilot and inventory together. The inventory field fails, but the pilot is usable. Look for its error path in the GraphQL tab."), TEXT("Fetch pilot"), TEXT("QUERY   Pilot")},
	{TEXT("One reward"), TEXT("GraphQL   /   Mutation"), TEXT("The server awards ten points but loses its first confirmation. Retry with the same key. Verify two attempts earned just one reward."), TEXT("Claim points"), TEXT("MUTATION   Award")},
	{TEXT("Live score SSE"), TEXT("GraphQL   /   SSE"), TEXT("Receive three score updates on one HTTP request. The server completes the subscription after the third score."), TEXT("Follow score"), TEXT("SUBSCRIBE   Score   /   SSE")},
	{TEXT("Live score WS"), TEXT("GraphQL   /   WebSocket"), TEXT("Follow the same score over a two-way socket. Compare the handshake and event history with the previous SSE experiment in the Inspector."), TEXT("Follow score"), TEXT("SUBSCRIBE   Score   /   WS")},
#if RELAY_NATIVE_SOCKETS
	{TEXT("Binary stream"), TEXT("TCP   /   Length32"), TEXT("Open a local listener. Send four bytes including a zero. The server reads a length prefix, echoes one complete message and closes with the client."), TEXT("Send TCP message"), TEXT("TCP   /   length + 56 41 00 FF")},
	{TEXT("Datagram"), TEXT("UDP   /   Unicast"), TEXT("Send the same bytes to a temporary port. The receiver replies to the source of the datagram. Check the sender and payload before accepting the echo."), TEXT("Send datagram"), TEXT("UDP   /   56 41 00 FF")},
	{TEXT("Find a room"), TEXT("UDP   /   Multicast"), TEXT("Discover a game without its IP address. Try a local beacon or advertise on one device and listen on another device on the same LAN."), TEXT("Try locally"), TEXT("UDP   /   Room beacon")},
	{TEXT("Flight telemetry"), TEXT("TCP   /   Live instruments"), TEXT("Fly a three-second test run. The ship sends speed and fuel ten times a second. Only samples received by mission control draw the chart."), TEXT("Launch flight"), TEXT("TCP   /   Speed (m/s)   /   10 Hz")},
#endif
};
constexpr int32 Count = UE_ARRAY_COUNT(Lessons);
const FLinearColor Mint = FLinearColor::FromSRGBColor(FColor(104,242,207));
const FLinearColor Orange = FLinearColor::FromSRGBColor(FColor(255,152,91));
const FLinearColor Ice = FLinearColor::FromSRGBColor(FColor(200,218,240));
const FLinearColor Ink = FLinearColor::FromSRGBColor(FColor(12,16,30));
const FLinearColor Surface = FLinearColor::FromSRGBColor(FColor(22,31,51));

// The trace is an illustration of the last operation, slowed down for local replies.
class SRelayPath final : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SRelayPath) {}
		SLATE_ARGUMENT(TFunction<double()>, Phase)
		SLATE_ARGUMENT(TFunction<bool()>, HasDisk)
		SLATE_ARGUMENT(TFunction<bool()>, Offline)
		SLATE_ARGUMENT(TFunction<bool()>, Peer)
		SLATE_ARGUMENT(TFunction<bool()>, OneWay)
		SLATE_ARGUMENT(TFunction<TConstArrayView<uint8>()>, Samples)
	SLATE_END_ARGS()
	void Construct(const FArguments& Args)
	{
		Phase = Args._Phase;
		HasDisk = Args._HasDisk;
		Offline = Args._Offline;
		Peer = Args._Peer;
		OneWay = Args._OneWay;
		Samples = Args._Samples;
		SetCanTick(false);
		ForceVolatile(true);
	}
	FVector2D ComputeDesiredSize(float) const override { return FVector2D(820, 250); }
	int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&, FSlateWindowElementList& Out,
		int32 Layer, const FWidgetStyle&, bool) const override
	{
		using P = FVector2f;
		auto Line = [&](TArray<P> Points, FLinearColor Color, float Width = 2)
		{
			FSlateDrawElement::MakeLines(Out, ++Layer, G.ToPaintGeometry(), MoveTemp(Points), ESlateDrawEffect::None, Color, true, Width);
		};
		auto Box = [&](float X, float Y, float W, float H, FLinearColor Color)
		{
			FSlateDrawElement::MakeBox(Out, Layer, G.ToPaintGeometry(P(W,H), FSlateLayoutTransform(P(X,Y))),
				FCoreStyle::Get().GetBrush("WhiteBrush"), ESlateDrawEffect::None, Color);
		};
		const FLinearColor Grid(0.035f,0.06f,0.105f);
		for (int32 X = 10; X < 820; X += 20)
			for (int32 Y = 5; Y < 245; Y += 20) Box(X,Y,2,2,Grid);
		const bool bLocal = Offline();
		const double T = Phase();
		const FLinearColor Signal = bLocal ? Orange : Mint;
		const FLinearColor Wire = bLocal ? Grid : Mint * .55f;
		const auto Received = Samples();
		const bool bOneWay = OneWay();
		if (!Received.IsEmpty())
		{
			Line({{162,117},{206,117}}, Wire);
			Line({{614,117},{656,117},{643,109}}, Wire);
		}
		else if (bOneWay) Line({{162,117},{656,117},{643,109}}, Wire);
		else
		{
			Line({{162,101},{656,101},{643,93}}, Wire);
			Line({{658,133},{164,133},{177,141}}, Wire);
		}
		if (HasDisk())
		{
			Line({{236,133},{236,206},{348,206}}, Orange);
			Box(350,197,23,17,Orange);
			Box(353,201,17,3,Ink);
			Box(353,207,17,3,Ink);
		}
		if (T >= 0 && Received.IsEmpty())
		{
			float U = float(FMath::Fmod(T,1.4) / 1.4);
			float X = bLocal ? 236.f : 164 + 492 * (bOneWay ? U : 1 - FMath::Abs(2 * U - 1));
			float Y = bLocal ? 133 + 73 * U : bOneWay ? 117.f : U < .5f ? 101.f : 133.f;
			Box(X-10,Y-10,20,20,Signal*.28f);
			Box(X-5,Y-5,10,10,Signal);
		}
		auto Monitor = [&](float X, FLinearColor Color)
		{
			Line({{X-47,76},{X+47,76},{X+47,139},{X-47,139},{X-47,76}},Color,4);
			Line({{X,140},{X,154}},Color,4);
			Line({{X-21,155},{X+21,155}},Color,4);
			Line({{X-25,96},{X-14,107},{X-25,118}},Color,4);
			Line({{X-6,118},{X+17,118}},Color,4);
		};
		if (!Received.IsEmpty())
		{
			Box(208,79,404,76,Ink);
			for (int32 I = 0; I < Received.Num(); ++I)
			{
				const float Height = Received[I] * .36f;
				Box(217.f + I * 13, 147 - Height, 9, Height, I + 1 == Received.Num() ? Orange : Mint);
			}
		}
		Monitor(108,Mint);
		if (Peer()) Monitor(712,Orange);
		else for (int32 Y : {76,105,134})
		{
			Box(666,Y,92,22,Orange);
			Box(669,Y+3,86,16,Ink);
			Box(675,Y+8,6,6,bLocal ? Orange : Mint);
			Box(722,Y+9,24,4,Orange);
		}
		return Layer;
	}
private:
	TFunction<TConstArrayView<uint8>()> Samples;
	TFunction<double()> Phase;
	TFunction<bool()> HasDisk, Offline, Peer, OneWay;
};
}

void ARelayGameMode::Select(int32 Index)
{
	if (bBusy) return;
	Current = Index;
	Speeds.Reset();
	Status = Index == 18 ? TEXT("Local mode stays on this device. LAN beacons last ten seconds.") :
		Index == 19 ? TEXT("Ready   /   waiting for launch") : Index >= 16 ? TEXT("Ready   /   IPv4 loopback on a temporary port") :
		Index == 10 ? TEXT("Ready   /   two peers in this process") : TEXT("Ready   /   local server on port 18772");
	StartedAt = FinishedAt = 0;
}

void ARelayGameMode::Finish(bool bPassed, const FString& Message)
{
	if (bStopped || !bBusy) return;
	FinishedAt = FPlatformTime::Seconds();
	bLastOk = bPassed;
	bPrompt = bBusy = false;
	CloseEcho();
#if RELAY_NATIVE_SOCKETS
	bLan = bAdvertise = false;
#endif
	Operation.Cancel();
	GetWorldTimerManager().ClearTimer(PeerTimer);
	for (auto& Peer : Peers) Peer.Reset();
	GetWorldTimerManager().ClearTimer(Watchdog);
	if (Current == 8) Radio.Close();
	if (Current == 9) Dispatch.Close();
	if (!Link->IsOnline()) Link->ReportOnline();
	if (bPassed) Passed.Add(Current);
	Status = (bPassed ? TEXT("OK     ") : TEXT("Retry     ")) + Message;
	UE_LOG(LogRelayPanel, Display, TEXT("Relay %02d %s %s"), Current + 1, Lessons[Current].Title, *Status);
	if (bSmoke && !bPassed) FPlatformMisc::RequestExitWithStatus(false, 1);
}

void ARelayGameMode::SmokeStep()
{
	if (bBusy && !bPrompt) return;
	if (Passed.Num() == Count)
	{
		// Exercise the actual Hub drain after replay. Never block its game-thread completion.
		if (!SmokePause.IsSet())
		{
			SmokePause.Emplace();
			PauseDeadline = FPlatformTime::Seconds() + 10;
			FString Error;
			if (!Outbox.PauseOfflineQueue(Error, &SmokePause.GetValue()))
			{
				UE_LOG(LogRelayPanel, Error, TEXT("Queue pause refused: %s"), *Error);
				FPlatformMisc::RequestExitWithStatus(false, 1);
			}
			return;
		}
		const auto Result = SmokePause->GetResult();
		if (Result == EVaRestQueuePause::Pending && FPlatformTime::Seconds() < PauseDeadline) return;
		if (Result != EVaRestQueuePause::Flushed)
		{
			UE_LOG(LogRelayPanel, Error, TEXT("Queue flush unconfirmed (%d)"), static_cast<int32>(Result));
			FPlatformMisc::RequestExitWithStatus(false, 1);
			return;
		}
		UE_LOG(LogRelayPanel, Display, TEXT("RELAY COMPLETE %d/%d / queue flushed"), Count, Count);
		GetWorldTimerManager().ClearTimer(Driver);
		FPlatformMisc::RequestExitWithStatus(false, 0);
		return;
	}
	if (Passed.Contains(Current)) Select(Current + 1);
	Act();
}

void ARelayGameMode::MountPanel()
{
	auto* View = GetWorld()->GetGameViewport();
	auto* Player = GetWorld()->GetFirstPlayerController();
	if (!View || !Player || !FSlateApplication::IsInitialized()) return;
	Player->SetShowMouseCursor(true);
	Player->SetInputMode(FInputModeGameAndUI().SetHideCursorDuringCapture(false));
	auto Text = [](TFunction<FString()> Read, int32 Size, FLinearColor Color, float Wrap = 0.f)
	{
		return SNew(STextBlock).Text_Lambda([Read] { return FText::FromString(Read()); })
			.Font(FCoreStyle::GetDefaultFontStyle(Size >= 17 ? "Bold" : "Regular", Size))
			.ColorAndOpacity(Color).WrapTextAt(Wrap);
	};
	static const FButtonStyle Button = FButtonStyle()
		.SetNormal(FSlateRoundedBoxBrush(FLinearColor::White, 4.f))
		.SetHovered(FSlateRoundedBoxBrush(FLinearColor(1.25f, 1.25f, 1.25f), 4.f, Ice, 1.f))
		.SetPressed(FSlateRoundedBoxBrush(Ice, 4.f))
		.SetNormalPadding(FMargin(4, 2)).SetPressedPadding(FMargin(4, 3, 4, 1));
	auto List = SNew(SVerticalBox);
	for (int32 I = 0; I < Count; ++I)
	{
		List->AddSlot().FillHeight(1).Padding(0, .5f)
		[
			SNew(SButton).ButtonStyle(&Button).VAlign(VAlign_Center).IsEnabled_Lambda([this] { return !bBusy; })
			.ButtonColorAndOpacity_Lambda([this, I] { return Current == I ? FLinearColor(0.037f,0.157f,0.19f) : FLinearColor(0.008f,0.014f,0.035f); })
			.OnClicked_Lambda([this, I] { Select(I); return FReply::Handled(); })
			[ Text([this, I] { return FString::Printf(TEXT("  %02d    %s    %s"), I+1, Lessons[I].Title,
				Passed.Contains(I) ? TEXT("OK") : TEXT("")); }, 13, Ice) ]
		];
	}
	TSharedPtr<FSlateDynamicImageBrush> Art;
	const FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Art/Relay.png"));
	if (FApp::CanEverRender() && FPaths::FileExists(File))
	{
		FName Name(*File);
		auto Size = FSlateApplication::Get().GetRenderer()->GenerateDynamicImageResource(Name);
		if (Size.X > 0) Art = MakeShared<FSlateDynamicImageBrush>(Name, FVector2D(Size.X, Size.Y));
	}
	auto Card = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Text([this] { return Lessons[Current].Tool; },14,Orange)]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,5)[Text([this] { return Lessons[Current].Title; },25,FLinearColor::White)]
		+ SVerticalBox::Slot().AutoHeight()[Text([this] { return Lessons[Current].Why; },14,Ice,765)]
		+ SVerticalBox::Slot().AutoHeight().Padding(0,14)[Text([this] { return Status; },14,Mint,765)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton).ButtonStyle(&Button).ContentPadding(FMargin(18,10)).ButtonColorAndOpacity(Mint)
				.IsEnabled_Lambda([this] { return !bBusy || bPrompt; })
				.OnClicked_Lambda([this] { Act(); return FReply::Handled(); })
				[Text([this] { return bPrompt ? (Current == 4 ? TEXT("Cancel request") : TEXT("Reconnect")) : Lessons[Current].Action; },17,Ink)]
			]
#if RELAY_NATIVE_SOCKETS
			+ SHorizontalBox::Slot().AutoWidth().Padding(8,0,0,0)
			[
				SNew(SButton).ButtonStyle(&Button).ContentPadding(FMargin(14,10)).ButtonColorAndOpacity(Ink)
				.Visibility_Lambda([this] { return Current == 18 ? EVisibility::Visible : EVisibility::Collapsed; })
				.IsEnabled_Lambda([this] { return !bBusy; })
				.OnClicked_Lambda([this] { bLan = bAdvertise = true; Act(); return FReply::Handled(); })
				[Text([] { return TEXT("Advertise on LAN"); },15,Ice)]
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8,0,0,0)
			[
				SNew(SButton).ButtonStyle(&Button).ContentPadding(FMargin(14,10)).ButtonColorAndOpacity(Ink)
				.Visibility_Lambda([this] { return Current == 18 ? EVisibility::Visible : EVisibility::Collapsed; })
				.IsEnabled_Lambda([this] { return !bBusy; })
				.OnClicked_Lambda([this] { bLan = true; Act(); return FReply::Handled(); })
				[Text([] { return TEXT("Listen on LAN"); },15,Ice)]
			]
#endif
			+ SHorizontalBox::Slot().AutoWidth().Padding(10,0)
			[
				SNew(SButton).ButtonStyle(&Button).ContentPadding(FMargin(16,10)).ButtonColorAndOpacity(Ink)
				.IsEnabled_Lambda([this] { return !bBusy; })
				.OnClicked_Lambda([this] { Select((Current+1)%Count); return FReply::Handled(); })
				[Text([] { return TEXT("Next   >"); },17,Ice)]
			]
		];
	auto Graph = SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SRelayPath)
			.HasDisk([this] { return Current == 3 || Current == 5 || Current == 7; })
			.Offline([this] { return Current == 5 && !Link->IsOnline(); })
			.Peer([this] { return Current == 10 || Current == 18; })
			.OneWay([this] { return Current == 18 || Current == 19; })
			.Samples([this]() -> TConstArrayView<uint8> { return Speeds; })
			.Phase([this]
			{
				double Now = FPlatformTime::Seconds();
				return bBusy || (FinishedAt && bLastOk && Now - FinishedAt < 1.4) ? Now - StartedAt : -1.;
			})
		]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0,38,0,0)
		[Text([this] { return Lessons[Current].Route; },17,FLinearColor::White)]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(47,176,0,0)
		[Text([this] { return Current == 10 ? TEXT("GAME   /   A") : Current == 18 ? TEXT("ROOM") : Current == 19 ? TEXT("SHIP") : TEXT("GAME   /   UE"); },14,Mint)]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(649,176,0,0)
		[Text([this] { return Current == 10 ? TEXT("GAME   /   B") : Current == 16 ? TEXT("TCP ECHO") : Current == 17 ? TEXT("UDP ECHO") : Current == 18 ? TEXT("GAME   /   UE") : Current == 19 ? TEXT("FLIGHT OPS") : TEXT("LOCAL API"); },14,Orange)]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top).Padding(0,165,0,0)
		[Text([this]
		{
			if (bBusy) return FString(Link->IsOnline() ? TEXT("IN FLIGHT") : TEXT("OFFLINE"));
			if (!FinishedAt) return FString(TEXT("READY"));
			return FString::Printf(TEXT("%s    /    %.1f ms total"), bLastOk ? TEXT("COMPLETE") : TEXT("FAILED"), (FinishedAt-StartedAt)*1000);
		},13,Ice)]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(386,194,0,0)
		[Text([this] { return Current == 3 ? TEXT("CACHE") : Current == 5 ? TEXT("OUTBOX") : Current == 7 ? TEXT("FILE") : TEXT(""); },13,Orange)];
	Panel = SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Ink)
	[
		SNew(SScaleBox).Stretch(EStretch::ScaleToFit)
		[
			SNew(SBox).WidthOverride(1200).HeightOverride(675)
			[
				SNew(SOverlay)
				+ SOverlay::Slot().HAlign(HAlign_Left).Padding(30,26)
				[
					SNew(SBox).WidthOverride(274)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0,0,0,14)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth()
							[SNew(SBox).WidthOverride(58).HeightOverride(58)
								[SNew(SImage).Image_Lambda([Art]() -> const FSlateBrush* { return Art.Get(); })]]
							+ SHorizontalBox::Slot().VAlign(VAlign_Center).Padding(12,0)
							[Text([] { return TEXT("VaRest  2"); },24,FLinearColor::White)]
						]
						+ SVerticalBox::Slot().FillHeight(1)[List]
						+ SVerticalBox::Slot().AutoHeight().Padding(0,16,0,0)
						[Text([this] { return FString::Printf(TEXT("  %02d / %d    COMPLETED"), Passed.Num(), Count); },14,Mint)]
					]
				]
				+ SOverlay::Slot().VAlign(VAlign_Top).HAlign(HAlign_Left).Padding(338,40,0,0)
				[Text([] { return TEXT("Relay    /    Network lab"); },21,FLinearColor::White)]
				+ SOverlay::Slot().VAlign(VAlign_Top).HAlign(HAlign_Left).Padding(338,96,0,0)
				[SNew(SBox).WidthOverride(820).HeightOverride(250)
					[SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Surface).Padding(0)[Graph]]]
				+ SOverlay::Slot().VAlign(VAlign_Top).HAlign(HAlign_Left).Padding(338,360,0,0)
				[SNew(SBox).WidthOverride(820).HeightOverride(285)
					[SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(Surface).Padding(23)[Card]]]
				+ SOverlay::Slot().VAlign(VAlign_Top).HAlign(HAlign_Right).Padding(42,32)
				[
					SNew(SButton).ButtonStyle(&Button).ContentPadding(FMargin(16,10)).ButtonColorAndOpacity(Surface)
					.OnClicked_Lambda([this]
					{
						if (auto* PC = GetWorld()->GetFirstPlayerController()) PC->ConsoleCommand(TEXT("VaRest.Inspector.Open"));
						return FReply::Handled();
					})[Text([] { return TEXT("Network Inspector   +"); },14,Ice)]
				]
			]
		]
	];
	View->AddViewportWidgetContent(Panel.ToSharedRef());
}
