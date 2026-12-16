// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "VaRestHttpTypes.h"
#include <atomic>
#include "VaRestOffline.generated.h"

USTRUCT()
struct VARESTHTTP_API FVaRestOfflinePolicy
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, Category="VaRest|Offline")
    int32 MaxQueued = 256;
    UPROPERTY(EditAnywhere, Category="VaRest|Offline")
    double MaxAgeSeconds = 86400.0;
    UPROPERTY(EditAnywhere, Category="VaRest|Offline")
    int64 MaxItemBytes = 32 * 1024 * 1024;
    UPROPERTY(EditAnywhere, Category="VaRest|Offline")
    int64 MaxBodyBytes = 64 * 1024 * 1024;
};

enum class EVaRestQueuePause : uint8
{
    NoActiveQueue, Pending, Flushed, Failed, NotAdmitted, ShutdownDiscarded
};

/** Observation only. Poll across ticks. Retaining this handle never keeps the queue or game alive. */
class FVaRestQueuePause
{
public:
    EVaRestQueuePause GetResult() const
    {
        return State ? State->load(std::memory_order_acquire) : EVaRestQueuePause::NoActiveQueue;
    }
private:
    friend class FVaRestClient;
    TSharedPtr<std::atomic<EVaRestQueuePause>, ESPMode::ThreadSafe> State;
};

/** Outcome of a replay, identified by the durable admission ID. */
struct VARESTHTTP_API FVaRestQueuedResult
{
    FString QueueId;
    FName Tag;
    bool bSuccess = false;
    FVaRestResponse Response;
    FVaRestError Error;
    /** Identity mismatch paused this write. Restore the matching session before replay. */
    bool bRetained = false;
};
using FVaRestQueuedResultEvent = TMulticastDelegate<void(const FVaRestQueuedResult&)>;
