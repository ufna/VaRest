// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "VaRestClient.h"
#include "VaRestConnectivity.h"
#include "VaRestHub.generated.h"

class UGameInstance;
namespace VaRest::Http
{
class FHubRuntime;
}
DECLARE_MULTICAST_DELEGATE_OneParam(FVaRestHubConnectivityChanged, bool);
DECLARE_MULTICAST_DELEGATE(FVaRestHubDeinitializing);

/** Shared facade for a real GI or the engine fallback. It is never rooted and never fabricates a game instance. */
UCLASS()
class VARESTHTTP_API UVaRestHub : public UObject
{
	GENERATED_BODY()
public:
	static UVaRestHub* Get(const UObject* WorldContextObject);
	static UVaRestHub* GetForEditor();
	/** Creates a new client on every call. Call on the game thread and reuse the returned handle.
	 * Each client has independent reachability. WithConnectivity can explicitly share a group. */
	FVaRestClient MakeClient(FStringView BaseUrl);
	/** Returns an invalid handle and a diagnostic on capacity or lifetime refusal. */
	FVaRestClient MakeClient(FStringView BaseUrl, FString& Error);
	/** Partition a persistent queue by service, storage profile, environment and signed-in account. */
	bool MakeQueueName(FStringView Service, FStringView Environment, FStringView Account, FString& OutName, FString& Error) const;
	bool SetStorageProfile(const FString& Profile, FString& Error);
	/** Reachability of the Hub group, shared by sockets and clients explicitly bound with WithConnectivity. */
	bool IsOnline() const;
	void ReportOnline();
	FVaRestHubConnectivityChanged OnConnectivityChanged;
	FVaRestHubDeinitializing OnDeinitializing;
	TSharedPtr<FVaRestConnectivity, ESPMode::ThreadSafe> GetConnectivity() const;
	uint64 GetScopeId() const;
	/** GT only. A socket's weak native handle needs its UObject retained until release or Hub teardown. */
	uint64 RetainInFlight(UObject* Object, TUniqueFunction<void()>&& Cancel);
	void ReleaseInFlight(uint64 Registration);
	bool InitializeOnGT(UGameInstance* GameInstance, bool bEditorFallback, FString& Error);
	void DeinitializeOnGT();
	virtual void BeginDestroy() override;

private:
	UPROPERTY(Transient)
	TMap<uint64, TObjectPtr<UObject>> InFlightObjects;
	TMap<uint64, TUniqueFunction<void()>> InFlightCancellation;
	uint64 NextInFlight = 1;
	TSharedPtr<VaRest::Http::FHubRuntime, ESPMode::ThreadSafe> Runtime;
	FDelegateHandle ConnectivityHandle;
	bool bClosing = false;
};
