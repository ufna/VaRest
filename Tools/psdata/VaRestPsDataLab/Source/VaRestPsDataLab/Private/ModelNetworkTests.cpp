// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "RelayModel.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "VaRestHttpTesting.h"
#include "VaRestPeer.h"
#include "VaRestHub.h"
#include "VaRestConnectivity.h"
#include "VaRestSioSocket.h"
#include "VaRestPsData.h"
#include "VaRestSocketHub.h"

namespace RelayModelTests
{
using namespace VaRest::PsData;

struct FDelivery
{
	TStrongObjectPtr<URelayProfile> Pilot{NewObject<URelayProfile>()};
	TArray<int32> Levels;
	bool bFailed = false;
	bool bComplete = false;
	void Receive(const FResult& Result)
	{
		bFailed |= !Result.IsSuccess();
		Levels.Add(*Pilot->Level);
	}
};

class FLoopback final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	TSharedRef<FDelivery> State = MakeShared<FDelivery>();
	FString Url = VaRest::Http::Testing::GetTestServerUrl();
	FVaRestClient Api = FVaRestClient::Make(Url);
	FVaRestSocket Socket;
	TUniquePtr<IVaRestPeer> Peers[2];
	double Until = FPlatformTime::Seconds() + 25;
	int32 Step = 0;
public:
	explicit FLoopback(FAutomationTestBase& In) : Test(In) {}
	~FLoopback() override
	{
		Socket.Close();
		for (auto& Peer : Peers) if (Peer) Peer->Close();
	}
	bool Update() override
	{
		if (State->bFailed || FPlatformTime::Seconds() > Until)
		{
			Test.AddError(FString::Printf(TEXT("Model transport failed at step %d"), Step));
			return true;
		}
		auto* Pilot = State->Pilot.Get();
		switch (Step)
		{
		case 0:
			Api.Get(TEXT("/profile")).OnComplete(Into(Pilot).OnResult([S = State](const FResult& R) { S->Receive(R); })).Send();
			++Step;
			break;
		case 1:
			if (State->Levels.IsEmpty()) break;
			Test.TestTrue(TEXT("HTTP snapshot"), *Pilot->Level == 27 && *Pilot->DisplayName == TEXT("Alex Demo"));
			Api.Post(TEXT("/echo")).Body(Select(Pilot, {TEXT("level")})).OnSuccess([S = State](const FVaRestJson& V)
			{
				S->Pilot->Level = 0;
				S->Receive(PatchInto(S->Pilot.Get()).ApplyText(V[TEXT("body")].AsString()));
			}).Send();
			++Step;
			break;
		case 2:
			if (State->Levels.Num() < 2) break;
			Test.TestEqual(TEXT("HTTP POST echoed"), *Pilot->Level, 27);
			Socket = UVaRestSocketHub::GetForEditor()->Make(Url.Replace(TEXT("http://"), TEXT("ws://")) + TEXT("/ws/echo?fragment=3"))
				.OnMessage([S = State](const FVaRestSocketMessage& Packet)
				{
					auto Update = PatchInto(S->Pilot.Get());
					S->Receive(Packet.IsBinary() ? Update.ApplyBinary(Packet.Bytes()) : Update.ApplyText(Packet.Text()));
				}).Connect();
			++Step;
			break;
		case 3:
			if (!Socket.IsReady()) break;
			Socket.Send(FStringView(TEXT(R"({"level":28})")));
			++Step;
			break;
		case 4:
			if (State->Levels.Num() < 3) break;
			Test.TestEqual(TEXT("Fragmented WS text"), *Pilot->Level, 28);
			Socket.SendBinary(Binary(Pilot));
			Pilot->Level = 0;
			++Step;
			break;
		case 5:
			if (State->Levels.Num() < 4) break;
			Test.TestEqual(TEXT("Fragmented WS binary"), *Pilot->Level, 28);
			Socket.Close();
			for (auto& Peer : Peers) Peer = IVaRestPeer::Create({});
			State->bFailed = !Peers[0] || !Peers[1] || !Peers[0]->StartOffer();
			++Step;
			break;
		default:
			for (int32 I = 0; I < 2; ++I)
			{
				FVaRestPeerEvent Event;
				while (Peers[I]->Poll(Event))
				{
					switch (Event.Kind)
					{
					case EVaRestPeerEvent::Offer: State->bFailed |= !Peers[1]->AcceptOffer(Event.Description); break;
					case EVaRestPeerEvent::Answer: State->bFailed |= !Peers[0]->AcceptAnswer(Event.Description); break;
					case EVaRestPeerEvent::Open:
						if (!I)
						{
							const auto Frame = Binary(Pilot);
							State->bFailed |= !Peers[0]->Send(Frame);
							Pilot->Level = 0;
						}
						break;
					case EVaRestPeerEvent::Message:
						Test.TestTrue(TEXT("WebRTC native binary"), I == 1 && Into(Pilot).ApplyBinary(Event.Bytes).IsSuccess() && *Pilot->Level == 28);
						return true;
					default: State->bFailed = true; break;
					}
				}
			}
		}
		return false;
	}
};

