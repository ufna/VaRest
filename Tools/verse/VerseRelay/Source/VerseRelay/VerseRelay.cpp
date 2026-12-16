// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/Actor.h"
#include "Kismet/GameplayStatics.h"
#include "VaRestHub.h"
#include "RelayOperations.h"
#if WITH_VERSE_VM
#include "VerseString.h"
#include "VerseVM/VVMExecutionContext.h"
#include "VerseVM/VVMGlobalProgram.h"
#include "VerseVM/VVMNativeFunction.h"
#include "VerseVM/VVMProgram.h"
#endif

class FVerseRelayModule final : public FDefaultGameModuleImpl
{
public:
    void StartupModule() override
    {
        if (!FParse::Param(FCommandLine::Get(), TEXT("VaRestVerseWorld"))) return;
        Deadline = FPlatformTime::Seconds() + 55;
        Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateRaw(this, &FVerseRelayModule::Tick));
    }
    void ShutdownModule() override
    {
        FTSTicker::RemoveTicker(Ticker);
        Service.Reset();
    }
private:
    bool Finish(bool Ok, const TCHAR* Reason)
    {
        Service.Reset();
        UE_LOGF(LogTemp, Display, "VAREST_VERSE_WORLD %ls %ls", Ok ? TEXT("PASS") : TEXT("FAIL"), Reason);
        FPlatformMisc::RequestExit(false);
        return false;
    }
    // Hold one response across a non-seamless reload. Only the next world
    // releases the server, after the old callback owner has been destroyed.
    bool Tick(float)
    {
        if (FPlatformTime::Seconds() >= Deadline) return Finish(false, TEXT("Timeout"));
        if (!Service)
        {
            if (!GEngine) return true;
            for (const FWorldContext& Context : GEngine->GetWorldContexts())
            {
                UWorld* W = Context.World();
                if (!W || !W->IsGameWorld() || !W->HasBegunPlay() || W == World.Get()) continue;
                UGameInstance* Game = W->GetGameInstance();
                auto* Hub = Game ? UVaRestHub::Get(Game) : nullptr;
                if (!Hub) return Finish(false, TEXT("No Hub"));
                World = W;
                auto Client = Hub->MakeClient(TEXT("http://127.0.0.1:18772"));
                if (!Traveling)
                {
                    Receiver = W->SpawnActor<AActor>();
                    if (!Receiver.IsValid()) return Finish(false, TEXT("Actor spawn failed"));
                    Held = Client.Get(TEXT("/handoff")).Owner(Receiver.Get()).Deadline(15.f)
                        .OnComplete([State=State](const TVaRestResult<FVaRestJson>&) { State->Stale = true; }).Send();
                }
                else
                {
                    if (Receiver.IsValid()) return Finish(false, TEXT("Old recipient still alive"));
                    Client.Get(TEXT("/release")).Owner(Game).Deadline(8.f)
                        .OnComplete([State=State](const TVaRestResult<FVaRestJson>& Result)
                        { State->Released = Result.IsSuccess(); }).Send();
                }
                Service = MakeUnique<FRelayOperations>(MoveTemp(Client));
                Ticket = Service->GetPlayerProfile();
                Retry = Service->CheckRetry();
                const auto Aborted = Service->CheckCancel();
                if (!Ticket || !Retry || !Service->Cancel(Aborted) ||
                    Service->Poll(Aborted).State != FRelayOperations::EState::Canceled)
                    return Finish(false, TEXT("Invalid cancellation"));
                UE_LOGF(LogTemp, Display, "VAREST_WORLD_BEGIN %ls", *W->GetName());
                break;
            }
            return true;
        }
        if (!World.IsValid() || !World->HasBegunPlay()) return Finish(false, TEXT("World ended"));
        const auto Profile = Service->Poll(Ticket);
        const auto Second = Service->Poll(Retry);
        if (Profile.State == FRelayOperations::EState::Pending || Second.State == FRelayOperations::EState::Pending)
            return true;
        if (Profile.State != FRelayOperations::EState::Ready || Profile.Level != 27 ||
            Second.State != FRelayOperations::EState::Ready || Second.Status != 200 || Second.Attempts != 2)
            return Finish(false, TEXT("Wrong response"));
        if (State->Stale) return Finish(false, TEXT("Call reached destroyed recipient"));
        if (Traveling && (!State->Released || Held.IsActive())) return true;
        Service->Stop();
        if (Service->Poll(Ticket).State != FRelayOperations::EState::Unknown || Service->GetPlayerProfile() != 0)
            return Finish(false, TEXT("Stale ticket"));
        if (!Traveling)
        {
            if (!Held.IsActive() || !Receiver.IsValid() || !Receiver->Destroy())
                return Finish(false, TEXT("No outstanding request during travel"));
            Service.Reset();
            Traveling = true;
            UGameplayStatics::OpenLevel(World.Get(), FName(TEXT("/Engine/Maps/Entry")));
            return true;
        }
        UE_LOGF(LogTemp, Display, "VAREST_WORLD_TRAVEL PASS");
        UE_LOGF(LogTemp, Display, "VAREST_WORLD_HTTP PASS");
#if WITH_VERSE_VM
        const auto Package = UTF8TEXTVIEW("VaRestVerseLab/VaRestVerseLab");
        if (!AutoRTFM::Open([&] { return Verse::GlobalProgram.Get() && Verse::GlobalProgram->LookupPackage(Package); }))
            return Finish(false, TEXT("Verse package unavailable"));
        auto Exec = verse::FExecutionContext::GetActiveContext();
        TVerseFunction<bool(int64,int64,int64,const verse::string&,int64)> Accept(
            Exec, Package, UTF8TEXTVIEW("/ufna.dev/VaRestLab"),
            UTF8TEXTVIEW("(/ufna.dev/VaRestLab:)Accept(:int,:int,:int,:[]char,:int)"));
        if (!Accept.IsValid()) return Finish(false, TEXT("Verse function unavailable"));
        const auto Name = FStringToVerseString(Profile.DisplayName);
        auto Check = [&](int64 Level) {
            return Accept(Exec, int64(Profile.State), int64(Profile.Status), int64(Profile.Attempts), Name, Level);
        };
        return Finish(Check(Profile.Level).Get(false) && !Check(0).Get(true), TEXT("Accept"));
#else
        return Finish(false, TEXT("Verse VM disabled"));
#endif
    }
    struct FDelivery { bool Stale = false, Released = false; };
    TSharedRef<FDelivery> State = MakeShared<FDelivery>();
    FVaRestRequestHandle Held;
    TWeakObjectPtr<AActor> Receiver;
    bool Traveling = false;
    FTSTicker::FDelegateHandle Ticker;
    TWeakObjectPtr<UWorld> World;
    TUniquePtr<FRelayOperations> Service;
    int64 Ticket = 0, Retry = 0;
    double Deadline = 0;
};
IMPLEMENT_PRIMARY_GAME_MODULE(FVerseRelayModule, VerseRelay, "VerseRelay");
