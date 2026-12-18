// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayGameMode.h"
#include "IRelayProfileAdapter.h"
#include "Features/IModularFeatures.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/FileHelper.h"
#include "Modules/ModuleManager.h"
#include "TimerManager.h"
#include "VaRestAuth.h"
#include "VaRestJsonConvert.h"
#include "VaRestHub.h"
#include "VaRestInspector.h"
#include "VaRestSioTyped.h"
#include "VaRestSocketHub.h"

IMPLEMENT_MODULE(FDefaultModuleImpl, RelayLab)
DEFINE_LOG_CATEGORY_STATIC(LogRelay, Log, All);

void ARelayGameMode::BeginPlay()
{
	Super::BeginPlay();
	if (IsRunningDedicatedServer()) return;
	bSmoke = FParse::Param(FCommandLine::Get(), TEXT("RelaySmoke"));
	UVaRestHub* Hub = UVaRestHub::Get(this);
	if (!Hub)
	{
		UE_LOG(LogRelay, Error, TEXT("Missing game instance hub"));
		if (bSmoke) FPlatformMisc::RequestExitWithStatus(false, 1);
		return;
	}
	constexpr auto Url = TEXT("http://127.0.0.1:18772");
	auto* Services = GetGameInstance()->GetSubsystem<URelayServices>();
	FString Error;
	const auto Acquire = [&](FVaRestClient& Client)
	{
		if (!Client.IsValid()) Client = Hub->MakeClient(Url, Error);
		return Client.IsValid();
	};
	if (!Services || !Acquire(Services->Api) || !Acquire(Services->Session) || !Acquire(Services->Outbox))
	{
		UE_LOG(LogRelay, Error, TEXT("Relay could not start networking: %s"), *Error);
		if (bSmoke) FPlatformMisc::RequestExitWithStatus(false, 1);
		return;
	}
	Api = Services->Api;
	Session = Services->Session;
	Outbox = Services->Outbox;
	constexpr auto Health = TEXT("http://127.0.0.1:18772/health");
	Api.WithName(TEXT("Station")).WithMaxConcurrent(1).WithTimeout(5.f).WithHealthUrl(Health);
	FVaRestBearerRefreshConfig Refresh;
	Refresh.RefreshPath = TEXT("/refresh");
	Session.WithName(TEXT("Crew")).WithAuth(FVaRestAuth::BearerRefresh(Refresh)).WithTimeout(5.f).WithHealthUrl(Health);

	// Each managed client already has its own reachability group.
	Link = Outbox.GetConnectivity();
	Outbox.WithName(TEXT("Signals")).WithTimeout(5.f);
	FString Name;
	if (Hub->MakeQueueName(TEXT("relay"), TEXT("local"), TEXT("pilot"), Name, QueueError))
	{
		Outbox.WithOfflineQueue(Name);
		Outbox.OnQueuedResult().AddUObject(this, &ThisClass::Replay);
		Outbox.ActivateOfflineQueue(QueueError);
	}
	bWasCapturing = IVaRestInspector::Get().IsCapturing();
	IVaRestInspector::Get().SetCapture(true);
	Select(0);
	MountPanel();
	if (bSmoke) GetWorldTimerManager().SetTimer(Driver, this, &ThisClass::SmokeStep, 0.3f, true);
}

void ARelayGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
	bStopped = true;
	CloseEcho();
	GetWorldTimerManager().ClearAllTimersForObject(this);
	if (Panel && GetWorld()->GetGameViewport()) GetWorld()->GetGameViewport()->RemoveViewportWidgetContent(Panel.ToSharedRef());
	Panel.Reset();
	Operation.Cancel();
	if (Api.IsValid()) Api.CancelAll();
	if (Session.IsValid()) Session.CancelAll();
	if (Outbox.IsValid())
	{
		Outbox.OnQueuedResult().RemoveAll(this);
		Outbox.CancelAll();
	}
	Radio.Close();
	for (auto& Peer : Peers) Peer.Reset();
	Dispatch.Close();
	if (Link && !bWasCapturing)
		if (auto* Inspector = IVaRestInspector::TryGet()) Inspector->SetCapture(false);
	Super::EndPlay(Reason);
}

void ARelayGameMode::Failure(const FVaRestError& Error)
{
	Finish(false, FString::Printf(TEXT("HTTP %d  %s  |  Check relay.py serve and retry."), Error.HttpStatus, *Error.Message));
}

