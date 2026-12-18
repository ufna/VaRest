// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestGraphQL.h"
#include "VaRestSocket.h"
#include "VaRestSocketHub.h"

namespace VaRest::GraphQL
{
	FVaRestGraphQLResponse Failure(EVaRestErrorKind Kind, FString Reason);
	FString Prepare(FCall& Call, FVaRestJson& Body, FString& Display);
	struct FCacheEntry
	{
		TArray<uint8> Bytes;
		double Expires = 0;
	};
	struct FConnection;
	struct FClient : TSharedFromThis<FClient>
	{
		FVaRestClient Api;
		FString Endpoint;
		TWeakObjectPtr<UVaRestSocketHub> Hub;
		FString Url;
		TFunction<FVaRestJson()> Init;
		TSharedPtr<FConnection> Socket;
		TMap<uint64, TWeakPtr<FRunning>> Active;
		TMap<FString, FCacheEntry> Entries;
		int32 CacheBytes = 0;
		uint64 Epoch = 0;
		FDelegateHandle Replay;
		~FClient();
		void Clear();
		void Replayed(const FVaRestQueuedResult& Result);
		void Store(FString Key, const FVaRestJson& Envelope, const FVaRestResponse& Response, double Seconds);
		void Attach(const TSharedRef<FRunning>& Run);
		void Detach(uint64 Id);
	};

	struct FRunning : TSharedFromThis<FRunning>
	{
		TSharedPtr<FClient> Client;
		FCall Call;
		FString Display, CacheKey, Partition, Invalid;
		FVaRestJson Body;
		uint64 Id = 0, Epoch = 0;
		FGuid Identity;
		FVaRestRequestHandle Http;
		int32 Events = 0, Reconnects = 0, Attempt = 0;
		double Started = 0, NextStart = 0;
		bool bEnded = false, bPending = true, bSending = false;
		bool IsStream() const { return Call.Kind == EVaRestGraphQLOperation::Subscription; }
		bool IsSocket() const { return IsStream() && Call.Transport == EVaRestGraphQLTransport::WebSocket; }
		bool Current() const;
		bool Tick(float);
		void Begin();
		void SendHttp();
		void OpenSse();
		void Trace(const TCHAR* State, const FVaRestGraphQLResponse& Reply = {}) const;
		void Emit(FVaRestGraphQLResponse Reply);
		void End(FVaRestGraphQLResponse Reply = {}, FString Queued = {});
		void Cancel();
		void Disconnected(bool Retry, FVaRestGraphQLResponse Reply);
	};
}
