// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestHub.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UnrealEngine.h"
#include "VaRestClientState.h"
#include "VaRestEngineSubsystem.h"
#include "VaRestGameInstanceSubsystem.h"
#include "VaRestHttpLog.h"
#include "VaRestHttpSettings.h"
#include "VaRestHubRuntime.h"

namespace VaRest::Http::HubPrivate
{
FString Field(const FString& Text)
{
	const FTCHARToUTF8 Utf8(*Text);
	return FString::Printf(TEXT("%d:"), Utf8.Length()) + Text;
}
} // namespace VaRest::Http::HubPrivate
bool UVaRestHub::InitializeOnGT(UGameInstance* GameInstance, bool bEditorFallback, FString& Error)
{
	using namespace VaRest::Http;
	check(IsInGameThread());
	if (Runtime || bClosing)
	{
		Error = TEXT("HubAlreadyInitialized");
		return false;
	}
	FVaRestTraceScope Info;
	Info.GameInstance = GameInstance;
	Info.bEditorScope = bEditorFallback && GIsEditor;
	FString Profile = GetDefault<UVaRestHttpSettings>()->StorageProfile;
	if (bEditorFallback)
	{
		Info.Label = GIsEditor ? TEXT("Editor") : TEXT("Engine");
		Profile = (GIsEditor ? FString(TEXT("M5Editor")) : FString(TEXT("M5Engine"))) + HubPrivate::Field(Profile);
	}
	else
	{
		if (!GameInstance)
		{
			Error = TEXT("GameInstanceRequired");
			return false;
		}
		const auto* World = GameInstance->GetWorld();
		Info.Label = World ? GetDebugStringForWorld(World) : GameInstance->GetName();
#if WITH_EDITOR
		if (World && World->WorldType == EWorldType::PIE)
		{
			Info.PIEInstance = World->GetPackage()->GetPIEInstanceID();
			Profile = TEXT("M5PIE") + HubPrivate::Field(Profile) + HubPrivate::Field(FGuid::NewGuid().ToString(EGuidFormats::Digits)) +
					  HubPrivate::Field(FString::FromInt(Info.PIEInstance));
		}
#endif
	}
	const TStrongObjectPtr<UVaRestHub> Self(this);
	auto Created = FHubRuntime::CreateOnGT(MoveTemp(Info), MoveTemp(Profile), Error);
	if (!Created)
		return false;
	if (bClosing)
	{
		Created->RetireOnGT();
		Error = TEXT("LifecycleClosed");
		return false;
	}
	Runtime = MoveTemp(Created); // a Scope Opened sink cannot resurrect a facade it deinitialized reentrantly
	const TWeakObjectPtr<UVaRestHub> Weak(this);
	ConnectivityHandle = Runtime->ConnectivityOnGT()->OnChanged().AddWeakLambda(this, [Weak](bool bOnline) {
		if (auto* Target = Weak.Get(); Target && !Target->bClosing)
		{
			const TStrongObjectPtr<UVaRestHub> Kept(Target);
			Target->OnConnectivityChanged.Broadcast(bOnline);
		}
	});
	return true;
}
UVaRestHub* UVaRestHub::Get(const UObject* WorldContextObject)
{
	if (GEngine)
	{
		if (auto* World = GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull))
			if (auto* Instance = World->GetGameInstance())
			{
				const auto* Host = Instance->GetSubsystem<UVaRestGameInstanceSubsystem>();
				return Host ? Host->GetHub() : nullptr;
			}
	}
	return GetForEditor();
}
UVaRestHub* UVaRestHub::GetForEditor()
{
	const auto* Host = GEngine ? GEngine->GetEngineSubsystem<UVaRestEngineSubsystem>() : nullptr;
	return Host ? Host->GetHub() : nullptr;
}
FVaRestClient UVaRestHub::MakeClient(FStringView BaseUrl)
{
	FString Error;
	auto Client = MakeClient(BaseUrl, Error);
	if (!Client.IsValid())
		UE_LOG(LogVaRestHttp, Warning, TEXT("VaRest client refused: %s"), *Error);
	return Client;
}
FVaRestClient UVaRestHub::MakeClient(FStringView BaseUrl, FString& Error)
{
	check(IsInGameThread());
	const auto Owner = Runtime;
	if (bClosing || !Owner)
	{
		Error = TEXT("LifecycleClosed");
		return {};
	}
	const TStrongObjectPtr<UVaRestHub> Self(this);
	auto Config = VaRest::Http::FClientAccess::InitialConfig(BaseUrl);
	const auto* Settings = GetDefault<UVaRestHttpSettings>();
	Config.Naming = Settings->Naming;
	if (!VaRest::Http::FClientAccess::ConfigureStorageRoots(Config, Settings->CacheRoot, Settings->QueueRoot))
	{
		// Keep StorageConfigError for operations that actually require persistence.
		UE_LOG(LogVaRestHttp, Warning, TEXT("Invalid VaRest storage roots. Disk cache and offline queue are unavailable."));
	}
	return Owner->CreateClientOnGT(MoveTemp(Config), Error);
}

