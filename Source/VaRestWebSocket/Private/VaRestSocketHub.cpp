// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestSocketHub.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"
#include "VaRestEngineSubsystem.h"
#include "VaRestGameInstanceSubsystem.h"
#include "VaRestHub.h"
#include "VaRestSocketState.h"
#include "VaRestSocketSubsystems.h"
#include "VaRestWebSocketLog.h"

UVaRestSocketHub* UVaRestSocketHub::Get(const UObject* WorldContextObject)
{
	check(IsInGameThread());
	const auto* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	const auto* Instance = World ? World->GetGameInstance() : nullptr;
	const auto* Host = Instance ? Instance->GetSubsystem<UVaRestSocketGameInstanceSubsystem>() : nullptr;
	return Host ? Host->GetHub() : nullptr;
}
UVaRestSocketHub* UVaRestSocketHub::GetForEditor()
{
	check(IsInGameThread());
	const auto* Host = GEngine ? GEngine->GetEngineSubsystem<UVaRestSocketEngineSubsystem>() : nullptr;
	return Host ? Host->GetHub() : nullptr;
}
bool UVaRestSocketHub::InitializeOnGT(UVaRestHub* InCoreHub)
{
	check(IsInGameThread());
	if (bClosing || CoreHub.IsValid() || !IsValid(InCoreHub) || !InCoreHub->GetScopeId())
		return false;
	CoreHub = InCoreHub;
	InCoreHub->OnDeinitializing.AddUObject(this, &UVaRestSocketHub::OnCoreDeinitializing);
	return true;
}
UVaRestHub* UVaRestSocketHub::GetCoreHubOnGT() const
{
	check(IsInGameThread());
	return bClosing ? nullptr : CoreHub.Get();
}
#if WITH_DEV_AUTOMATION_TESTS
bool UVaRestSocketHub::ConfigureTestingOnGT(TSharedPtr<IVaRestSocketTransport, ESPMode::ThreadSafe> Transport,
	TSharedPtr<IVaRestClock, ESPMode::ThreadSafe> Clock, int32 Seed)
{
	check(IsInGameThread());
	if (bClosing || !CoreHub.IsValid() || !All.IsEmpty() || !Transport || !Clock)
		return false;
	TestTransport = MoveTemp(Transport);
	TestClock = MoveTemp(Clock);
	TestSeed = Seed;
	return true;
}
#endif
FVaRestSocket UVaRestSocketHub::Make(FStringView Url)
{
	return Make(NAME_None, Url);
}
FVaRestSocket UVaRestSocketHub::Make(FName Name, FStringView Url)
{
	return MakeForProtocol(Name, Url, TEXT("WebSocket"), [](FVaRestSocket&) {});
}
FVaRestSocket UVaRestSocketHub::MakeForProtocol(FName Name, FStringView Url, FName Protocol, TFunctionRef<void(FVaRestSocket&)> Initialize)
{
	check(IsInGameThread());
	if (bClosing || Protocol.IsNone() || (!Name.IsNone() && CreatingNamed.Contains(Name)))
		return {};
	if (!Name.IsNone())
	{
		if (const auto* Existing = Named.Find(Name); Existing && Existing->IsValid())
		{
			if (Existing->GetProtocolTag() == Protocol)
			{
				if (Existing->HasUrl(Url)) return *Existing;
				UE_LOG(LogVaRestSocket, Warning, TEXT("Name already has another URL. Release the named connection before replacing it."));
				return {};
			}
			UE_LOG(LogVaRestSocket, Error, TEXT("Config: use the owning protocol accessor for this named socket"));
			return {};
		}
		Named.Remove(Name);
	}
	const TStrongObjectPtr<UVaRestSocketHub> Pin(this);
	if (!Name.IsNone())
		CreatingNamed.Add(Name);
	ON_SCOPE_EXIT
	{
		if (!Name.IsNone())
			CreatingNamed.Remove(Name);
	};
	auto Socket = VaRest::WebSocket::FSocketAccess::CreateOnGT(CoreHub.Get(), Name, FString(Url)
#if WITH_DEV_AUTOMATION_TESTS
																						,
		TestTransport, TestClock, TestSeed
#endif
	);
	if (!Socket.IsValid() || bClosing)
		return {};
	Initialize(Socket);
	if (!Socket.IsValid() || bClosing || Socket.GetProtocolTag() != Protocol)
	{
		if (Socket.IsValid())
			VaRest::WebSocket::FSocketAccess::DisposeOnGT(Socket, TEXTVIEW("protocol initialization failed"));
		return {};
	}
	All.RemoveAll([](const auto& Weak) { return !Weak.Pin().IsValid(); });
	All.Add(Socket.AsWeak());
	if (!Name.IsNone())
		Named.Add(Name, Socket);
	return Socket;
}
FVaRestSocket UVaRestSocketHub::Find(FName Name) const
{
	return FindForProtocol(Name, TEXT("WebSocket"));
}
FVaRestSocket UVaRestSocketHub::FindForProtocol(FName Name, FName Protocol) const
{
	check(IsInGameThread());
	if (bClosing || Name.IsNone())
		return {};
	const auto* Existing = Named.Find(Name);
	if (!Existing || !Existing->IsValid())
		return {};
	if (Existing->GetProtocolTag() != Protocol)
	{
		UE_LOG(LogVaRestSocket, Error, TEXT("Config: use the owning protocol accessor for this named socket"));
		return {};
	}
	return *Existing;
}
void UVaRestSocketHub::Release(FName Name)
{
	check(IsInGameThread());
	FVaRestSocket Socket;
	if (!Named.RemoveAndCopyValue(Name, Socket))
		return;
	VaRest::WebSocket::FSocketAccess::DisposeOnGT(Socket, TEXTVIEW("released"));
}
TArray<FVaRestSocket> UVaRestSocketHub::GetSockets() const
{
	check(IsInGameThread());
	TArray<FVaRestSocket> Out;
	if (!bClosing)
		for (const auto& Weak : All)
		{
			auto Socket = Weak.Pin();
			if (Socket.IsValid())
				Out.Add(MoveTemp(Socket));
		}
	return Out;
}
void UVaRestSocketHub::CloseAll()
{
	check(IsInGameThread());
	const TStrongObjectPtr<UVaRestSocketHub> Pin(this);
	const auto Sockets = GetSockets();
	for (const auto& Socket : Sockets)
	{
		auto Copy = Socket;
		Copy.Close();
	}
}
void UVaRestSocketHub::OnCoreDeinitializing()
{
	ShutdownOnGT();
}
void UVaRestSocketHub::ShutdownOnGT()
{
	check(IsInGameThread());
	if (bClosing)
		return;
	const auto Sockets = GetSockets();
	bClosing = true;
	if (auto* Core = CoreHub.Get())
	{
		Core->OnDeinitializing.RemoveAll(this);
	}
	for (const auto& Socket : Sockets)
		VaRest::WebSocket::FSocketAccess::DisposeOnGT(Socket, TEXTVIEW("shutdown"));
	Named.Reset();
	All.Reset();
	CoreHub.Reset();
#if WITH_DEV_AUTOMATION_TESTS
	TestTransport.Reset();
	TestClock.Reset();
#endif
}
void UVaRestSocketHub::BeginDestroy()
{
	ShutdownOnGT();
	Super::BeginDestroy();
}

void UVaRestSocketGameInstanceSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const auto* CoreHost = Collection.InitializeDependency<UVaRestGameInstanceSubsystem>();
	Hub = NewObject<UVaRestSocketHub>(this);
	if (!Hub->InitializeOnGT(CoreHost ? CoreHost->GetHub() : nullptr))
		Hub = nullptr;
}
void UVaRestSocketGameInstanceSubsystem::Deinitialize()
{
	if (Hub)
		Hub->ShutdownOnGT();
	Hub = nullptr;
	Super::Deinitialize();
}
void UVaRestSocketEngineSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const auto* CoreHost = Collection.InitializeDependency<UVaRestEngineSubsystem>();
	Hub = NewObject<UVaRestSocketHub>(this);
	if (!Hub->InitializeOnGT(CoreHost ? CoreHost->GetHub() : nullptr))
		Hub = nullptr;
}
void UVaRestSocketEngineSubsystem::Deinitialize()
{
	if (Hub)
		Hub->ShutdownOnGT();
	Hub = nullptr;
	Super::Deinitialize();
}
