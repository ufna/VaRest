// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestOfflineInternal.h"
#include "Misc/CoreDelegates.h"
#include "Modules/ModuleManager.h"
#include "VaRestClientState.h"
#include "VaRestHttpLog.h"
#include "VaRestRedactionPipe.h"
#include "VaRestPersistence.h"
#include "VaRestDiskCache.h"
#include "VaRestTrace.h"
#include "VaRestTracePoints.h"
#include "VaRestHttpSettings.h"
#include "VaRestNativeLifetimeService.h"


DEFINE_LOG_CATEGORY(LogVaRestHttp);

class FVaRestHttpModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		VaRest::Http::StartRedactionPipe();
		VaRest::Http::StartPersistence();
		NativeLifetime = VaRest::Http::FNativeLifetimeService::CreateOnGT();
		// Ordering: OnEnginePreExit fires before any module shuts down (CoreDelegates.h:261-262; GEngine->PreExit() at
		// LaunchEngineLoop.cpp:5065 precedes UnloadModulesAtShutdown at :5182). Modules then shut down last-loaded first
		// (ModuleManager.cpp:1458), so the HTTP module, loaded lazily after this one, can be gone before our ShutdownModule
		// runs: too late to cancel its requests there. In a packaged game the broadcast comes after the worlds' EndPlay(Quit),
		// GameInstance::Shutdown and CleanupWorld (GameEngine.cpp:1373, :1377, :1380, then Super::PreExit() at :1396): a
		// request that completes during that teardown still gets its callbacks. An automation run's Quit force-exits
		// (AutomationCommandline.cpp:504; on Linux a forced RequestExit is _exit, UnixPlatformMisc.cpp:350), so neither
		// this hook nor ShutdownModule runs there.
		PreExitHandle = FCoreDelegates::OnEnginePreExit.AddLambda([this]
		{
			if (NativeLifetime) NativeLifetime->BeginStoppingOnGT(); // close managed admission before any cancellation callout
			VaRest::Http::FClientState::SuppressForShutdown();
			if (NativeLifetime) NativeLifetime->DetachQueuesForPreExitOnGT();
			VaRest::Http::FClientState::CancelForShutdown();
			if (NativeLifetime) NativeLifetime->FlushQuiescentQueuesForPreExitOnGT();
            VaRest::Http::FOfflineQueue::StopAll();
			VaRest::Http::StopPersistence();
			VaRest::Http::FDiskCache::StopControls();
			if (NativeLifetime) NativeLifetime->StopOnGT();
		});
		// IN-12: a sink that attaches late learns the live clients and in-flight requests. OnBuildSnapshot and the live-client
		// registry it walks are leaked singletons (review I-4), so neither runs anything at static destruction.
		SnapshotHandle = FVaRestTrace::OnBuildSnapshot().AddStatic(&VaRest::Http::TracePoints::ContributeSnapshot);
	}

	virtual void ShutdownModule() override
	{
		if (NativeLifetime) NativeLifetime->BeginStoppingOnGT();
		// No pre-exit assumption here: suppression is safe even when the engine HTTP module is already gone.
		VaRest::Http::FClientState::SuppressForShutdown();
		if (NativeLifetime) NativeLifetime->StopOnGT();
		FVaRestTrace::OnBuildSnapshot().Remove(SnapshotHandle);
		FCoreDelegates::OnEnginePreExit.Remove(PreExitHandle);
		NativeLifetime.Reset();
		VaRest::Http::StopPersistence();
		VaRest::Http::FDiskCache::StopControls();
		VaRest::Http::StopRedactionPipe();
	}

	virtual bool SupportsDynamicReloading() override { return false; }

	TSharedPtr<VaRest::Http::FNativeLifetimeControl, ESPMode::ThreadSafe> ControlForNewClientOnGT() const
	{
		check(IsInGameThread());
		return NativeLifetime ? NativeLifetime->ControlForNewClientOnGT() : nullptr;
	}
private:
	TUniquePtr<VaRest::Http::FNativeLifetimeService> NativeLifetime;
	FDelegateHandle PreExitHandle;
	FDelegateHandle SnapshotHandle;
};

TSharedPtr<VaRest::Http::FNativeLifetimeControl, ESPMode::ThreadSafe> VaRest::Http::NativeControlForNewClientOnGT()
{
	check(IsInGameThread());
	const auto* Module = FModuleManager::GetModulePtr<FVaRestHttpModule>(TEXT("VaRestHttp"));
	return Module ? Module->ControlForNewClientOnGT() : nullptr;
}

IMPLEMENT_MODULE(FVaRestHttpModule, VaRestHttp);