class FSocketPeer final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	TSharedRef<FDelivery> State = MakeShared<FDelivery>();
	FVaRestSioSocket Socket;
	bool bSent = false;
	double Until = FPlatformTime::Seconds() + 15;
public:
	explicit FSocketPeer(FAutomationTestBase& In) : Test(In)
	{
		State->Pilot->Level = 7;
		State->Pilot->DisplayName = TEXT("unchanged");
		Socket = FVaRestSio::Make(UVaRestSocketHub::GetForEditor(), TEXT("PsData"), TEXT("ws://127.0.0.1:18784"))
			.NoReconnect().OnConnect([S = State](const FVaRestSioConnect&) { S->bComplete = true; })
			.OnError([S = State](const FVaRestError&) { S->bFailed = true; })
			.On(TEXT("relayUpdate"), [S = State](const FVaRestSioEvent& Event)
			{
				S->Receive(PatchInto(S->Pilot.Get()).Only({TEXT("level")}).Apply(Event.Args.At(0)));
			}).Connect();
	}
	~FSocketPeer() override { Socket.Close(); }

	bool Update() override
	{
		if (State->bFailed || FPlatformTime::Seconds() > Until)
		{
			Test.AddError(TEXT("Socket.IO model test needs the reference peer on port 18784"));
			return true;
		}
		if (State->bComplete && !bSent)
		{
			bSent = true;
			Socket.Emit(TEXT("relayProfile"), Select(State->Pilot.Get(), {TEXT("level")}));
		}
		if (!State->Levels.Num()) return false;
		Test.TestTrue(TEXT("Socket.IO command and patch"), State->Levels[0] == 8 && *State->Pilot->DisplayName == TEXT("unchanged"));
		return true;
	}
};

