// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "VaRestSocket.h"
#include "VaRestSocketHub.generated.h"

class UVaRestHub;
/** Socket facade owned by a real GI subsystem, or explicitly by the engine's editor fallback subsystem.
 * Like UVaRestHub, one facade type serves both scopes; it never fabricates a GameInstance. */
UCLASS()
class VARESTWEBSOCKET_API UVaRestSocketHub : public UObject
{
	GENERATED_BODY()
public:
	/** No implicit engine fallback: a missing game instance returns null. */
	static UVaRestSocketHub* Get(const UObject* WorldContextObject);
	static UVaRestSocketHub* GetForEditor();
	FVaRestSocket Make(FStringView Url);
	FVaRestSocket Make(FName Name, FStringView Url);
	FVaRestSocket Find(FName Name) const;
	/** Native sibling-protocol factory. Initialization runs once on GT before the identity is published. */
	FVaRestSocket MakeForProtocol(FName Name, FStringView Url, FName Protocol, TFunctionRef<void(FVaRestSocket&)> Initialize);
	FVaRestSocket FindForProtocol(FName Name, FName Protocol) const;
	void Release(FName Name);
	TArray<FVaRestSocket> GetSockets() const;
	void CloseAll();
	bool InitializeOnGT(UVaRestHub* CoreHub);
#if WITH_DEV_AUTOMATION_TESTS
	/** Configure an owned test Hub before its first identity; both protocol factories use the same injected dependencies. */
	bool ConfigureTestingOnGT(TSharedPtr<IVaRestSocketTransport, ESPMode::ThreadSafe> Transport,
		TSharedPtr<IVaRestClock, ESPMode::ThreadSafe> Clock, int32 Seed = 1);
#endif
	void ShutdownOnGT();
	UVaRestHub* GetCoreHubOnGT() const;
	virtual void BeginDestroy() override;

private:
	void OnCoreDeinitializing();
	TWeakObjectPtr<UVaRestHub> CoreHub;
	TMap<FName, FVaRestSocket> Named;
	TSet<FName> CreatingNamed;
	TArray<FVaRestSocketWeak> All;
	bool bClosing = false;
#if WITH_DEV_AUTOMATION_TESTS
	TSharedPtr<IVaRestSocketTransport, ESPMode::ThreadSafe> TestTransport;
	TSharedPtr<IVaRestClock, ESPMode::ThreadSafe> TestClock;
	int32 TestSeed = 0;
#endif
};
