// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestGraphQLInternal.h"
#include "Containers/Ticker.h"
#include "VaRestOperationObserver.h"

namespace VaRest::GraphQL
{
// The connection is replaced on every handshake. Only live operations survive a transport loss.
// Volatile frames prevent an old subscribe/complete from crossing the new connection_init.
struct FConnection : TSharedFromThis<FConnection>
{
	TWeakPtr<FClient> Parent;
	TMap<uint64, TWeakPtr<FRunning>> Streams;
	FVaRestSocket Socket;
	FGuid Identity;
	bool bOpen = false, bAck = false, bClosed = false;

	bool Send(const FVaRestJson& Json)
	{
		const auto Result = Socket.Send(Json, EVaRestSend::Volatile);
		if (Result == EVaRestSendResult::Sent || Result == EVaRestSendResult::Queued) return true;
		Stop(false, Failure(EVaRestErrorKind::Connection, TEXT("WebSocket rejected a GraphQL frame")));
		return false;
	}

	void Stop(bool Retry, const FVaRestGraphQLResponse& Reason)
	{
		if (bClosed) return;
		bClosed = true;
		const auto Keep = AsShared();
		if (auto Client = Parent.Pin(); Client && Client->Socket.Get() == this) Client->Socket.Reset();
		auto Pending = MoveTemp(Streams);
		Socket.Close();
		for (auto& Pair : Pending)
			if (auto Run = Pair.Value.Pin()) Run->Disconnected(Retry, Reason);
	}

	void Invalid()
	{
		Stop(false, Failure(EVaRestErrorKind::Decode, TEXT("Invalid graphql-transport-ws message or handshake")));
	}

	void Subscribe(const TSharedPtr<FRunning>& Run)
	{
		if (bClosed || !bAck || !Run || !Run->Current() || !Streams.Contains(Run->Id)) return;
		if (Send(FVaRestJson::Object().Set(TEXT("type"), TEXT("subscribe"))
			.Set(TEXT("id"), LexToString(Run->Id)).Set(TEXT("payload"), Run->Body)))
			Run->Trace(TEXT("Live"));
	}

	void Ready(const FVaRestSocketOpen& Open)
	{
		const auto Client = Parent.Pin();
		if (bClosed || !Client) return;
		if (bOpen || !Open.Protocol.Equals(TEXT("graphql-transport-ws"), ESearchCase::CaseSensitive)) { Invalid(); return; }
		bOpen = true;
		auto Init = FVaRestJson::Object().Set(TEXT("type"), TEXT("connection_init"));
		if (Client->Init)
		{
			const auto Callback = Client->Init;
			const auto Payload = Callback();
			if (bClosed || Identity != VaRest::Http::OperationIdentity(Client->Api)) return;
			if (!Payload.IsObject()) { Stop(false, Failure(EVaRestErrorKind::Auth, TEXT("Expected connection_init payload object"))); return; }
			Init.Set(TEXT("payload"), Payload);
		}
		Send(Init);
	}

	void Receive(const FVaRestSocketMessage& Message)
	{
		if (bClosed) return;
		const auto Client = Parent.Pin();
		if (!Client || Identity != VaRest::Http::OperationIdentity(Client->Api)) { Stop(false, Failure(EVaRestErrorKind::Canceled, TEXT("Login changed"))); return; }
		const auto Root = Message.Json();
		const FString Type = Root[TEXT("type")].AsString();
		const auto Payload = Root[TEXT("payload")];
		auto Is = [&](const TCHAR* T) { return Type.Equals(T, ESearchCase::CaseSensitive); };
		if (!bOpen || Message.IsBinary()) { Invalid(); return; }
		if (Is(TEXT("ping")) || Is(TEXT("pong")) || Is(TEXT("connection_ack")))
		{
			if (Payload.IsValid() && !Payload.IsNull() && !Payload.IsObject()) { Invalid(); return; }
			if (Is(TEXT("pong"))) return;
			if (Is(TEXT("ping")))
			{
				auto Pong = FVaRestJson::Object().Set(TEXT("type"), TEXT("pong"));
				if (Payload.IsObject()) Pong.Set(TEXT("payload"), Payload);
				Send(Pong);
				return;
			}
			if (bAck) { Invalid(); return; }
			bAck = true;
			const auto Copy = Streams;
			for (const auto& Pair : Copy) Subscribe(Pair.Value.Pin());
			return;
		}
		if (!bAck || (!Is(TEXT("next")) && !Is(TEXT("error")) && !Is(TEXT("complete"))) || !Root[TEXT("id")].IsString())
		{ Invalid(); return; }
		const FString Key = Root[TEXT("id")].AsString();
		uint64 Id = 0;
		if (!LexTryParseString(Id, *Key) || LexToString(Id) != Key) return;
		const auto Run = Streams.FindRef(Id).Pin();
		if (!Run || !Run->Current()) return; // A late event after client-side complete is legal.
		if (Is(TEXT("next"))) { Run->Emit(FVaRestGraphQLResponse::Decode(Payload)); return; }
		Streams.Remove(Id);
		if (Is(TEXT("error"))) Run->End(FVaRestGraphQLResponse::Decode(FVaRestJson::Object().Set(TEXT("errors"), Payload)));
		else Run->End();
	}