void ARelayGameMode::TickWatchdog()
{
#if RELAY_NATIVE_SOCKETS
	if (Current == 18)
	{
		Finish(false, bLan ? TEXT("No room heard. Check Wi-Fi, multicast permissions and the other host.") : TEXT("No local beacon. Check loopback multicast support."));
		return;
	}
	if (Current == 19) { Finish(false, TEXT("Telemetry stalled. Check the TCP connection.")); return; }
#endif
	if (Current >= 16) { Finish(false, TEXT("Loopback echo timed out. Check the socket in Inspector.")); return; }
	Finish(false, Current == 10 ? TEXT("Peer handshake or exchange timed out.") : TEXT("No reply. Check the service on port 18772."));
}

void ARelayGameMode::Replay(const FVaRestQueuedResult& Result)
{
	if (!QueueId.IsEmpty() && QueueId == Result.QueueId)
	{
		QueueId.Reset();
		Finish(Result.bSuccess, Result.bSuccess ? TEXT("PUT /presence replayed. Server confirmed the update.") : TEXT("Replay failed."));
	}
	else UE_LOG(LogRelay, Display, TEXT("Recovered earlier update, success=%d"), Result.bSuccess);
}

void ARelayGameMode::Act()
{
	if (bStopped) return;
	if (bPrompt)
	{
		bPrompt = false;
		if (Current == 4) Survey.Cancel();
		else
		{
			Status = TEXT("Back online. Waiting for the queued reply...");
			Link->ReportOnline();
			GetWorldTimerManager().SetTimer(Watchdog, this, &ThisClass::TickWatchdog, 12.f);
		}
		return;
	}
	if (bBusy) return;
	// An explicit retry is a fresh probe even before the next scheduled health check.
	if (Current == 6) Session.GetConnectivity()->ReportOnline();
	else if (Current != 5) Api.GetConnectivity()->ReportOnline();
	bBusy = true;
	StartedAt = FPlatformTime::Seconds();
	FinishedAt = 0;
	Status = TEXT("Waiting for the server...");
	GetWorldTimerManager().SetTimer(Watchdog, this, &ThisClass::TickWatchdog, 12.f);
	auto Fail = [this](const FVaRestError& Error) { Failure(Error); };
	switch (Current)
	{
	case 0:
		Api.Get(TEXT("/profile")).Owner(this)
			.OnSuccess([this](const FVaRestJson& Json, const FVaRestResponse& Reply)
			{
				// Strict conversion checks present fields. Check required keys before applying DTO defaults.
				if (Reply.Status != 200 || !Json.IsObject() || !Json.Get(TEXT("online")).IsBool() ||
					!Json.Get(TEXT("displayName")).IsString() || !Json.Get(TEXT("level")).IsNumber())
				{
					Finish(false, TEXT("Profile requires HTTP 200, displayName, level and online."));
					return;
				}
				auto& Features = IModularFeatures::Get();
				if (Features.IsModularFeatureAvailable(IRelayProfileAdapter::Feature()))
				{
					FString ProfileStatus;
					auto& Adapter = Features.GetModularFeature<IRelayProfileAdapter>(IRelayProfileAdapter::Feature());
					const bool bApplied = Adapter.Apply(this, Json, ProfileState, ProfileStatus);
					Finish(bApplied, ProfileStatus);
					return;
				}
				FVaRestJsonConvertOptions Options;
				Options.bStrict = true;
				const auto Result = FVaRestJsonConvert::FromJson<FRelayPilot>(Json, Options);
				if (!Result.HasValue()) { Finish(false, TEXT("Invalid profile field type.")); return; }
				const auto& Pilot = Result.GetValue();
				Finish(Pilot.Level > 0 && !Pilot.DisplayName.IsEmpty(),
					FString::Printf(TEXT("200   %s   /   Level %d   /   %s"), *Pilot.DisplayName, Pilot.Level,
						Pilot.bOnline ? TEXT("online") : TEXT("offline")));
			}).OnError(Fail).Send();
		break;
	case 1:
		Api.Post(TEXT("/matches")).Owner(this)
			.Body(FVaRestJson::Object().Set(TEXT("map"), TEXT("Pass")).Set(TEXT("ranked"), true).Set(TEXT("maxPlayers"), 0))
			.OnError([this](const FVaRestError& Error)
			{
				if (Error.HttpStatus == 422) Finish(true, TEXT("422   Zero players rejected. Update the form before trying again."));
				else Failure(Error);
			}).OnSuccess([this](const FVaRestJson&) { Finish(false, TEXT("Expected rejection.")); }).Send();
		break;
	case 2:
		Api.Get(FString(TEXT("/status/")) + FGuid::NewGuid().ToString(EGuidFormats::Digits)).Owner(this)
			.Retry(FVaRestRetryPolicy::Exponential(2).WithDeadline(5.f))
			.OnSuccess([this](const FVaRestJson& Data, const FVaRestResponse& Reply)
			{
				Finish(Reply.Attempts == 2 && Data[TEXT("status")].AsBool(),
					FString::Printf(TEXT("503  >  200   /   %d attempts   /   service restored"), Reply.Attempts));
			}).OnError(Fail).Send();
		break;
	case 3:
		Api.Get(TEXT("/config")).Owner(this).Cache(FVaRestCachePolicy::MemoryAndDisk())
			.OnSuccess([this](const FVaRestJson&)
			{
				Api.Get(TEXT("/config")).Owner(this).Cache(FVaRestCachePolicy::MemoryAndDisk())
					.OnSuccess([this](const FVaRestJson& Data, const FVaRestResponse& Reply)
					{
						const int32 Rate = int32(Data[TEXT("tickRate")].AsDouble());
						Finish(Reply.bFromCache && Rate == 30, FString::Printf(TEXT("%d Hz   /   second read %s"), Rate,
							Reply.bFromCache ? TEXT("from cache") : TEXT("missed cache")));
					}).OnError([this](const FVaRestError& E) { Failure(E); }).Send();
			}).OnError(Fail).Send();
		break;
	case 4:
		bPrompt = true;
		Status = TEXT("GET /slow in flight. Cancel within two seconds.");
		Survey = Api.Get(TEXT("/slow")).Owner(this).Priority(EVaRestPriority::Low)
			.OnError([this](const FVaRestError& Error)
			{
				if (Error.Kind == EVaRestErrorKind::Canceled) Finish(true, TEXT("Canceled. The request slot is free again."));
				else Failure(Error);
			}).OnSuccess([this](const FVaRestJson&) { Finish(false, TEXT("Request finished. Try again and cancel sooner.")); }).Send();
		break;
	case 5:
		if (!QueueError.IsEmpty() && (!Outbox.ActivateOfflineQueue(QueueError) || !QueueError.IsEmpty())) { Finish(false, QueueError); break; }
		Link->ReportOffline();
		Outbox.Put(TEXT("/presence")).Owner(this).Body(FVaRestJson::Object().Set(TEXT("open"), true))
			.QueueWhenOffline().OnQueued([this](const FString& Id)
			{
				QueueId = Id;
				GetWorldTimerManager().ClearTimer(Watchdog);
				bPrompt = true;
				Status = TEXT("Offline. One write saved on disk. Reconnect to deliver it.");
			}).OnError(Fail).Send();
		break;
	case 6:
		Session.Post(TEXT("/login")).NoAuth().Owner(this)
			.Body(FVaRestJson::Object().Set(TEXT("user"), TEXT("neo")).Set(TEXT("password"), TEXT("trinity")))
			.OnSuccess([this](const FVaRestJson& Tokens)
			{
				if (Tokens[TEXT("accessToken")].AsString().IsEmpty() || Tokens[TEXT("refreshToken")].AsString().IsEmpty() ||
					!Session.SetSession(Tokens[TEXT("accessToken")].AsString(), Tokens[TEXT("refreshToken")].AsString(), Tokens[TEXT("expiresIn")].AsDouble()))
				{
					Finish(false, TEXT("Invalid login response."));
					return;
				}
				Session.Post(TEXT("/expire")).NoAuth().Owner(this).OnSuccess([this](const FVaRestJson&)
				{
					Session.Get(TEXT("/protected")).RequireAuth().Owner(this)
						.OnSuccess([this](const FVaRestJson& Data, const FVaRestResponse& Reply)
						{
							Finish(Reply.Attempts == 2 && Data[TEXT("ok")].AsBool(), TEXT("401  >  refresh  >  200   /   token renewed"));
						}).OnError([this](const FVaRestError& E) { Failure(E); }).Send();
				}).OnError([this](const FVaRestError& E) { Failure(E); }).Send();
			}).OnError(Fail).Send();
		break;
	case 7:
	{
		const FString File = FPaths::ProjectSavedDir() / TEXT("RelayProfile.json");
		Api.Get<void>(TEXT("/profile")).Owner(this).SaveTo(File).OnSuccess([this, File]()
		{
			FString Profile;
			if (!FFileHelper::LoadFileToString(Profile, *File) || !Profile.Contains(TEXT("displayName")))
			{
				Finish(false, TEXT("Cannot read the profile."));
				return;
			}
			Api.Post(TEXT("/echo")).Owner(this).Query(TEXT("relay"), TEXT("local game"))
				.BodyFile(File, TEXT("application/json"))
				.OnSuccess([this, Profile](const FVaRestJson& Data)
				{
					Finish(Data[TEXT("body")].AsString() == Profile, TEXT("Saved/RelayProfile.json   /   upload checked"));
				}).OnError([this](const FVaRestError& E) { Failure(E); }).Send();
		}).OnError(Fail).Send();
		break;
	}
	case 8:
		if (auto* Hub = UVaRestSocketHub::Get(this))
		{
			bReconnected = false;
			FVaRestReconnectPolicy Policy;
			Policy.MaxAttempts = 2;
			Radio = Hub->Make(TEXT("ws://127.0.0.1:18772/radio")).WithReconnect(Policy)
				.OnReady(this, [this](const FVaRestSocketOpen&)
				{
					Radio.Send(FStringView(bReconnected ? TEXT("ping 02") : TEXT("drop")));
				})
				.OnRetryScheduled(this, [this](const FVaRestSocketStatus&, const FVaRestSocketClose&)
				{
					Status = TEXT("Socket closed. Reconnecting...");
					bReconnected = true;
				})
				.OnMessage(this, [this](const FVaRestSocketMessage& Packet)
				{
					if (!Packet.IsBinary() && Packet.Text() == TEXT("ping 02"))
						Radio.SendBinary(TArray<uint8>{0, 2, 255});
					else
						Finish(bReconnected && Packet.IsBinary() && Packet.Bytes() == TArray<uint8>{0, 2, 255},
							TEXT("Reconnected   /   text and three binary bytes echoed"));
				})
				.OnGaveUp(this, [this](const FVaRestError& E, const FVaRestSocketClose&) { Failure(E); }).Connect();
		}
		else Finish(false, TEXT("Socket hub unavailable."));
		break;
	case 9:
		Dispatch = FVaRestSio::Make(this, TEXT("ws://127.0.0.1:18772")).NoReconnect()
			.OnConnect(this, [this](const FVaRestSioConnect&)
			{
				(void)Dispatch.EmitWithAck(TEXT("join"), FString(TEXT("lobby-02"))).Owner(this).Timeout(4.)
					.OnSuccess([this](const FString& Reply) { Finish(Reply == TEXT("joined"), TEXT("Room acknowledged   /   ") + Reply); })
					.OnError([this](const FVaRestError& E) { Failure(E); }).Send();
			}).OnError(this, Fail).Connect();
		break;
	case 10:
	{
		Status = TEXT("Gathering ICE candidates for two local peers...");
		const auto* Hub = UVaRestHub::Get(this);
		for (auto& Peer : Peers) Peer = IVaRestPeer::Create({}, Hub ? Hub->GetScopeId() : 0);
		if (!Peers[0] || !Peers[1] || !Peers[0]->StartOffer())
			Finish(false, TEXT("Could not start WebRTC."));
		else
			GetWorldTimerManager().SetTimer(PeerTimer, this, &ThisClass::PumpPeers, .016f, true);
		break;
	}
	case 11:
	{
		auto Orders = MakeShared<TArray<FString>>();
		Api.Get<void>(TEXT("/mission")).Owner(this)
			.OnSseEvent([this, Orders](const FVaRestServerEvent& Event)
			{
				if (Event.Type != TEXT("mission")) return;
				Orders->Add(Event.Data);
				Status = FString::Printf(TEXT("Order %s / 3    %s"), *Event.Id, *Event.Data);
			})
			.OnSuccess([this, Orders]()
			{
				Finish(Orders->Num() == 3 && Orders->Last() == TEXT("Launch cleared"),
					FString::Join(*Orders, TEXT("  /  ")));
			}).OnError(Fail).Send();
		break;
	}
	case 12:
		Operation = FVaRestGraphQL(Api).Query<FRelayPilot>(TEXT("query Pilot($id: ID!) { pilot(id: $id) { displayName level online } inventory }"))
			.Owner(this).Variable(TEXT("id"), TEXT("Alex")).Field(TEXT("pilot"))
			.OnComplete([this](const TVaRestGraphQLResult<FRelayPilot>& Reply)
			{
				if (!Reply.IsPartial() || !Reply.Value || Reply.Value->Level != 27) { Finish(false, TEXT("Expected a pilot and a field error.")); return; }
				Finish(true, Reply.Value->DisplayName + TEXT("   /   Level 27   /   unavailable field: ") + Reply.Errors.Path(TEXT("[0].path[0]")).AsString());
			}).Send();
		break;
	case 13:
		Operation = FVaRestGraphQL(Api).Mutation<int32>(TEXT("mutation Award($points: Int!) { award(points: $points) }"))
			.Owner(this).Variable(TEXT("points"), 10).Field(TEXT("award"))
			.IdempotencyKey(FGuid::NewGuid().ToString()).Retry(FVaRestRetryPolicy::Exponential(1)).Deadline(5)
			.OnComplete([this](const TVaRestGraphQLResult<int32>& Reply)
			{
				Finish(Reply.IsSuccess() && Reply.Value && *Reply.Value == 10 && Reply.Response.Attempts == 2,
					TEXT("503  >  200   /   two attempts   /   one reward"));
			}).Send();
		break;
#if RELAY_NATIVE_SOCKETS
	case 18:
		RunDiscovery();
		break;
	case 19:
		RunTelemetry();
		break;
	case 16:
	case 17:
		RunSocketEcho(Current == 17);
		break;
#endif
	case 14:
	case 15:
	{
		auto Graph = FVaRestGraphQL(Api);
		Graph.WithWebSocket(UVaRestSocketHub::Get(this), TEXT("ws://127.0.0.1:18772/graphql"));
		auto Scores = MakeShared<TArray<int32>>();
		auto Request = Graph.Subscribe<int32>(TEXT("subscription Score { score }"));
		if (Current == 14) Request.ViaSse();
		Operation = Request.Owner(this).Field(TEXT("score")).Deadline(8)
			.OnData([this, Scores](const TVaRestGraphQLResult<int32>& Update)
			{
				Scores->Add(Update.Value.Get(-1));
				Status = FString::Printf(TEXT("Live score   %d   /   update %d of 3"), Scores->Last(), Scores->Num());
			})
			.OnComplete([this, Scores](const TVaRestGraphQLResult<int32>& End)
			{
				const bool PassedAll = End.IsSuccess() && *Scores == TArray<int32>{10, 20, 30};
				Finish(PassedAll, PassedAll ? TEXT("10  >  20  >  30   /   subscription complete") :
					TEXT("Score stream failed. Inspect the GraphQL operation."));
			}).Send();
		break;
	}
	}
}