bool UVaRestHub::MakeQueueName(FStringView Service, FStringView Environment, FStringView Account,
	FString& OutName, FString& Error) const
{
	check(IsInGameThread());
	OutName.Reset();
	if (bClosing || !Runtime)
	{
		Error = TEXT("LifecycleClosed");
		return false;
	}
	if (Account.IsEmpty())
	{
		Error = TEXT("QueueAccountRequired");
		return false;
	}
	return VaRest::Http::FHubRuntime::QueueName(Service, Runtime->StorageProfileOnGT(), Environment, Account, OutName, Error);
}

bool UVaRestHub::SetStorageProfile(const FString& Profile, FString& Error)
{
	const auto Owner = Runtime;
	if (!Owner || bClosing)
	{
		Error = TEXT("LifecycleClosed");
		return false;
	}
	return Owner->SetStorageProfileOnGT(Profile, Error);
}
uint64 UVaRestHub::GetScopeId() const
{
	return Runtime ? Runtime->ScopeId() : 0;
}
TSharedPtr<FVaRestConnectivity, ESPMode::ThreadSafe> UVaRestHub::GetConnectivity() const
{
	if (!Runtime)
		return nullptr;
	return Runtime->ConnectivityOnGT();
}
bool UVaRestHub::IsOnline() const
{
	const auto Value = GetConnectivity();
	return !bClosing && Value && Value->IsOnline();
}
void UVaRestHub::ReportOnline()
{
	const auto Value = GetConnectivity();
	if (!bClosing && Value)
		Value->ReportOnline();
}
uint64 UVaRestHub::RetainInFlight(UObject* Object, TUniqueFunction<void()>&& Cancel)
{
	check(IsInGameThread());
	if (bClosing || !Runtime || !IsValid(Object) || InFlightObjects.Num() >= 1024 || NextInFlight == 0 || !Cancel)
		return 0;
	const uint64 Registration = NextInFlight++;
	InFlightObjects.Add(Registration, Object);
	InFlightCancellation.Add(Registration, MoveTemp(Cancel));
	return Registration;
}
void UVaRestHub::ReleaseInFlight(uint64 Registration)
{
	check(IsInGameThread());
	if (Registration == 0)
		return;
	TUniqueFunction<void()> Dropped;
	if (auto* Cancel = InFlightCancellation.Find(Registration))
		Dropped = MoveTemp(*Cancel);
	InFlightCancellation.Remove(Registration);
	InFlightObjects.Remove(Registration); // disable the entry before callback-capture destruction
}
void UVaRestHub::DeinitializeOnGT()
{
	check(IsInGameThread());
	if (bClosing)
		return;
	TStrongObjectPtr<UVaRestHub> Self;
	if (!HasAnyFlags(RF_BeginDestroyed))
		Self.Reset(this);
	bClosing = true;
	const auto Owner = Runtime;
	if (Owner)
		Owner->CloseAdmissionOnGT();
	if (Self)
		OnDeinitializing.Broadcast(); // gates already closed; no user dispatch from an already-unreachable GC backstop
	auto Cancelling = MoveTemp(InFlightCancellation);
	for (auto& Entry : Cancelling)
	{
		UObject* Object = InFlightObjects.FindRef(Entry.Key);
		TStrongObjectPtr<UObject> Kept;
		if (IsValid(Object))
			Kept.Reset(Object);
		InFlightObjects.Remove(Entry.Key);
		if (Entry.Value)
			Entry.Value();
	}
	InFlightObjects.Reset();
	if (Owner)
		Owner->ConnectivityOnGT()->OnChanged().Remove(ConnectivityHandle);
	if (Owner)
		Owner->RetireOnGT();
	Runtime.Reset();
}
void UVaRestHub::BeginDestroy()
{
	DeinitializeOnGT();
	Super::BeginDestroy();
}