	void Connect(const TSharedRef<FClient>& Client)
	{
		const auto Weak = AsWeak();
		Socket.WithProtocols({TEXT("graphql-transport-ws")}).WithClient(Client->Api, false).NoReconnect()
			.OnReady([Weak](const FVaRestSocketOpen& Open) { if (auto Link = Weak.Pin()) Link->Ready(Open); })
			.OnMessage([Weak](const FVaRestSocketMessage& Frame) { if (auto Link = Weak.Pin()) Link->Receive(Frame); })
			.OnDisconnected([Weak](const FVaRestSocketClose& End)
			{
				if (auto Link = Weak.Pin())
				{
					const bool Retry = End.Failure == EVaRestSocketFailure::ConnectFailed || End.Failure == EVaRestSocketFailure::ConnectTimeout
						|| End.Failure == EVaRestSocketFailure::HeartbeatTimeout || End.Failure == EVaRestSocketFailure::NoUpgradeResponse
						|| (End.Failure == EVaRestSocketFailure::None && (End.Code == 1006 || End.Code == 1001 || End.Code == 1011 ||
							End.Code == 1012 || End.Code == 1013 || End.Code == 0));
					auto Reply = Failure(End.Code == 4401 || End.Code == 4403 ? EVaRestErrorKind::Auth : EVaRestErrorKind::Connection,
						TEXT("GraphQL WebSocket closed"));
					Reply.Error.Code = LexToString(End.Code);
					Link->Stop(Retry, Reply);
				}
			})
			.OnGaveUp([Weak](const FVaRestError& Error, const FVaRestSocketClose&)
			{
				if (auto Link = Weak.Pin()) Link->Stop(Error.Kind == EVaRestErrorKind::Connection, Failure(Error.Kind, Error.Message));
			}).Connect();
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float)
		{
			if (auto Link = Weak.Pin(); Link && !Link->bAck)
				Link->Stop(true, Failure(EVaRestErrorKind::Timeout, TEXT("GraphQL connection acknowledgement timed out")));
			return false;
		}), 15.f);
	}
};

void FClient::Attach(const TSharedRef<FRunning>& Run)
{
	const FString Origin = Url.StartsWith(TEXT("wss://")) ? TEXT("https://") + Url.Mid(6) :
		Url.StartsWith(TEXT("ws://")) ? TEXT("http://") + Url.Mid(5) : FString();
	if (!Hub.IsValid() || Origin.IsEmpty() || !VaRest::Http::SameOrigin(Api.GetBaseUrl(), Origin))
	{
		Run->End(Failure(EVaRestErrorKind::Config, TEXT("Supply a socket Hub and a WebSocket URL on the HTTP service origin")));
		return;
	}
	if (Run->Call.bRequireAuth && !Init)
	{
		Run->End(Failure(EVaRestErrorKind::Auth, TEXT("Supply an authenticated connection_init provider")));
		return;
	}
	if (Socket && Socket->Identity != Run->Identity)
		Socket->Stop(false, Failure(EVaRestErrorKind::Canceled, TEXT("Login changed")));
	if (!Run->Current()) return;
	if (Socket)
	{
		auto Link = Socket;
		Link->Streams.Add(Run->Id, Run);
		if (Link->bAck) Link->Subscribe(Run);
		return;
	}
	auto Link = MakeShared<FConnection>();
	Link->Parent = AsShared();
	Link->Identity = Run->Identity;
	Link->Socket = Hub->Make(Url);
	if (!Link->Socket.IsValid()) { Run->End(Failure(EVaRestErrorKind::Config, TEXT("Could not create GraphQL socket"))); return; }
	Socket = Link;
	Link->Streams.Add(Run->Id, Run);
	Link->Connect(AsShared());
}

void FClient::Detach(uint64 Id)
{
	auto Link = Socket;
	if (!Link) return;
	if (Link->Streams.Remove(Id) && Link->bAck)
		Link->Send(FVaRestJson::Object().Set(TEXT("type"), TEXT("complete")).Set(TEXT("id"), LexToString(Id)));
	if (Link->Streams.IsEmpty()) Link->Stop(false, {});
}
}
