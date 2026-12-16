// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#pragma once
#include "CoreMinimal.h"
#include "VaRestCachePolicy.h"
#include "VaRestStage.h"
namespace VaRest::Http
{
// Only live lookups and resident representations hold a revision. The
// registry holds weak references, including for no-store and removed keys.
// Mutations and reads of the flag are confined to the game thread.
using FCacheRevision = TSharedPtr<bool, ESPMode::ThreadSafe>;
class FCacheRevisions
{
public:
    FCacheRevision Watch(const FString& Key)
    {
        check(IsInGameThread());
        if (auto* Existing = Keys.Find(Key))
            if (auto Current = Existing->Pin()) return Current;
        if (Keys.Num() >= NextSweep)
        {
            for (auto It = Keys.CreateIterator(); It; ++It)
                if (!It.Value().IsValid()) It.RemoveCurrent();
            NextSweep = Keys.Num() + 256;
        }
        auto Version = MakeShared<bool, ESPMode::ThreadSafe>(true);
        Keys.Add(Key, Version);
        return Version;
    }
    void Invalidate(const FString& Key)
    {
        check(IsInGameThread());
        if (auto* Existing = Keys.Find(Key))
            if (auto Current = Existing->Pin()) *Current = false;
        Keys.Remove(Key);
    }
    void Clear()
    {
        for (auto& Pair : Keys)
            if (auto Current = Pair.Value.Pin()) *Current = false;
        Keys.Reset();
        NextSweep = 256;
    }
private:
    TMap<FString, TWeakPtr<bool, ESPMode::ThreadSafe>> Keys;
    int32 NextSweep = 256;
};

struct FCacheEntry
{
    FGuid Generation=FGuid::NewGuid();
    FCacheRevision DiskRevision; // transient, shared between clients of the same store
    FString Key; // 64 lowercase hexadecimal bytes, never request material
    FVaRestHeaders Headers;
    FString ContentType;
    TArray<uint8> Body;
    FCacheMetadata Metadata;
    uint64 LastUse = 0;
    int64 Charge() const;
    FVaRestAttemptOutcome Answer() const;
};
class FMemoryCache
{
public:
    TSharedPtr<const FCacheEntry, ESPMode::ThreadSafe> Find(const FString& Key);
    void Put(FCacheEntry Entry, int64 Capacity);
    void Remove(const FString& Key);
    FCacheRevisions Revisions;
    void Clear();
    int64 Bytes() const { return UsedBytes; }
    int32 Num() const { return Entries.Num(); }
private:
    TMap<FString,TSharedRef<FCacheEntry,ESPMode::ThreadSafe>> Entries;
    int64 UsedBytes = 0;
    uint64 Sequence = 0;
};
}