// Local signaling for the lab. Only descriptions pass directly between peers.
// The challenge and echo go through the negotiated SCTP DataChannel.
void ARelayGameMode::PumpPeers()
{
	const uint8 Ping[] = {86, 65, 0, 255};
	for (int32 I = 0; I < 2; ++I)
	{
		FVaRestPeerEvent Event;
		while (Peers[I] && Peers[I]->Poll(Event))
		{
			bool bOk = false;
			switch (Event.Kind)
			{
			case EVaRestPeerEvent::Offer:
				Status = TEXT("Offer received. Peer B is preparing the answer.");
				bOk = Peers[1]->AcceptOffer(Event.Description);
				break;
			case EVaRestPeerEvent::Answer:
				Status = TEXT("Answer received. Opening the ordered data channel.");
				bOk = Peers[0]->AcceptAnswer(Event.Description);
				break;
			case EVaRestPeerEvent::Open:
				bOk = I != 0 || Peers[0]->Send(Ping);
				break;
			case EVaRestPeerEvent::Message:
				if (Event.Bytes.Num() != sizeof Ping || FMemory::Memcmp(Event.Bytes.GetData(), Ping, sizeof Ping)) break;
				if (I == 0)
				{
					Finish(true, TEXT("Channel 0   /   4 bytes sent and echoed   /   peers closed"));
					return;
				}
				bOk = Peers[1]->Send(Event.Bytes);
				break;
			default: break;
			}
			if (!bOk)
			{
				Finish(false, Event.Description.IsEmpty() || Event.Kind != EVaRestPeerEvent::Error ?
					TEXT("Peer exchange failed.") : Event.Description);
				return;
			}
		}
	}
}
