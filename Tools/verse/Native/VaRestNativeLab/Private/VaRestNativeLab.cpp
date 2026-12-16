// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestNativeSession.h"
#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Async/TaskGraphInterfaces.h"
#include "VaRestConnectivity.h"
#include "VerseVM/VVMExecutionContext.h"
#include "Modules/ModuleManager.h"
#include "RelayOperations.h"
#include "VerseString.h"
#include "VaRestNativeLab.Relay.gen.h"
#include "VaRestNativeLab.Relay.gen.ipp"

IMPLEMENT_MODULE(FDefaultModuleImpl, VaRestNativeLab)

namespace
{
    using EState = FRelayOperations::EState;
    enum class EOperation : uint8 { Profile, Retry, Slow };
    struct FSlot
    {
        EOperation Operation{};
        bool CancelRequested = false;
        int64 ServiceTicket = 0;
        FRelayOperations::FResult Reply;
    };

    // The VM only writes command fields under AutoRTFM. Tick runs outside the
    // transaction after Yield. An aborted branch must leave no work to dispatch.
    struct FSession
    {
        explicit FSession(FVaRestClient Client) : Service(MoveTemp(Client)) {}
        FRelayOperations Service;
        double LastTick = FPlatformTime::Seconds();
        int64 Count = 0;
        FSlot Slots[8];
    };
    FSession* Active = nullptr;

    FSlot* FindSlot(int64 Ticket)
    {
        return Active && Ticket > 0 && Ticket <= Active->Count ? &Active->Slots[Ticket - 1] : nullptr;
    }

    int64 Enqueue(EOperation Operation)
    {
        if (!Active || Active->Count >= UE_ARRAY_COUNT(Active->Slots)) return 0;
        Active->Slots[Active->Count].Operation = Operation;
        return ++Active->Count;
    }
}

namespace verse::Relay
{
    int64 BeginProfile() { return Enqueue(EOperation::Profile); }
    int64 RetryProbe() { return Enqueue(EOperation::Retry); }
    int64 SlowProbe() { return Enqueue(EOperation::Slow); }

    bool CancelRequest(int64 Ticket)
    {
        FSlot* Slot = FindSlot(Ticket);
        if (!Slot || Slot->CancelRequested || Slot->Reply.State != EState::Pending) return false;
        Slot->CancelRequested = true;
        return true;
    }

    int64 StateCode(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        if (!Slot) return int64(EState::Unknown);
        return int64(Slot->CancelRequested ? EState::Canceled : Slot->Reply.State);
    }
    int64 HttpStatus(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        return Slot ? Slot->Reply.Status : 0;
    }
    int64 AttemptCount(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        return Slot ? Slot->Reply.Attempts : 0;
    }
    int64 ProfileLevel(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        return Slot ? Slot->Reply.Level : 0;
    }
    bool ProfileOnline(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        return Slot && Slot->Reply.bOnline;
    }
    string ProfileName(int64 Ticket)
    {
        const FSlot* Slot = FindSlot(Ticket);
        return FStringToVerseString(Slot ? Slot->Reply.DisplayName : FString());
    }
}

AUTORTFM_DISABLE bool VaRestNativeSession::Start()
{
    check(IsInGameThread() && !Active);
    FModuleManager::Get().LoadModuleChecked<IModuleInterface>(TEXT("VaRestJson"));
    FModuleManager::Get().LoadModuleChecked<IModuleInterface>(TEXT("VaRestHttp"));
    auto Client = FVaRestClient::Make(TEXT("http://127.0.0.1:18772"));
    if (!Client.IsValid()) return false;
    Client.WithConnectivity(FVaRestConnectivity::Make(FVaRestRealClock::Get()));
    Active = new FSession(MoveTemp(Client));
    return true;
}

AUTORTFM_DISABLE void VaRestNativeSession::Tick()
{
    check(IsInGameThread() && Active);
    FSession& Session = *Active;
    for (int64 Index = 0; Index < Session.Count; ++Index)
    {
        FSlot& Slot = Session.Slots[Index];
        if (Slot.Reply.State != EState::Pending) continue;
        if (Slot.CancelRequested)
        {
            if (Slot.ServiceTicket)
            {
                const bool Canceled = Session.Service.Cancel(Slot.ServiceTicket);
                Slot.Reply = Session.Service.Poll(Slot.ServiceTicket);
                if (Canceled && Slot.Reply.State == EState::Canceled)
                    fprintf(stderr, "VAREST_NATIVE_CANCEL PASS\n");
            }
            else
            {
                Slot.Reply.State = EState::Canceled;
            }
            Slot.CancelRequested = false;
            continue;
        }
        if (!Slot.ServiceTicket)
        {
            switch (Slot.Operation)
            {
            case EOperation::Profile: Slot.ServiceTicket = Session.Service.GetPlayerProfile(); break;
            case EOperation::Retry: Slot.ServiceTicket = Session.Service.CheckRetry(); break;
            case EOperation::Slow: Slot.ServiceTicket = Session.Service.CheckCancel(); break;
            }
        }
        Slot.Reply = Session.Service.Poll(Slot.ServiceTicket);
    }
    FPlatformProcess::Sleep(0.001f);
    const double Now = FPlatformTime::Seconds();
    FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
    FTSTicker::GetCoreTicker().Tick(float(Now - Session.LastTick));
    Session.LastTick = Now;
}

AUTORTFM_DISABLE void VaRestNativeSession::Stop()
{
    check(IsInGameThread() && Active);
    Active->Service.Stop();
    delete Active;
    Active = nullptr;
}