class FGraphPeer final : public IAutomationLatentCommand
{
	FAutomationTestBase& Test;
	TSharedRef<FDelivery> State = MakeShared<FDelivery>();
	FVaRestGraphQL Graph{FVaRestClient::Make(TEXT("http://127.0.0.1:18779"))};
	FVaRestGraphQLHandle Operation;
	FVaRestClient Outbox;
	FDelegateHandle Listener;
	FString Receipt;
	int32 Balance = 0;
	int32 Step = 0;
	double Until = FPlatformTime::Seconds() + 25;
public:
	explicit FGraphPeer(FAutomationTestBase& In) : Test(In)
	{
		Graph.WithWebSocket(UVaRestSocketHub::GetForEditor(), TEXT("ws://127.0.0.1:18779/graphql"),
			[] { return FVaRestJson::Object().Set(TEXT("fixture"), TEXT("relay")); });
	}
	~FGraphPeer() override
	{
		Graph.CancelAll();
		if (Listener.IsValid())
		{
			Outbox.OnQueuedResult().Remove(Listener);
			Outbox.GetConnectivity()->ReportOnline();
			FString Ignored;
			Outbox.PauseOfflineQueue(Ignored);
		}
	}
	bool Update() override
	{
		if (State->bFailed || FPlatformTime::Seconds() > Until)
		{
			Test.AddError(FString::Printf(TEXT("GraphQL model failed at step %d"), Step));
			return true;
		}
		auto* Pilot = State->Pilot.Get();
		auto Next = [S = State](const FResult& R) { S->Receive(R); };
		switch (Step)
		{
		case 0: case 1:
			if (Step && State->Levels.IsEmpty()) break;
			if (Step) Pilot->Level = 0;
			Operation = Graph.Query(TEXT("query Profile { pilot(id: \"A\") { displayName level online } }"))
				.CacheFor(60).Field(TEXT("pilot")).OnComplete(Into(Pilot).OnResult(Next)).Send();
			++Step;
			break;
		case 2:
			if (State->Levels.Num() < 2) break;
			Test.TestTrue(TEXT("Network and cached query"), State->Levels == TArray<int32>{27,27} && *Pilot->Online);
			Operation = Graph.Mutation(TEXT("mutation Award($level:Int!) { level: award(points:$level) }"))
				.Variables(Select(Pilot, {TEXT("level")})).IdempotencyKey(FGuid::NewGuid().ToString())
				.OnComplete(PatchInto(Pilot).OnResult(Next)).Send();
			++Step;
			break;
		case 3: case 4:
		{
			if (Step == 3 && State->Levels.Num() < 3) break;
			if (Step == 4 && !State->bComplete) break;
			if (Step == 3)
			{
				Balance = *Pilot->Level;
				Test.TestTrue(TEXT("Mutation retains profile"), Balance >= 27 && *Pilot->Online);
			}
			else Test.TestTrue(TEXT("SSE model patches"), State->Levels == TArray<int32>{4,5,6});
			State->Levels.Reset();
			State->bComplete = false;
			auto Stream = Graph.Subscribe(TEXT("subscription Stream { level: score(from:4) }"));
			if (Step == 3) Stream.ViaSse();
			Operation = Stream.OnData(PatchInto(Pilot).Only({TEXT("level")}).OnResult(Next))
				.OnComplete([S = State](const TVaRestGraphQLResult<FVaRestJson>& End)
				{ S->bFailed |= !End.IsSuccess(); S->bComplete = true; }).Send();
			++Step;
			break;
		}
		case 5:
		{
			if (!State->bComplete) break;
			Test.TestTrue(TEXT("WS model patches"), State->Levels == TArray<int32>{4,5,6} && *Pilot->Online);
			auto* Hub = UVaRestHub::GetForEditor();
			FString Name, Error;
			if (!Hub || !Hub->MakeQueueName(TEXT("model"), TEXT("interop"), FGuid::NewGuid().ToString(), Name, Error))
			{ Test.AddError(TEXT("Missing offline hub")); return true; }
			Outbox = Hub->MakeClient(TEXT("http://127.0.0.1:18779"));
			Outbox.WithOfflineQueue(Name);
			if (!Outbox.ActivateOfflineQueue(Error) || !Error.IsEmpty()) { Test.AddError(Error); return true; }
			Listener = Outbox.OnQueuedResult().AddLambda([this](const FVaRestQueuedResult& Queued)
			{
				const auto R = PatchInto(State->Pilot.Get()).Replay(Queued, Receipt, true);
				State->bFailed |= !R.IsSuccess() || *State->Pilot->Level != Balance + 6;
				State->bComplete = true;
			});
			State->bComplete = false;
			Outbox.GetConnectivity()->ReportOffline();
			Operation = FVaRestGraphQL(Outbox).Mutation(TEXT("mutation Saved($level:Int!){level:award(points:$level)}"))
				.Variables(Select(Pilot, {TEXT("level")})).IdempotencyKey(FGuid::NewGuid().ToString())
				.QueueWhenOffline().OnQueued([this](const FString& Id)
				{
					Receipt = Id;
					State->Pilot->Level = 0;
					Outbox.GetConnectivity()->ReportOnline();
				}).OnComplete([S = State](const TVaRestGraphQLResult<FVaRestJson>&) { S->bFailed = true; }).Send();
			++Step;
			break;
		}
		default:
			return State->bComplete;
		}
		return false;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRelayModelLoopback, "VaRest.PsData.HttpSocketAndWebRTC",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FRelayModelLoopback::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(RelayModelTests::FLoopback(*this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRelayModelSocketIO, "Interop.VaRest.PsData.SocketIO",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FRelayModelSocketIO::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(RelayModelTests::FSocketPeer(*this));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRelayModelGraphQL, "Interop.VaRest.PsData.GraphQL",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FRelayModelGraphQL::RunTest(const FString&)
{
	ADD_LATENT_AUTOMATION_COMMAND(RelayModelTests::FGraphPeer(*this));
	return true;
}
#endif
