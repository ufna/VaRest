// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#if WITH_DEV_AUTOMATION_TESTS
#include "VaRestHttpTesting.h"
#include "VaRestCache.h"
#include "VaRestAuth.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "HAL/LowLevelMemTracker.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "UObject/Package.h"
#include "VaRestHttpSettings.h"
#include "VaRestClientState.h"
#include "VaRestDiskCache.h"
#include "VaRestIdentity.h"
#include "VaRestPersistence.h"
#include "VaRestJson.h"
#include <limits>


namespace
{
    // Opt-in observations of existing test-owned work; this never changes executor limits or admission.
    struct FVaRestM7CacheMeasure
    {
        struct FMark { double At=0;uint64 Launched=0,Delivered=0;int64 Pending=0; };
        bool Enabled=false;FString Directory,Path;FVaRestJson Data,Rows;
        explicit FVaRestM7CacheMeasure(const TCHAR* Selector,const TCHAR* Leaf)
        {
            Enabled=FParse::Value(FCommandLine::Get(),TEXT("VaRestM7DiskReportDir="),Directory);
            if (!Enabled) return;
            Path=FPaths::Combine(Directory,Leaf);Data=FVaRestJson::Object();Rows=FVaRestJson::Array();
            Data.Set(TEXT("schema"),TEXT("VaRest.M7.DiskAdmissionMeasurement.1"));Data.Set(TEXT("selector"),Selector);
            Data.Set(TEXT("default_disk_policy_bytes"),64LL*1024*1024);Data.Set(TEXT("default_read_logical_reservation_bytes"),112LL*1024*1024);
            Data.Set(TEXT("executor_logical_limit_bytes"),128LL*1024*1024);Data.Set(TEXT("runtime_LLM_enabled"),bool(LLM_IS_ENABLED()));
            Data.Set(TEXT("notes"),TEXT("Existing test workloads; no timing threshold. GT submission and time through owned completion/drain are separate; asynchronous time includes IO, queue and GT pumping, not pure disk service. Fixture preparation is outside measured submissions. Existing Find observation-helper setup is included where that helper is the named submitted operation. Logical charges are not RSS. A successful physical12MiB read is unmeasured. Scripted HTTP counts, where present, use fake transport; no physical network claim. Report write is outside measured cache work."));
        }
        bool Valid() const { return !Enabled || (!FPaths::IsRelative(Directory) && IFileManager::Get().DirectoryExists(*Directory) && !IFileManager::Get().FileExists(*Path)); }
        FMark Mark(bool bBefore=false) const
        {
            if (!Enabled) return {};
            FMark Result;if (!bBefore) Result.At=FPlatformTime::Seconds();
            Result.Launched=VaRest::Http::PersistenceCounters().Launched.load();Result.Delivered=VaRest::Http::PersistenceCounters().Delivered.load();Result.Pending=VaRest::Http::Testing::PersistencePendingBytesForTest();
            if (bBefore) Result.At=FPlatformTime::Seconds();return Result;
        }
        void Record(const TCHAR* Name,const FMark& Before,const FMark& Submitted,const FMark& Completed,bool bCompletion=true)
        {
            if (!Enabled) return;
            FVaRestJson Row=FVaRestJson::Object();Row.Set(TEXT("stage"),Name);Row.Set(TEXT("GT_submission_ms"),(Submitted.At-Before.At)*1000.0);
            Row.Set(TEXT("executor_launches_during_submission"),Submitted.Launched-Before.Launched);Row.Set(TEXT("pending_logical_bytes_after_submission"),Submitted.Pending);
            Row.Set(TEXT("owned_completion_observed"),bCompletion);
            if (bCompletion)
            {
                Row.Set(TEXT("submission_to_owned_completion_or_drain_ms"),(Completed.At-Before.At)*1000.0);
                Row.Set(TEXT("after_submission_to_owned_completion_or_drain_ms"),(Completed.At-Submitted.At)*1000.0);
                Row.Set(TEXT("executor_launches_through_completion"),Completed.Launched-Before.Launched);Row.Set(TEXT("executor_deliveries_through_completion"),Completed.Delivered-Before.Delivered);
                Row.Set(TEXT("pending_logical_bytes_after_completion"),Completed.Pending);
            }
            Rows.Add(Row);
        }
        bool Finish()
        {
            if (!Enabled) return true;
            Data.Set(TEXT("stages"),Rows);
            return FFileHelper::SaveStringToFile(Data.ToString(),*Path,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,&IFileManager::Get(),FILEWRITE_NoReplaceExisting);
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheRefreshAndAccountsTest,"VaRest.Http.Cache.RefreshAndAccounts",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheRefreshAndAccountsTest::RunTest(const FString& Parameters)
{
using namespace VaRest::Http;
using namespace VaRest::Http::Testing;
FTestRig Rig;
auto Policy = FVaRestCachePolicy::Memory();
Policy.DefaultTtlSeconds = 60;
Rig.Client.WithCache(Policy).WithAuth(FVaRestAuth::Bearer());
Rig.Client.SetBearerToken(TEXT("A-token-1234"));
Rig.Fake->Enqueue(FVaRestFakeResponse::Text(200, TEXT("A-body")));
auto First = MakeOutcome<FString>();
Observe(Rig.Client.Get<FString>(TEXT("/me")), First).Send();
if (!TestTrue(TEXT("first"), Rig.Wait(First))) return false;
Rig.Client.SetBearerToken(TEXT("A-token-rotated"), true);
auto Second = MakeOutcome<FString>();
Observe(Rig.Client.Get<FString>(TEXT("/me")), Second).Send();
if (!TestTrue(TEXT("second"), Rig.Wait(Second))) return false;
TestEqual(TEXT("refresh remains cache hit"), Rig.Fake->NumCalls(), 1);
TestTrue(TEXT("response provenance"), Second->Response.bFromCache);
if (!TestTrue(TEXT("value present"), Second->Value.IsSet())) return false;
TestEqual(TEXT("bytes decoded each time"), Second->Value.GetValue(), FString(TEXT("A-body")));
Rig.Client.SetBearerToken(TEXT("B-token-1234"));
Rig.Fake->Enqueue(FVaRestFakeResponse::Text(200, TEXT("B-body")));
auto Third = MakeOutcome<FString>();
Observe(Rig.Client.Get<FString>(TEXT("/me")), Third).Send();
if (!TestTrue(TEXT("third"), Rig.Wait(Third))) return false;
TestEqual(TEXT("other account sent"), Rig.Fake->NumCalls(), 2);
TestFalse(TEXT("other account not cached A"), Third->Response.bFromCache);
TestTrue(TEXT("drains"), Rig.Drain());
return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheHead304Test,"VaRest.Http.Cache.Head304",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheHead304Test::RunTest(const FString& Parameters)
{
using namespace VaRest::Http::Testing;
FTestRig Rig;
Rig.Client.WithCache(FVaRestCachePolicy::Memory());
FVaRestFakeResponse First=FVaRestFakeResponse::Text(200,TEXT(""));
First.Headers.Set(TEXT("Cache-Control"),TEXT("max-age=0"));
First.Headers.Set(TEXT("ETag"),TEXT("\"head-v1\""));
First.Headers.Set(TEXT("Content-Length"),TEXT("7123"));
Rig.Fake->Enqueue(MoveTemp(First));
auto A=MakeOutcome<void>(); Observe(Rig.Client.Head<void>(TEXT("/head")),A).Send();
if (!TestTrue(TEXT("initial HEAD"),Rig.Wait(A))) return false;
FVaRestFakeResponse Second=FVaRestFakeResponse::Text(304,TEXT(""));
Second.Headers.Set(TEXT("Cache-Control"),TEXT("max-age=60"));
Rig.Fake->Enqueue(MoveTemp(Second));
auto B=MakeOutcome<void>(); Observe(Rig.Client.Head<void>(TEXT("/head")),B).Send();
if (!TestTrue(TEXT("revalidated HEAD"),Rig.Wait(B))) return false;
if (!TestEqual(TEXT("two physical calls"),Rig.Fake->NumCalls(),2)) return false;
TestEqual(TEXT("validator sent"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"head-v1\"")));
TestTrue(TEXT("304 returns cache representation"),B->Response.bFromCache);
TestEqual(TEXT("HEAD length preserved"),B->Response.Headers.Get(TEXT("Content-Length")),FString(TEXT("7123")));
auto C=MakeOutcome<void>(); Observe(Rig.Client.Head<void>(TEXT("/head")),C).Send();
if (!TestTrue(TEXT("fresh HEAD"),Rig.Wait(C))) return false;
TestEqual(TEXT("fresh hit makes no wire call"),Rig.Fake->NumCalls(),2);
TestTrue(TEXT("fresh response from cache"),C->Response.bFromCache);
TestEqual(TEXT("fresh HEAD length preserved"),C->Response.Headers.Get(TEXT("Content-Length")),FString(TEXT("7123")));
TestTrue(TEXT("drained"),Rig.Drain());
return true;
}

namespace VaRest::Http::CacheTestPrivate
{
    FVaRestFakeResponse Response(int32 Status=200, const TCHAR* Body=TEXT("original"), const TCHAR* Control=TEXT("max-age=60"))
    {
        auto Result=FVaRestFakeResponse::Text(Status,Body);
        Result.Headers.Set(TEXT("Cache-Control"),Control);
        Result.Headers.Set(TEXT("ETag"),TEXT("\"one\""));
        return Result;
    }
    struct FCleanup
    {
        explicit FCleanup(Testing::FTestRig& InRig) : Rig(InRig) {}
        ~FCleanup() { Rig.Client.CancelAll(); Rig.Drain(); }
        Testing::FTestRig& Rig;
    };
    FString Directory(const Testing::FTestRig& Rig)
    {
        const auto Config=FClientAccess::State(Rig.Client)->GetConfig();
        FString Origin; CanonicalOrigin(Config->BaseUrl,Origin);
        return FPaths::Combine(Config->CacheRoot,HashFields(TEXT("VaRest/cache-origin/v1"),TArray<FString>{Origin}));
    }
    // Captures only test-owned weak exchange state; optionally delays entry for live-time checks.
    class FCapture final : public IVaRestStage
    {
    public:
        virtual FName GetStageName() const override { return TEXT("CacheCapture"); }
        virtual void Process(const FVaRestExchangeRef& Exchange,const FVaRestStageNext& Next,FVaRestOutcomeCallback&& Done) override
        {
            Seen=Exchange; bPendingAtEntry=Internals(*Exchange).bCacheLookupPending;
            if (bHold) Pending=[Exchange,Next,Callback=MoveTemp(Done)]() mutable { Next.Proceed(Exchange,MoveTemp(Callback)); };
            else Next.Proceed(Exchange,MoveTemp(Done));
        }
        void Release() { auto Callback=MoveTemp(Pending); if (Callback) Callback(); }
        TWeakPtr<FVaRestExchange,ESPMode::ThreadSafe> Seen;
        TUniqueFunction<void()> Pending;
        bool bHold=false;
        bool bPendingAtEntry=false;
    };
    class FHeldClock final : public IVaRestClock
    {
    public:
        virtual double Now() const override { return Seconds; }
        virtual FVaRestTimerHandle SetTimer(double DelaySeconds,TUniqueFunction<void()>&& Callback) override
        { const uint64 Id=NewTimerId(); Pending.Add(Id,MoveTemp(Callback)); return {Id}; }
        virtual void ClearTimer(FVaRestTimerHandle& Handle) override { Pending.Remove(Handle.Id); Handle.Invalidate(); }
        double Seconds=1;
        TMap<uint64,TUniqueFunction<void()>> Pending;
    };
    class FUnknownAuth final : public IVaRestAuth
    {
    public:
        virtual FName GetAuthName() const override { return TEXT("Unknown"); }
        virtual bool Apply(FVaRestAuthTarget& Target) const override { return true; }
    };
    int32 Notes(const Testing::FTraceRecorder& Recorder,uint64 Id,EVaRestTraceNoteKind Kind)
    {
        int32 Count=0;
        for (const auto& Event : Recorder.For(Id))
            if (Event.Kind==EVaRestTraceKind::Note && Event.Payload.Get<FVaRestTraceNote>().Kind==Kind) ++Count;
        return Count;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheRevalidateTest,"VaRest.Http.Cache.Revalidate304",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheRevalidateTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http;
    using namespace VaRest::Http::Testing;
    using namespace VaRest::Http::CacheTestPrivate;
    FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
    Rig.Client.WithCache(FVaRestCachePolicy::Memory());
    Rig.Fake->Enqueue(Response(200,TEXT("original"),TEXT("max-age=1")));
    auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/cached")),A).Send();
    if (!TestTrue(TEXT("first"),Rig.Wait(A))) return false;
    Rig.Clock->Advance(1);
    Rig.Fake->Enqueue(Response(304,TEXT(""),TEXT("max-age=20")));
    auto B=MakeOutcome<FString>(); auto H=Observe(Rig.Client.Get<FString>(TEXT("/cached")),B).Send();
    if (!TestTrue(TEXT("second"),Rig.Wait(B)) || !TestEqual(TEXT("two calls"),Rig.Fake->NumCalls(),2)) return false;
    TestEqual(TEXT("ETag sent"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
    TestTrue(TEXT("200 cached"),B->Response.Status==200 && B->Response.bFromCache);
    if (!TestTrue(TEXT("value present"),B->Value.IsSet())) return false;
    TestEqual(TEXT("original bytes"),B->Value.GetValue(),FString(TEXT("original")));
    TestEqual(TEXT("GET length repaired"),B->Response.Headers.Get(TEXT("Content-Length")),FString(TEXT("8")));
    TestEqual(TEXT("one revalidation note"),Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheRevalidated),1);
    auto C=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/cached")),C).Send();
    TestFalse(TEXT("hit noninline"),C->IsDone());
    if (!TestTrue(TEXT("third"),Rig.Wait(C))) return false;
    TestEqual(TEXT("fresh no wire"),Rig.Fake->NumCalls(),2);
    TestTrue(TEXT("fresh provenance"),C->Response.bFromCache);
    const auto State=FClientAccess::State(Rig.Client);
    TestEqual(TEXT("one lookup per request"),State->GetCounters().CacheLookups.load(),int64(3));
    TestEqual(TEXT("one hit per cache answer"),State->GetCounters().CacheHits.load(),int64(2));
    TestEqual(TEXT("cached bytes do not increase network download"),State->GetCounters().BytesDown.load(),int64(8));
    TestTrue(TEXT("drained"),Rig.Drain()); return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheNoStoreTest,"VaRest.Http.Cache.NoCacheNoStore",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheNoStoreTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http;
    using namespace VaRest::Http::Testing;
    using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<8;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig);
        auto Policy=FVaRestCachePolicy::Memory(); Policy.DefaultTtlSeconds=60; Rig.Client.WithCache(Policy);
        for (int32 Index=0;Index<3;++Index)
        {
            auto R=Response(Mode==0 && Index>0 ? 304 : Mode==3 ? 206 : Mode==4 ? 302 : 200,TEXT("original"),Mode==0 ? TEXT("no-cache") : Mode==1 ? TEXT("no-store") : TEXT("max-age=60"));
            if (Mode==5) R.Headers.Set(TEXT("Set-Cookie"),TEXT("secret=session"));
            if (Mode==6) R.Headers.Set(TEXT("Vary"),TEXT("X-Transport-Only"));
            if (Mode==7) R.Headers.Set(TEXT("Vary"),TEXT("*"));
            Rig.Fake->Enqueue(MoveTemp(R));
            auto A=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/policy"));
            if (Mode==2) Request=MoveTemp(Request).NoCache();
            Observe(MoveTemp(Request),A).Send();
            if (!TestTrue(TEXT("policy response"),Rig.Wait(A))) return false;
            TestEqual(TEXT("every use needs wire"),Rig.Fake->NumCalls(),Index+1);
            TestEqual(TEXT("only 304 yields cached response"),A->Response.bFromCache,Mode==0 && Index>0);
        }
        const auto State=FClientAccess::State(Rig.Client);
        TestEqual(TEXT("disabled has no lookup stats"),State->GetCounters().CacheLookups.load(),Mode==2 ? int64(0) : int64(3));
        TestTrue(TEXT("drained"),Rig.Drain());
    }
    FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithCache(FVaRestCachePolicy::Memory());
    Rig.Fake->Enqueue(Response()); Rig.Fake->Enqueue(Response(200,TEXT("")));
    auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/same")),A).Send(); if (!TestTrue(TEXT("GET"),Rig.Wait(A))) return false;
    auto B=MakeOutcome<void>(); Observe(Rig.Client.Head<void>(TEXT("/same")),B).Send(); if (!TestTrue(TEXT("HEAD"),Rig.Wait(B))) return false;
    auto C=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/same")),C).Send(); if (!TestTrue(TEXT("GET again"),Rig.Wait(C))) return false;
    TestEqual(TEXT("GET and HEAD distinct"),Rig.Fake->NumCalls(),2);
    if (!TestTrue(TEXT("GET kept bytes"),C->Value.IsSet())) return false;
    TestEqual(TEXT("HEAD cannot replace GET"),C->Value.GetValue(),FString(TEXT("original")));
    return TestTrue(TEXT("drained"),Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheBypassTest,"VaRest.Http.Cache.EligibilityAndJsonCap",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheBypassTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http;
    using namespace VaRest::Http::Testing;
    using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<10;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig); FScopedPersistenceTest Disk;
        Rig.Client.WithCache(FVaRestCachePolicy::Memory());
        if (Mode==0) Rig.Client.WithAuth(MakeShared<FUnknownAuth,ESPMode::ThreadSafe>());
        if (Mode==1) Rig.Client.Use(MakeShared<FCapture,ESPMode::ThreadSafe>(),EVaRestStageSlot::PerAttempt);
        for (int32 Index=0;Index<2;++Index)
        {
            Rig.Fake->Enqueue(Response()); auto A=MakeOutcome<void>(); auto Request=Mode==8 ? Rig.Client.Head<void>(TEXT("/bypass")) : Rig.Client.Get<void>(TEXT("/bypass"));
            if (Mode==2 || Mode==8) Request=MoveTemp(Request).Body(TEXT("body"));
            if (Mode==3) Request=MoveTemp(Request).SaveTo(FPaths::Combine(Disk.Root,TEXT("download.txt")));
            if (Mode==4) Request=MoveTemp(Request).Header(TEXT("Range"),TEXT("bytes=0-1"));
            if (Mode==5) Request=MoveTemp(Request).Header(TEXT("If-None-Match"),TEXT("caller"));
            if (Mode==6) Request=MoveTemp(Request).Header(TEXT("If-Modified-Since"),TEXT("caller"));
            if (Mode==7) Request=MoveTemp(Request).Header(TEXT("Cache-Control"),TEXT("no-store"));
            if (Mode==9) Request=MoveTemp(Request).Header(TEXT("If-Range"),TEXT("caller"));
            Observe(MoveTemp(Request),A).Send(); if (!TestTrue(TEXT("bypass completes"),Rig.Wait(A))) return false;
            TestFalse(TEXT("not cache"),A->Response.bFromCache);
            if (Mode==8) TestEqual(TEXT("existing HEAD body rejection"),A->Error.Kind,EVaRestErrorKind::Config);
        }
        TestEqual(TEXT("eligible wire semantics preserved"),Rig.Fake->NumCalls(),Mode==8 ? 0 : 2);
        TestEqual(TEXT("ineligible has no lookup"),FClientAccess::State(Rig.Client)->GetCounters().CacheLookups.load(),int64(0));
        TestTrue(TEXT("drain"),Rig.Drain() && Disk.Drain());
    }
    FTestRig Rig; FCleanup Cleanup(Rig); auto Policy=FVaRestCachePolicy::Memory(); Policy.DefaultTtlSeconds=60; Rig.Client.WithCache(Policy);
    for (int32 Index=0;Index<2;++Index) Rig.Fake->Enqueue(FVaRestFakeResponse::Json(200,UTF8TEXT("{\"data\":\"a long body\"}")));
    auto A=MakeOutcome<FVaRestJson>(); Observe(Rig.Client.Get<FVaRestJson>(TEXT("/json")),A).Send(); if (!TestTrue(TEXT("seed JSON"),Rig.Wait(A))) return false;
    auto B=MakeOutcome<FVaRestJson>(); Observe(Rig.Client.Get<FVaRestJson>(TEXT("/json")).MaxJsonBytes(4),B).Send(); if (!TestTrue(TEXT("limited JSON"),Rig.Wait(B))) return false;
    TestEqual(TEXT("lower cap goes to normal bounded transport"),Rig.Fake->NumCalls(),2);
    TestEqual(TEXT("cap does not decode cached oversized bytes"),B->SuccessCalls.load(),0);
    TestFalse(TEXT("not cached"),B->Response.bFromCache);
    return TestTrue(TEXT("drain"),Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheOfflineTest,"VaRest.Http.Cache.OfflineAndStale",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheOfflineTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http;
    using namespace VaRest::Http::Testing;
    using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<10;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
        auto Policy=FVaRestCachePolicy::Memory(); Policy.bServeStaleOnError=Mode!=3; Rig.Client.WithCache(Policy);
        Rig.Fake->Enqueue(Response(200,TEXT("stale"),Mode==4 ? TEXT("max-age=1,must-revalidate") : Mode==5 ? TEXT("no-cache") : TEXT("max-age=1")));
        auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/offline")),A).Send(); if (!TestTrue(TEXT("seed"),Rig.Wait(A))) return false;
        if (Mode!=0) Rig.Clock->Advance(1);
        if (Mode<6) Rig.Connectivity->ReportOffline();
        else Rig.Fake->Enqueue(Mode==6 ? FVaRestFakeResponse::Failed(EVaRestTransportFailure::Connection) : Mode==7 ? FVaRestFakeResponse::Failed(EVaRestTransportFailure::Timeout) : Response(Mode==8 ? 500 : 401));
        auto B=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/offline"));
        if (Mode==2) Request=MoveTemp(Request).NoCache();
        auto H=Observe(MoveTemp(Request),B).Send(); TestFalse(TEXT("noninline"),B->IsDone());
        if (!TestTrue(TEXT("second"),Rig.Wait(B))) return false;
        const bool Hit=Mode==0 || Mode==1 || Mode==6;
        TestEqual(TEXT("only eligible stale/fresh answer"),B->Response.bFromCache,Hit);
        TestEqual(TEXT("offline never wire"),Rig.Fake->NumCalls(),Mode<6 ? 1 : 2);
        if (Mode<6 && !Hit) TestEqual(TEXT("miss Offline"),B->Error.Kind,EVaRestErrorKind::Offline);
        if (Mode==7) TestEqual(TEXT("timeout not hidden"),B->Error.Kind,EVaRestErrorKind::Timeout);
        if (Mode>=8) TestEqual(TEXT("HTTP not hidden"),B->Error.Kind,EVaRestErrorKind::Http);
        TestEqual(TEXT("stale note"),Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheServedStale),(Mode==1 || Mode==6) ? 1 : 0);
        if (Mode<=6) TestFalse(TEXT("cache cannot establish connectivity"),Rig.Connectivity->IsOnline());
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheDiskLifecycleTest,"VaRest.Http.Cache.DiskLifecycle",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheDiskLifecycleTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http;
    using namespace VaRest::Http::Testing;
    using namespace VaRest::Http::CacheTestPrivate;
    // Each row holds an actual fresh read. Account replacement is the joint key/identity mutation witness.
    for (int32 Mode=0;Mode<5;++Mode)
    {
        FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
        auto Policy=FVaRestCachePolicy::MemoryAndDisk(); Policy.DefaultTtlSeconds=60;
        Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy).WithAuth(FVaRestAuth::Bearer());
        Rig.Client.SetBearerToken(TEXT("account-A-token"));
        const auto State=FClientAccess::State(Rig.Client);
        const auto Probe=MakeShared<FOutcomeProbe,ESPMode::ThreadSafe>(); const auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>();
        Rig.Client.Use(Probe,EVaRestStageSlot::Outer).Use(Capture,EVaRestStageSlot::Outer);
        Rig.Fake->Enqueue(Response(200,TEXT("A-bytes")));
        auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/disk")),A).Send();
        if (!TestTrue(TEXT("seed disk read and write"),Disk.Drain()) || !TestTrue(TEXT("seed response"),Rig.Wait(A)) || !TestTrue(TEXT("seed durable"),Disk.Drain())) return false;
        State->GetMemoryCache().Clear();
        FScopedCacheStoreHooks Hooks(Directory(Rig));
        auto Barrier=MakeShared<FPersistenceBarrier,ESPMode::ThreadSafe>(); Hooks.Hooks->AfterRead=Barrier;
        ON_SCOPE_EXIT { Barrier->Released=true; Disk.Drain(); Rig.Client.CancelAll(); Rig.Drain(); };
        const auto HeldClock=MakeShared<FHeldClock,ESPMode::ThreadSafe>();
        if (Mode==3) Rig.Client.WithClock(HeldClock);
        auto B=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/disk"));
        UObject* Owner=nullptr;
        if (Mode==3) Request=MoveTemp(Request).Retry(FVaRestRetryPolicy::Disabled().WithDeadline(1));
        if (Mode==4) { Owner=NewObject<UVaRestHttpSettings>(GetTransientPackage(), NAME_None, RF_Transient); Request=MoveTemp(Request).Owner(Owner); }
        auto H=Observe(MoveTemp(Request),B).Send();
        if (!TestTrue(TEXT("actual disk read held after bytes"),PumpUntil([Barrier] { return Barrier->Entered.load(); }))) return false;
        TestFalse(TEXT("read unresolved"),B->IsDone());
        if (Mode==0) H.Cancel();
        if (Mode==1) Rig.Client.ClearCache();
        if (Mode==2) Rig.Client.SetBearerToken(TEXT("account-B-token"));
        if (Mode==3) HeldClock->Seconds+=1;
        if (Mode==4) Owner->MarkAsGarbage();
        Rig.Fake->Enqueue(Response(200,TEXT("B-wire")));
        Barrier->Released=true;
        if (!TestTrue(TEXT("held read drains"),Disk.Drain()) || !TestTrue(TEXT("owned request settles"),PumpUntil([H] { return !H.IsActive(); }))) return false;
        if (Mode!=4 && !TestTrue(TEXT("typed result"),Rig.Wait(B))) return false;
        TestFalse(TEXT("never late cached A"),B->Response.bFromCache);
        TestEqual(TEXT("outer exactly once"),Probe->Total(H.GetId()),1);
        if (Mode==0) TestEqual(TEXT("cancel result"),B->Error.Kind,EVaRestErrorKind::Canceled);
        if (Mode==3) TestEqual(TEXT("actual Now deadline"),B->Error.Kind,EVaRestErrorKind::Timeout);
        if (Mode==4) TestEqual(TEXT("owner callbacks silent"),B->CompleteCalls.load(),0);
        if (Mode==2) TestEqual(TEXT("previous account may not dispatch after the disk read"),B->Error.Kind,EVaRestErrorKind::Auth);
        if (Mode==1)
        {
            if (!TestTrue(TEXT("wire body present"),B->Value.IsSet())) return false;
            TestEqual(TEXT("only current wire bytes"),B->Value.GetValue(),FString(TEXT("B-wire")));
            if (!TestEqual(TEXT("miss uses wire"),Rig.Fake->NumCalls(),2)) return false;
        }
        else { TestEqual(TEXT("closed read no wire"),Rig.Fake->NumCalls(),1); TestEqual(TEXT("no resurrection"),State->GetMemoryCache().Num(),0); }
        TestFalse(TEXT("gate did not time out"),Barrier->TimedOut.load());
        TestTrue(TEXT("all work drained"),Rig.Drain() && Disk.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheReadContentionTest,"VaRest.Http.Cache.OptionalReadContention",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheReadContentionTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FVaRestM7CacheMeasure Measure(TEXT("VaRest.Http.Cache.OptionalReadContention"),TEXT("Cache-OptionalReadContention.json"));
    if (Measure.Enabled && !TestTrue(TEXT("fresh absolute M7 disk report destination"),Measure.Valid())) return false;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk());
    const auto State=FClientAccess::State(Rig.Client); auto Store=State->GetDiskCacheFor(*State->GetConfig(),64*1024*1024);
    if (!TestTrue(TEXT("healthy default store initialized"),Disk.Drain())) return false;
    TestFalse(TEXT("not quarantined"),Store->IsQuarantined());
    FScopedPersistenceHooks Hooks(Directory(Rig)); auto Barrier=MakeShared<FPersistenceBarrier,ESPMode::ThreadSafe>(); Hooks.Hooks->BeforeRead=Barrier;
    ON_SCOPE_EXIT { Barrier->Released=true; Disk.Drain(); Rig.Client.CancelAll(); Rig.Drain(); };
    Rig.Fake->SetResponder([](const FVaRestTransportRequest& Request)
    {
        auto R=Response(200,Request.Url.EndsWith(TEXT("/second")) ? TEXT("second-own-wire") : TEXT("first-own-wire"));
        R.Headers.Set(TEXT("Set-Cookie"),TEXT("do-not-store")); return R;
    });
    auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/first")),A).Send();
    if (!TestTrue(TEXT("first real cold read held"),PumpUntil([Barrier] { return Barrier->Entered.load(); }))) return false;
    const auto Launched=PersistenceCounters().Launched.load();
    TestEqual(TEXT("default read reserves 112 MiB"),PersistencePendingBytesForTest(),int64(112)*1024*1024);
    auto B=MakeOutcome<FString>(); auto H=Observe(Rig.Client.Get<FString>(TEXT("/second")),B).Send();
    TestFalse(TEXT("noninline fallback"),B->IsDone());
    TestTrue(TEXT("runtime still accepting"),PersistenceAccepting());
    TestEqual(TEXT("second read actually refused: no new executor job"),PersistenceCounters().Launched.load(),Launched);
    TestEqual(TEXT("refusal did not add reserved bytes"),PersistencePendingBytesForTest(),int64(112)*1024*1024);
    // A non-cacheable response may then schedule eviction of a prior disk entry.
    if (!TestTrue(TEXT("second wire completes while first blocked"),Rig.Wait(B))) return false;
    if (!TestTrue(TEXT("own second bytes present"),B->Value.IsSet())) return false;
    TestEqual(TEXT("own wire bytes"),B->Value.GetValue(),FString(TEXT("second-own-wire")));
    TestFalse(TEXT("not stale cache"),B->Response.bFromCache);
    TestTrue(TEXT("second handle done without wait"),!H.IsActive());
    TestFalse(TEXT("first still blocked"),A->IsDone());
    Barrier->Released=true;
    if (!TestTrue(TEXT("release first disk"),Disk.Drain()) || !TestTrue(TEXT("first wire"),Rig.Wait(A))) return false;
    TestEqual(TEXT("two physical responses"),Rig.Fake->NumCalls(),2);
    if (Measure.Enabled)
    {
        Measure.Data.Set(TEXT("transport"),TEXT("scripted_fake_HTTP_transport"));
        Measure.Data.Set(TEXT("original_cold_requests"),2);Measure.Data.Set(TEXT("original_cold_hits"),int32(A->Response.bFromCache)+int32(B->Response.bFromCache));
        Measure.Data.Set(TEXT("original_cold_scripted_transport_calls"),Rig.Fake->NumCalls());
        Measure.Data.Set(TEXT("original_cold_hit_rate"),(int32(A->Response.bFromCache)+int32(B->Response.bFromCache))/2.0);
        Measure.Data.Set(TEXT("original_cold_pair_measures_lost_eligible_hits"),false);
        // Reuse the existing DiskLifecycle seed/clear path. These two keys are first proved disk-eligible.
        FTestRig WarmRig;FCleanup WarmCleanup(WarmRig);
        WarmRig.Client.WithStorageDirectories(FPaths::Combine(Disk.Root,TEXT("M7Warm")),FPaths::Combine(Disk.Root,TEXT("M7Warm"))).WithCache(FVaRestCachePolicy::MemoryAndDisk());
        const auto WarmState=FClientAccess::State(WarmRig.Client);
        WarmState->GetDiskCacheFor(*WarmState->GetConfig(),64*1024*1024);
        if (!TestTrue(TEXT("warm measurement store initialized"),Disk.Drain())) return false;
        for (const TCHAR* Path : {TEXT("/m7-first"),TEXT("/m7-second")})
        {
            WarmRig.Fake->Enqueue(Response(200,Path));auto Seed=MakeOutcome<FString>();
            Observe(WarmRig.Client.Get<FString>(Path),Seed).Send();
            if (!TestTrue(TEXT("warm measurement seed complete"),WarmRig.Wait(Seed)) || !TestTrue(TEXT("warm measurement seed durable"),Disk.Drain())) return false;
        }
        const int32 SeedTransportCalls=WarmRig.Fake->NumCalls();
        WarmState->GetMemoryCache().Clear();int32 SequentialHits=0;
        const uint64 SequentialLaunches=PersistenceCounters().Launched.load();
        for (const TCHAR* Path : {TEXT("/m7-first"),TEXT("/m7-second")})
        {
            auto Seen=MakeOutcome<FString>();auto Request=Observe(WarmRig.Client.Get<FString>(Path),Seen);
            const auto Before=Measure.Mark(true);auto Handle=MoveTemp(Request).Send();const auto Submitted=Measure.Mark();
            TestFalse(TEXT("warm sequential completion noninline"),Seen->IsDone());
            if (!TestTrue(TEXT("warm sequential result"),WarmRig.Wait(Seen)) || !TestTrue(TEXT("warm sequential owned drain"),Disk.Drain())) return false;
            Measure.Record(Path,Before,Submitted,Measure.Mark());
            if (!TestTrue(TEXT("same seeded disk bytes"),Seen->Response.bFromCache && Seen->Value.IsSet() && Seen->Value.GetValue()==Path)) return false;
            ++SequentialHits;
        }
        TestEqual(TEXT("warm sequential pair uses no transport"),WarmRig.Fake->NumCalls(),SeedTransportCalls);
        Measure.Data.Set(TEXT("warm_sequential_eligible_requests"),2);Measure.Data.Set(TEXT("warm_sequential_hits"),SequentialHits);
        Measure.Data.Set(TEXT("warm_sequential_hit_rate"),SequentialHits/2.0);
        Measure.Data.Set(TEXT("warm_sequential_executor_launches"),PersistenceCounters().Launched.load()-SequentialLaunches);
        Measure.Data.Set(TEXT("warm_sequential_scripted_transport_calls"),WarmRig.Fake->NumCalls()-SeedTransportCalls);
        WarmState->GetMemoryCache().Clear();
        WarmRig.Fake->SetResponder([](const FVaRestTransportRequest& Request)
        {
            auto Reply=Response(200,Request.Url.EndsWith(TEXT("/m7-second")) ? TEXT("m7-second-own-scripted-transport") : TEXT("m7-first-own-scripted-transport"));
            Reply.Headers.Set(TEXT("Set-Cookie"),TEXT("do-not-store"));return Reply;
        });
        FScopedPersistenceHooks WarmHooks(Directory(WarmRig));auto WarmBarrier=MakeShared<FPersistenceBarrier,ESPMode::ThreadSafe>();WarmHooks.Hooks->BeforeRead=WarmBarrier;
        ON_SCOPE_EXIT { WarmBarrier->Released=true;Disk.Drain();WarmRig.Client.CancelAll();WarmRig.Drain(); };
        auto First=MakeOutcome<FString>();auto FirstRequest=Observe(WarmRig.Client.Get<FString>(TEXT("/m7-first")),First);
        const auto FirstBefore=Measure.Mark(true);auto FirstHandle=MoveTemp(FirstRequest).Send();const auto FirstSubmitted=Measure.Mark();
        if (!TestTrue(TEXT("warm first real read held"),PumpUntil([WarmBarrier]{return WarmBarrier->Entered.load();}))) return false;
        const uint64 BeforeSecondLaunches=PersistenceCounters().Launched.load();
        TestEqual(TEXT("warm default read actual112MiB"),PersistencePendingBytesForTest(),112LL*1024*1024);
        auto Second=MakeOutcome<FString>();auto SecondRequest=Observe(WarmRig.Client.Get<FString>(TEXT("/m7-second")),Second);
        const auto SecondBefore=Measure.Mark(true);auto SecondHandle=MoveTemp(SecondRequest).Send();const auto SecondSubmitted=Measure.Mark();
        TestFalse(TEXT("warm fallback noninline"),Second->IsDone());TestTrue(TEXT("warm runtime remains open"),PersistenceAccepting());
        if (!TestTrue(TEXT("warm refused read resolves own transport"),WarmRig.Wait(Second))) return false;
        Measure.Record(TEXT("warm_second_optional_read_refused_then_scripted_transport"),SecondBefore,SecondSubmitted,Measure.Mark());
        TestEqual(TEXT("warm second read adds no executor launch"),PersistenceCounters().Launched.load(),BeforeSecondLaunches);
        const bool SecondActuallyRefused=PersistenceCounters().Launched.load()==BeforeSecondLaunches;
        TestEqual(TEXT("warm first reservation remains owned"),PersistencePendingBytesForTest(),112LL*1024*1024);
        if (!TestTrue(TEXT("warm second exact own bytes"),Second->Value.IsSet() && Second->Value.GetValue()==TEXT("m7-second-own-scripted-transport") && !Second->Response.bFromCache && !SecondHandle.IsActive())) return false;
        TestFalse(TEXT("warm first still held"),First->IsDone());
        const auto ReleaseAt=Measure.Mark(true);WarmBarrier->Released=true;
        if (!TestTrue(TEXT("warm first owned read drained"),Disk.Drain()) || !TestTrue(TEXT("warm first result"),WarmRig.Wait(First))) return false;
        const auto FirstDone=Measure.Mark();Measure.Record(TEXT("warm_first_read_includes_explicit_test_barrier"),FirstBefore,FirstSubmitted,FirstDone);
        if (!TestTrue(TEXT("warm first retains seeded bytes"),First->Response.bFromCache && First->Value.IsSet() && First->Value.GetValue()==TEXT("/m7-first") && !FirstHandle.IsActive())) return false;
        TestFalse(TEXT("warm barrier did not time out"),WarmBarrier->TimedOut.load());
        TestEqual(TEXT("warm comparison adds exactly one scripted response"),WarmRig.Fake->NumCalls(),SeedTransportCalls+1);
        if (!TestTrue(TEXT("warm comparison owned cleanup"),Disk.Drain() && WarmRig.Drain())) return false;
        Measure.Data.Set(TEXT("warm_concurrent_eligible_requests"),2);Measure.Data.Set(TEXT("warm_concurrent_hits"),int32(First->Response.bFromCache)+int32(Second->Response.bFromCache));
        Measure.Data.Set(TEXT("warm_concurrent_hit_rate"),(int32(First->Response.bFromCache)+int32(Second->Response.bFromCache))/2.0);
        Measure.Data.Set(TEXT("warm_concurrent_scripted_transport_calls"),WarmRig.Fake->NumCalls()-SeedTransportCalls);
        Measure.Data.Set(TEXT("warm_seed_scripted_transport_calls_excluded"),SeedTransportCalls);Measure.Data.Set(TEXT("warm_exact_admission_refusals"),int32(SecondActuallyRefused));
        Measure.Data.Set(TEXT("warm_first_timing_includes_intentional_hold"),true);Measure.Data.Set(TEXT("warm_hold_release_to_first_completion_ms"),(FirstDone.At-ReleaseAt.At)*1000.0);
        Measure.Data.Set(TEXT("warm_pending_logical_bytes_after_cleanup"),PersistencePendingBytesForTest());
        if (!TestTrue(TEXT("write fresh M7 disk report"),Measure.Finish())) return false;
    }
    TestTrue(TEXT("drained"),Disk.Drain() && Rig.Drain()); return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheAdmissionTest,"VaRest.Http.Cache.AdmissionBoundaries",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheAdmissionTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls;
    {
        FScopedPersistenceRuntime Runtime; FTestRig Rig; FCleanup Cleanup(Rig);
        Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk());
        auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
        TArray<uint64> Tickets; ON_SCOPE_EXIT { for (uint64 Ticket : Tickets) ReleasePersistenceCompletion(Ticket); };
        for (int32 Index=0;Index<8192;++Index)
        { const uint64 Ticket=AcquirePersistenceCompletion(); if (!TestTrue(TEXT("permit acquired"),Ticket!=0)) return false; Tickets.Add(Ticket); }
        const auto Launched=PersistenceCounters().Launched.load();
        const int32 Registered=CacheRegistryForTest();
        auto A=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/permit")),A).Send();
        TestFalse(TEXT("permit refusal noninline"),A->IsDone());
        TestEqual(TEXT("no Open before permit"),CacheRegistryForTest(),Registered);
        TestEqual(TEXT("no worker launch before permit"),PersistenceCounters().Launched.load(),Launched);
        auto Ex=Capture->Seen.Pin(); if (!TestTrue(TEXT("refused exchange exists"),Ex.IsValid())) return false;
        TestFalse(TEXT("no interrupt"),bool(Internals(*Ex).Interrupt)); TestFalse(TEXT("no accepted persistence ownership"),Internals(*Ex).bPersistenceOwned);
        for (uint64 Ticket : Tickets) ReleasePersistenceCompletion(Ticket); Tickets.Reset();
        if (!TestTrue(TEXT("refusal delivered"),Rig.Wait(A))) return false;
        TestEqual(TEXT("permit Config"),A->Error.Kind,EVaRestErrorKind::Config); TestFalse(TEXT("nonretryable"),A->Error.bRetryable);
        TestEqual(TEXT("no refused wire"),Rig.Fake->NumCalls(),0);
        Rig.Fake->Enqueue(Response()); auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/healthy")),B).Send();
        TestFalse(TEXT("healthy noninline"),B->IsDone());
        if (!TestTrue(TEXT("healthy disk handback"),Disk.Drain()) || !TestTrue(TEXT("healthy response"),Rig.Wait(B)) || !TestTrue(TEXT("healthy persistence"),Disk.Drain())) return false;
        TestEqual(TEXT("healthy wire"),Rig.Fake->NumCalls(),1);
        Runtime.Stop();
        auto C=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/stopped")),C).Send(); TestFalse(TEXT("stopped noninline"),C->IsDone());
        if (!TestTrue(TEXT("closed runtime result"),Rig.Wait(C))) return false;
        TestEqual(TEXT("closed runtime Config"),C->Error.Kind,EVaRestErrorKind::Config); TestFalse(TEXT("closed nonretryable"),C->Error.bRetryable);
        TestEqual(TEXT("closed no wire"),Rig.Fake->NumCalls(),1);
        TestTrue(TEXT("closed drained"),Rig.Drain());
    }
    return TestTrue(TEXT("outer runtime restored"),Disk.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheQuarantineTest,"VaRest.Http.Cache.QuarantineIsMiss",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheQuarantineTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk());
    FScopedPersistenceHooks Hooks(Directory(Rig)); Hooks.Hooks->bFailCacheControl=true;
    const auto State=FClientAccess::State(Rig.Client); auto Store=State->GetDiskCacheFor(*State->GetConfig(),64*1024*1024);
    if (!TestTrue(TEXT("failed maintenance drains"),Disk.Drain())) return false;
    TestTrue(TEXT("actual quarantine"),Store->IsQuarantined());
    Rig.Fake->Enqueue(Response(200,TEXT("safe-wire")));
    auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/quarantine")),A).Send(); TestFalse(TEXT("noninline"),A->IsDone());
    if (!TestTrue(TEXT("handback"),Disk.Drain()) || !TestTrue(TEXT("wire response"),Rig.Wait(A))) return false;
    TestEqual(TEXT("quarantine does not fail live request"),A->SuccessCalls.load(),1);
    TestFalse(TEXT("no unsafe reused bytes"),A->Response.bFromCache);
    TestEqual(TEXT("one wire"),Rig.Fake->NumCalls(),1);
    return TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheConditionalIdentityTest,"VaRest.Http.Cache.ConditionalIdentity",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheConditionalIdentityTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (bool Return304 : {false,true})
    {
        FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithCache(FVaRestCachePolicy::Memory()).WithAuth(FVaRestAuth::Bearer()).WithMaxConcurrent(1);
        Rig.Client.SetBearerToken(TEXT("account-A")); Rig.Fake->Enqueue(Response(200,TEXT("A-body"),TEXT("max-age=0")));
        auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/conditional")),A).Send(); if (!TestTrue(TEXT("seed"),Rig.Wait(A))) return false;
        Rig.Fake->Enqueue(FVaRestFakeResponse::Manual()); auto Hold=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/hold")).NoCache(),Hold).Send();
        if (!TestEqual(TEXT("slot occupied"),Rig.Fake->NumCalls(),2)) return false;
        auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
        Rig.Fake->Enqueue(Response(Return304 ? 304 : 200,TEXT("B-wire")));
        auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/conditional")),B).Send();
        auto Ex=Capture->Seen.Pin(); if (!TestTrue(TEXT("conditional exchange retained"),Ex.IsValid())) return false;
        TestTrue(TEXT("actual limiter queue"),Internals(*Ex).bInLimiterQueue); TestTrue(TEXT("cache validator injected"),Internals(*Ex).bCacheConditional);
        Rig.Client.SetBearerToken(TEXT("account-B")); Rig.Fake->Complete(1,Response());
        if (!TestTrue(TEXT("prior login completes"),Rig.Wait(B))) return false;
        TestEqual(TEXT("prior login is refused"), B->Error.Kind, EVaRestErrorKind::Auth);
        TestEqual(TEXT("no physical request crosses accounts"), Rig.Fake->NumCalls(),2);
        auto Fresh=MakeOutcome<FString>();
        Observe(Rig.Client.Get<FString>(TEXT("/conditional")),Fresh).Send();
        if (!TestTrue(TEXT("new request settles"),Rig.Wait(Fresh)) || !TestEqual(TEXT("new account can send"),Rig.Fake->NumCalls(),3)) return false;
        const auto& Headers=Rig.Fake->GetCall(2).Request.Headers;
        TestFalse(TEXT("no A ETag to B"),Headers.Contains(TEXT("If-None-Match")));
        TestEqual(TEXT("B token"),Headers.Get(TEXT("Authorization")),FString(TEXT("Bearer account-B")));
        TestFalse(TEXT("never merges another account"),Fresh->Response.bFromCache);
        if (Return304) TestEqual(TEXT("foreign 304 remains HTTP"),Fresh->Error.Kind,EVaRestErrorKind::Http);
        Rig.Client.SetBearerToken(TEXT("account-A"));
        TestEqual(TEXT("only successful responses populate their own account"),FClientAccess::State(Rig.Client)->GetMemoryCache().Num(),Return304?1:2);
        TestTrue(TEXT("drained"),Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheRetryRotationTest,"VaRest.Http.Cache.RetryRotationAndOfflineBoundary",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheRetryRotationTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
    Rig.Client.WithCache(FVaRestCachePolicy::Memory()).WithAuth(FVaRestAuth::Bearer()); Rig.Client.SetBearerToken(TEXT("A-original"));
    Rig.Fake->Enqueue(Response(200,TEXT("A-body"),TEXT("max-age=0"))); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/retry")),A).Send(); if (!TestTrue(TEXT("seed"),Rig.Wait(A))) return false;
    auto Retry=FVaRestRetryPolicy::Exponential(1); Retry.Backoff.BaseDelay=1; Retry.Backoff.Jitter=EVaRestJitter::None;
    Rig.Fake->Enqueue(FVaRestFakeResponse::Failed(EVaRestTransportFailure::Connection)); Rig.Fake->Enqueue(Response(304,TEXT("")));
    auto B=MakeOutcome<FString>(); auto H=Observe(Rig.Client.Get<FString>(TEXT("/retry")).Retry(Retry),B).Send();
    if (!TestTrue(TEXT("retry actually scheduled"),PumpUntil([&Trace,H] { return Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::RetryScheduled)==1; }))) return false;
    TestFalse(TEXT("physical failure observed before retry"),Rig.Connectivity->IsOnline());
    auto Offline=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/new-miss")),Offline).Send();
    if (!TestTrue(TEXT("separate ordinary request"),Rig.Wait(Offline))) return false;
    TestEqual(TEXT("new request Offline"),Offline->Error.Kind,EVaRestErrorKind::Offline); TestEqual(TEXT("no new wire while offline"),Rig.Fake->NumCalls(),2);
    Rig.Client.SetBearerToken(TEXT("A-rotated"),true); Rig.Clock->Advance(1);
    if (!TestTrue(TEXT("retry allowed despite discovering offline"),Rig.Wait(B)) || !TestEqual(TEXT("retry physical call"),Rig.Fake->NumCalls(),3)) return false;
    TestEqual(TEXT("same identity validator remains"),Rig.Fake->GetCall(2).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
    TestEqual(TEXT("rotated credential applied"),Rig.Fake->GetCall(2).Request.Headers.Get(TEXT("Authorization")),FString(TEXT("Bearer A-rotated")));
    TestTrue(TEXT("304 refresh keeps cached identity"),B->Response.bFromCache);
    TestTrue(TEXT("real 304 restores reachability"),Rig.Connectivity->IsOnline());
    return TestTrue(TEXT("drain"),Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheStorageConfigTest,"VaRest.Http.Cache.StorageAndPolicyValidation",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheStorageConfigTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
    Rig.Client.WithStorageDirectories(TEXT(""),TEXT(""));
    const auto State=FClientAccess::State(Rig.Client);
    if (!TestTrue(TEXT("invalid roots recorded"),!State->GetConfig()->StorageConfigError.IsEmpty())) return false;
    const auto Launched=PersistenceCounters().Launched.load(); const auto Registered=CacheRegistryForTest();
    auto A=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/invalid")).Cache(FVaRestCachePolicy::MemoryAndDisk()),A).Send();
    TestFalse(TEXT("invalid noninline"),A->IsDone()); Rig.Client.ClearCache();
    if (!TestTrue(TEXT("invalid resolved"),Rig.Wait(A))) return false;
    TestEqual(TEXT("invalid disk Config"),A->Error.Kind,EVaRestErrorKind::Config);
    TestEqual(TEXT("invalid opens no store"),CacheRegistryForTest(),Registered); TestEqual(TEXT("invalid no IO"),PersistenceCounters().Launched.load(),Launched);
    for (int32 Mode=0;Mode<3;++Mode)
    {
        auto B=MakeOutcome<void>(); auto Request=Rig.Client.Get<void>(TEXT("/control"));
        if (Mode==1) Request=MoveTemp(Request).Cache(FVaRestCachePolicy::Memory());
        if (Mode==2) { Rig.Client.WithCache(FVaRestCachePolicy::MemoryAndDisk()); Request=MoveTemp(Request).NoCache(); }
        Observe(MoveTemp(Request),B).Send(); if (!TestTrue(TEXT("unused storage control"),Rig.Wait(B))) return false;
        TestEqual(TEXT("unused root does not fail HTTP"),B->SuccessCalls.load(),1);
    }
    for (int32 Mode=0;Mode<5;++Mode)
    {
        auto Policy=FVaRestCachePolicy::Memory();
        if (Mode==0) Policy.Mode=static_cast<EVaRestCacheMode>(255);
        if (Mode==1) Policy.MemoryBytes=-1;
        if (Mode==2) Policy.DiskBytes=-1;
        if (Mode==3) Policy.DefaultTtlSeconds=-1;
        if (Mode==4) Policy.DefaultTtlSeconds=std::numeric_limits<double>::infinity();
        Rig.Client.WithCache(Policy); auto B=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/invalid-policy")),B).Send();
        TestFalse(TEXT("policy noninline"),B->IsDone()); if (!TestTrue(TEXT("invalid policy result"),Rig.Wait(B))) return false;
        TestEqual(TEXT("invalid policy Config"),B->Error.Kind,EVaRestErrorKind::Config);
        auto C=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/override")).NoCache(),C).Send(); if (!TestTrue(TEXT("NoCache replaces invalid client policy"),Rig.Wait(C))) return false;
        TestEqual(TEXT("override valid"),C->SuccessCalls.load(),1);
    }
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk());
    auto D=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/corrected")),D).Send();
    if (!TestTrue(TEXT("corrected disk lookup"),Disk.Drain()) || !TestTrue(TEXT("corrected request"),Rig.Wait(D))) return false;
    TestEqual(TEXT("corrected success"),D->SuccessCalls.load(),1);
    return TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheClearNamespaceTest,"VaRest.Http.Cache.ClearCurrentUnopenedNamespace",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheClearNamespaceTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls;
    for (bool OldPointer : {false,true})
    {
        FTestRig Seed; FCleanup SeedCleanup(Seed); FTestRig Reader; FCleanup ReaderCleanup(Reader);
        const FString Root=FPaths::Combine(Disk.Root,OldPointer ? TEXT("changed") : TEXT("unopened"));
        auto Policy=FVaRestCachePolicy::MemoryAndDisk(); Policy.DefaultTtlSeconds=60;
        Seed.Client.WithStorageDirectories(Root,Disk.Root).WithCache(Policy);
        Seed.Fake->Enqueue(Response(200,TEXT("old-disk"))); auto A=MakeOutcome<FString>(); Observe(Seed.Client.Get<FString>(TEXT("/current")),A).Send();
        if (!TestTrue(TEXT("seed lookup"),Disk.Drain()) || !TestTrue(TEXT("seed outcome"),Seed.Wait(A)) || !TestTrue(TEXT("seed persisted"),Disk.Drain())) return false;
        if (OldPointer)
        {
            Reader.Client.WithStorageDirectories(FPaths::Combine(Disk.Root,TEXT("previous")),Disk.Root).WithCache(Policy);
            auto State=FClientAccess::State(Reader.Client); State->GetDiskCacheFor(*State->GetConfig(),Policy.DiskBytes);
            if (!TestTrue(TEXT("old store ready"),Disk.Drain())) return false;
        }
        Reader.Client.WithStorageDirectories(Root,Disk.Root).WithCache(Policy); Reader.Client.ClearCache();
        if (!TestTrue(TEXT("clear persisted"),Disk.Drain())) return false;
        Reader.Fake->Enqueue(Response(200,TEXT("new-wire"))); auto B=MakeOutcome<FString>(); Observe(Reader.Client.Get<FString>(TEXT("/current")),B).Send();
        if (!TestTrue(TEXT("read cleared namespace"),Disk.Drain()) || !TestTrue(TEXT("current result"),Reader.Wait(B))) return false;
        TestFalse(TEXT("current unopened namespace was cleared"),B->Response.bFromCache); TestEqual(TEXT("wire required"),Reader.Fake->NumCalls(),1);
        TestTrue(TEXT("drain"),Disk.Drain() && Seed.Drain() && Reader.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheDeadlineStoreTest,"VaRest.Http.Cache.LiveDeadlineAndStoreEpoch",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheDeadlineStoreTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<5;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
        const auto Clock=MakeShared<FHeldClock,ESPMode::ThreadSafe>(); auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>();
        Rig.Client.WithClock(Clock).WithCache(FVaRestCachePolicy::Memory()).Use(Capture,EVaRestStageSlot::Outer);
        Rig.Fake->Enqueue(Response()); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/deadline")),A).Send(); if (!TestTrue(TEXT("seed"),Rig.Wait(A))) return false;
        const auto State=FClientAccess::State(Rig.Client);
        if (Mode==0 || Mode==1) Capture->bHold=true;
        else { State->GetMemoryCache().Clear(); Rig.Fake->Enqueue(FVaRestFakeResponse::Manual()); }
        auto B=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/deadline"));
        UObject* Owner=nullptr; ON_SCOPE_EXIT { Capture->Release(); };
        if (Mode==1) { Owner=NewObject<UVaRestHttpSettings>(GetTransientPackage(), NAME_None, RF_Transient); Request=MoveTemp(Request).Owner(Owner); }
        if (Mode==0 || Mode==2) Request=MoveTemp(Request).Retry(FVaRestRetryPolicy::Disabled().WithDeadline(1));
        auto H=Observe(MoveTemp(Request),B).Send();
        if (Mode==0 || Mode==2) Clock->Seconds+=1;
        if (Mode==1) Owner->MarkAsGarbage();
        if (Mode==3) Rig.Client.ClearCache();
        if (Mode==4) H.Cancel();
        if (Mode<2) Capture->Release();
        else
        {
            if (!TestEqual(TEXT("actual held wire"),Rig.Fake->NumCalls(),2)) return false;
            Rig.Fake->Complete(1,Response(200,TEXT("late-body")));
        }
        if (!TestTrue(TEXT("request terminates"),PumpUntil([H] { return !H.IsActive(); }))) return false;
        if (Mode!=1 && !TestTrue(TEXT("typed completion"),Rig.Wait(B))) return false;
        if (Mode==0 || Mode==2) TestEqual(TEXT("live deadline wins"),B->Error.Kind,EVaRestErrorKind::Timeout);
        if (Mode==1) TestEqual(TEXT("gone owner silent"),B->CompleteCalls.load(),0);
        TestEqual(TEXT("late memory store forbidden"),Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheStored),0);
        if (Mode>=2) TestEqual(TEXT("no resurrection after deadline clear or cancel"),State->GetMemoryCache().Num(),0);
        TestEqual(TEXT("no late revalidation"),Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheRevalidated),0);
        TestFalse(TEXT("no cache provenance after closure"),B->Response.bFromCache);
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheStoreNotesTest,"VaRest.Http.Cache.StoredNotesAndDiskGuard",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheStoreNotesTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<5;++Mode)
    {
        FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
        auto Policy=FVaRestCachePolicy::MemoryAndDisk(); Policy.DefaultTtlSeconds=60; if (Mode==1) Policy.MemoryBytes=0;
        Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy);
        if (Mode==2) Rig.Client.SetSecretValue(TEXT("snapshot"),TEXT("secret-response"));
        Rig.Fake->Enqueue(FVaRestFakeResponse::Manual()); auto A=MakeOutcome<FString>(); auto H=Observe(Rig.Client.Get<FString>(TEXT("/notes")),A).Send();
        if (Mode==4) Rig.Client.SetSecretValue(TEXT("applied"),TEXT("secret-response"));
        if (!TestTrue(TEXT("lookup hands off to held wire"),PumpUntil([&Rig] { return Rig.Fake->NumCalls()==1; },5,true)) || !TestEqual(TEXT("wire held"),Rig.Fake->NumCalls(),1)) return false;
        if (Mode==2 || Mode==4) Rig.Client.ClearSecretValues();
        if (Mode==3) Rig.Client.SetSecretValue(TEXT("late"),TEXT("secret-response"));
        Rig.Fake->Complete(0,Response(200,TEXT("secret-response")));
        if (!TestTrue(TEXT("live result"),Rig.Wait(A))) return false;
        const auto AtCompletion=Trace.Recorder->For(H.GetId());
        const int32 Stored=Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheStored);
        TestEqual(TEXT("CacheStored means synchronous memory retention"),Stored,Mode==1 ? 0 : 1);
        bool CompletedSeen=false;
        for (const auto& Event : AtCompletion)
        {
            if (Event.Kind==EVaRestTraceKind::Completed) CompletedSeen=true;
            if (Event.Kind==EVaRestTraceKind::Note && Event.Payload.Get<FVaRestTraceNote>().Kind==EVaRestTraceNoteKind::CacheStored)
            {
                TestFalse(TEXT("stored note precedes Completed"),CompletedSeen);
                TestEqual(TEXT("note encoded bytes"),Event.Payload.Get<FVaRestTraceNote>().Bytes,int64(15));
            }
        }
        TestTrue(TEXT("completion observed"),CompletedSeen);
        if (!TestTrue(TEXT("disk put handback"),Disk.Drain())) return false;
        TestEqual(TEXT("best effort disk has no late notes"),Notes(*Trace.Recorder,H.GetId(),EVaRestTraceNoteKind::CacheStored),Stored);
        FClientAccess::State(Rig.Client)->GetMemoryCache().Clear();
        Rig.Fake->Enqueue(Response(200,TEXT("safe-wire"))); auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/notes")),B).Send();
        if (!TestTrue(TEXT("cold read handback"),Disk.Drain()) || !TestTrue(TEXT("cold result"),Rig.Wait(B))) return false;
        TestEqual(TEXT("disk-only safe control, snapshot/current secrets refused"),B->Response.bFromCache,Mode<2);
        TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheInvalidationTest,"VaRest.Http.Cache.NoStoreInvalidationAndLastModified",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheInvalidationTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (bool NotModified : {false,true})
    {
        FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
        Rig.Client.WithCache(FVaRestCachePolicy::MemoryAndDisk()).WithStorageDirectories(Disk.Root,Disk.Root);
        auto First=Response(200,TEXT("original"),TEXT("max-age=0")); First.Headers.Remove(TEXT("ETag")); First.Headers.Set(TEXT("Last-Modified"),TEXT("Wed, 21 Oct 2015 07:28:00 GMT"));
        Rig.Fake->Enqueue(MoveTemp(First)); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/remove")),A).Send();
        if (!TestTrue(TEXT("seed lookup"),Disk.Drain()) || !TestTrue(TEXT("seed"),Rig.Wait(A)) || !TestTrue(TEXT("seed disk"),Disk.Drain())) return false;
        Rig.Fake->Enqueue(Response(NotModified ? 304 : 200,TEXT(""),TEXT("no-store")));
        auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/remove")),B).Send();
        if (!TestTrue(TEXT("no-store response"),Rig.Wait(B)) || !TestEqual(TEXT("two calls"),Rig.Fake->NumCalls(),2)) return false;
        TestEqual(TEXT("Last-Modified validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-Modified-Since")),FString(TEXT("Wed, 21 Oct 2015 07:28:00 GMT")));
        TestEqual(TEXT("304 may satisfy current captured bytes"),B->Response.bFromCache,NotModified);
        if (!TestTrue(TEXT("invalidation durable"),Disk.Drain())) return false;
        TestEqual(TEXT("memory removed"),FClientAccess::State(Rig.Client)->GetMemoryCache().Num(),0);
        Rig.Fake->Enqueue(Response(200,TEXT("replacement"))); auto C=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/remove")),C).Send();
        if (!TestTrue(TEXT("cold miss"),Disk.Drain()) || !TestTrue(TEXT("new wire"),Rig.Wait(C))) return false;
        TestFalse(TEXT("disk also removed"),C->Response.bFromCache); TestEqual(TEXT("new call required"),Rig.Fake->NumCalls(),3);
        TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheRetainedHeadersTest,"VaRest.Http.Cache.RetainedHeaders",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheRetainedHeadersTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (bool Head : {false,true})
    {
        FTestRig Rig; FCleanup Cleanup(Rig);
        Rig.Client.WithCache(FVaRestCachePolicy::Memory()); Rig.Client.SetSessionHeader(TEXT("X-Tenant-Session"),TEXT("private"));
        Rig.Client.WithRedactedKeys({TEXT("X-Custom-Private")});
        auto First=Response(200,Head ? TEXT("") : TEXT("encoded"),TEXT("max-age=60"));
        First.Headers.Set(TEXT("Content-Length"),TEXT("7123")); First.Headers.Set(TEXT("Connection"),TEXT("X-Hop"));
        First.Headers.Set(TEXT("X-Hop"),TEXT("hop")); First.Headers.Set(TEXT("Transfer-Encoding"),TEXT("chunked"));
        First.Headers.Set(TEXT("Authorization"),TEXT("response-auth")); First.Headers.Set(TEXT("X-Tenant-Session"),TEXT("response-session"));
        First.Headers.Set(TEXT("X-Custom-Private"),TEXT("response-custom"));
        Rig.Fake->Enqueue(MoveTemp(First)); auto A=MakeOutcome<void>();
        Observe(Head ? Rig.Client.Head<void>(TEXT("/headers")) : Rig.Client.Get<void>(TEXT("/headers")),A).Send();
        if (!TestTrue(TEXT("original response"),Rig.Wait(A))) return false;
        TestEqual(TEXT("wire headers unchanged"),A->Response.Headers.Get(TEXT("Content-Length")),FString(TEXT("7123")));
        TestTrue(TEXT("wire response auth remains caller-visible"),A->Response.Headers.Contains(TEXT("Authorization")));
        auto B=MakeOutcome<void>(); Observe(Head ? Rig.Client.Head<void>(TEXT("/headers")) : Rig.Client.Get<void>(TEXT("/headers")),B).Send();
        if (!TestTrue(TEXT("cached response"),Rig.Wait(B))) return false;
        TestTrue(TEXT("actual cache hit"),B->Response.bFromCache);
        TestEqual(TEXT("retained GET actual bytes; HEAD representation length"),B->Response.Headers.Get(TEXT("Content-Length")),FString(Head ? TEXT("7123") : TEXT("7")));
        for (const TCHAR* Name : {TEXT("Connection"),TEXT("X-Hop"),TEXT("Transfer-Encoding"),TEXT("Authorization"),TEXT("X-Tenant-Session"),TEXT("X-Custom-Private")})
            TestFalse(FString::Printf(TEXT("retained header excluded: %s"),Name),B->Response.Headers.Contains(Name));
        Rig.Clock->Advance(60);
        auto Refresh=Response(304,TEXT(""),TEXT("max-age=60")); Refresh.Headers.Set(TEXT("X-Tenant-Session"),TEXT("new-session")); Refresh.Headers.Set(TEXT("X-Custom-Private"),TEXT("new-custom"));
        Rig.Fake->Enqueue(MoveTemp(Refresh)); auto C=MakeOutcome<void>(); Observe(Head ? Rig.Client.Head<void>(TEXT("/headers")) : Rig.Client.Get<void>(TEXT("/headers")),C).Send();
        if (!TestTrue(TEXT("revalidation"),Rig.Wait(C))) return false;
        TestTrue(TEXT("304 representation"),C->Response.bFromCache);
        TestFalse(TEXT("304 cannot reintroduce session response header"),C->Response.Headers.Contains(TEXT("X-Tenant-Session")));
        TestFalse(TEXT("304 cannot reintroduce custom private response header"),C->Response.Headers.Contains(TEXT("X-Custom-Private")));
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    FTestRig Rig; FCleanup Cleanup(Rig);
    Rig.Client.WithCache(FVaRestCachePolicy::Memory()).WithRedactedKeys({TEXT("ETag"),TEXT("Last-Modified")});
    auto First=Response(200,TEXT("bytes"),TEXT("max-age=0")); First.Headers.Set(TEXT("Last-Modified"),TEXT("Wed, 21 Oct 2015 07:28:00 GMT"));
    Rig.Fake->Enqueue(MoveTemp(First)); auto A=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/protected-validator")),A).Send();
    if (!TestTrue(TEXT("validator seed"),Rig.Wait(A))) return false;
    Rig.Fake->Enqueue(Response()); auto B=MakeOutcome<void>(); Observe(Rig.Client.Get<void>(TEXT("/protected-validator")),B).Send();
    if (!TestTrue(TEXT("validator second"),Rig.Wait(B)) || !TestEqual(TEXT("validator wire calls"),Rig.Fake->NumCalls(),2)) return false;
    TestFalse(TEXT("protected ETag cannot survive metadata"),Rig.Fake->GetCall(1).Request.Headers.Contains(TEXT("If-None-Match")));
    TestFalse(TEXT("protected Last-Modified cannot survive metadata"),Rig.Fake->GetCall(1).Request.Headers.Contains(TEXT("If-Modified-Since")));
    TestTrue(TEXT("validator drain"),Rig.Drain());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheFallbackTest,"VaRest.Http.Cache.ProcessFallbackIsMiss",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheFallbackTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig);
    auto Invalid=FDiskCache::Open(FPaths::Combine(Disk.Root,FString::ChrN(5000,TEXT('x'))),64*1024*1024);
    TestTrue(TEXT("actual bounded control fallback"),Invalid->IsQuarantined());
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk());
    const auto Launched=PersistenceCounters().Launched.load();
    Rig.Fake->Enqueue(Response(200,TEXT("fallback-wire"))); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/fallback")),A).Send();
    TestFalse(TEXT("fallback noninline"),A->IsDone()); if (!TestTrue(TEXT("fallback response"),Rig.Wait(A))) return false;
    TestEqual(TEXT("fallback successful wire"),A->SuccessCalls.load(),1); TestFalse(TEXT("no disk bytes reused"),A->Response.bFromCache);
    TestEqual(TEXT("no disk work or retries under fallback"),PersistenceCounters().Launched.load(),Launched);
    return TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheForceValidationTest,"VaRest.Http.Cache.RequestValidationAndProbeBypass",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheForceValidationTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (const TCHAR* Control : {TEXT("no-cache"),TEXT("max-age=0"),TEXT("max-age=\"0\""),TEXT(" MAX-AGE = \"0\" ")}) for (bool bSessionOverlay : {false,true})
    {
        FTestRig Rig; FCleanup Cleanup(Rig); auto Policy=FVaRestCachePolicy::Memory(); Policy.bServeStaleOnError=true;
        if (bSessionOverlay) Rig.Client.SetSessionHeader(TEXT("Cache-Control"),TEXT("max-age=60"));
        Rig.Client.WithCache(Policy); Rig.Fake->Enqueue(Response()); Rig.Fake->Enqueue(Response(304,TEXT("")));
        for (int32 Index=0;Index<2;++Index)
        {
            auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/validation")).Header(TEXT("Cache-Control"),Control),A).Send();
            if (!TestTrue(TEXT("forced validation completes"),Rig.Wait(A))) return false;
        }
        TestEqual(TEXT("fresh bytes require wire validation"),Rig.Fake->NumCalls(),2);
        if (Rig.Fake->NumCalls()==2)
            TestEqual(TEXT("request directive sends actual validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
        Rig.Connectivity->ReportOffline(); auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/validation")).Header(TEXT("Cache-Control"),Control),B).Send();
        if (!TestTrue(TEXT("forced offline validation"),Rig.Wait(B))) return false;
        TestEqual(TEXT("fresh/stale forbidden by request directive offline"),B->Error.Kind,EVaRestErrorKind::Offline);
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithCache(FVaRestCachePolicy::Memory());
    Rig.Fake->Enqueue(Response(200,TEXT(""))); auto Seed=MakeOutcome<void>(); Observe(Rig.Client.Head<void>(TEXT("/health")).NoAuth(),Seed).Send();
    if (!TestTrue(TEXT("health representation seeded"),Rig.Wait(Seed))) return false;
    const auto State=FClientAccess::State(Rig.Client); const int64 Lookups=State->GetCounters().CacheLookups.load();
    Rig.Client.WithHealthUrl(TEXT("https://api.test/health")); Rig.Connectivity->ReportOffline();
    Rig.Fake->Enqueue(Response(200,TEXT(""))); Rig.Clock->Advance(10);
    if (!TestTrue(TEXT("health probe drains"),Rig.Drain())) return false;
    TestEqual(TEXT("probe bypasses fresh HEAD cache and offline refusal"),Rig.Fake->NumCalls(),2);
    TestEqual(TEXT("probe no cache lookup"),State->GetCounters().CacheLookups.load(),Lookups);
    TestTrue(TEXT("physical probe observes online"),Rig.Connectivity->IsOnline());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheSessionHeadersTest,"VaRest.Http.Cache.SessionHeaders",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheSessionHeadersTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    const TPair<FString,FString> Headers[]={
        {TEXT("Range"),TEXT("bytes=0-1")}, {TEXT("If-None-Match"),TEXT("caller")},
        {TEXT("If-Modified-Since"),TEXT("caller")}, {TEXT("If-Range"),TEXT("caller")},
        {TEXT("Cache-Control"),TEXT("no-store")}, {TEXT("Cache-Control"),TEXT("max-age=60")}};
    for (int32 Mode=0;Mode<6;++Mode) for (bool bNoAuth : {false,true})
    {
        FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithCache(FVaRestCachePolicy::Memory());
        const auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
        Rig.Client.SetSessionHeader(Headers[Mode].Key,Headers[Mode].Value);
        // The last row preserves caller no-store even when the applied session value overwrites it.
        const bool bEligible=bNoAuth && Mode!=5;
        for (int32 Index=0;Index<2;++Index)
        {
            if (!bEligible || Index==0) Rig.Fake->Enqueue(Response());
            auto A=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/session"));
            if (bNoAuth) Request=MoveTemp(Request).NoAuth();
            if (Mode==5) Request=MoveTemp(Request).Header(TEXT("Cache-Control"),TEXT("no-store"));
            Observe(MoveTemp(Request),A).Send();
            if (!TestTrue(TEXT("session row completes"),Rig.Wait(A))) return false;
            TestEqual(TEXT("Resolve pending reflects known eligibility"),Capture->bPendingAtEntry,bEligible);
            TestEqual(TEXT("session row provenance"),A->Response.bFromCache,bEligible && Index==1);
        }
        const auto& Counters=FClientAccess::State(Rig.Client)->GetCounters();
        TestEqual(TEXT("known session bypass has no lookup"),Counters.CacheLookups.load(),int64(bEligible ? 2 : 0));
        TestEqual(TEXT("only NoAuth control hits"),Counters.CacheHits.load(),int64(bEligible ? 1 : 0));
        if (!TestEqual(TEXT("wire count"),Rig.Fake->NumCalls(),bEligible ? 1 : 2)) return false;
        TestEqual(TEXT("actual session overlay matches AuthApply"),Rig.Fake->GetCall(0).Request.Headers.Get(Headers[Mode].Key),
            bNoAuth ? (Mode==5 ? FString(TEXT("no-store")) : FString()) : Headers[Mode].Value);
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    for (const TCHAR* Control : {TEXT("no-cache"),TEXT("max-age=0"),TEXT("max-age=\"0\""),TEXT(" MAX-AGE = \"0\" ")}) for (bool bNoAuth : {false,true})
    {
        FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithCache(FVaRestCachePolicy::Memory());
        // Keep exactly the same session header/key on seed and repeat: a key change cannot mask a fresh hit.
        Rig.Client.SetSessionHeader(TEXT("Cache-Control"),Control); Rig.Fake->Enqueue(Response());
        if (!bNoAuth) Rig.Fake->Enqueue(Response(304,TEXT("")));
        for (int32 Index=0;Index<2;++Index)
        {
            auto A=MakeOutcome<FString>(); auto Request=Rig.Client.Get<FString>(TEXT("/session-validation"));
            if (bNoAuth) Request=MoveTemp(Request).NoAuth();
            Observe(MoveTemp(Request),A).Send(); if (!TestTrue(TEXT("session validation completes"),Rig.Wait(A))) return false;
            TestEqual(TEXT("repeat returns representation"),A->Response.bFromCache,Index==1);
        }
        if (!TestEqual(TEXT("session validation forces wire; NoAuth hits fresh"),Rig.Fake->NumCalls(),bNoAuth ? 1 : 2)) return false;
        if (!bNoAuth) TestEqual(TEXT("session validation carries validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheInherited304PolicyTest,"VaRest.Http.Cache.Inherited304Policy",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheInherited304PolicyTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (int32 Mode=0;Mode<9;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig); auto Policy=FVaRestCachePolicy::Memory();
        Policy.DefaultTtlSeconds=60; Policy.bServeStaleOnError=true; Rig.Client.WithCache(Policy);
        if (Mode<6) Rig.Client.WithRedactedKeys({Mode==3 ? TEXT("Age") : TEXT("Cache-Control")});
        auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
        auto Seed=Response(200,TEXT("policy-bytes"),(Mode==5 || Mode==6) ? TEXT("max-age=0") : Mode==0 ? TEXT("no-cache") : Mode==1 ? TEXT("max-age=0,must-revalidate") : Mode==2 ? TEXT("max-age=1") : TEXT("max-age=60"));
        if (Mode==3) Seed.Headers.Set(TEXT("Age"),TEXT("120"));
        Rig.Fake->Enqueue(MoveTemp(Seed)); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/inherited-policy")),A).Send();
        auto FirstEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("seed exchange"),FirstEx.IsValid())) return false;
        if (!TestTrue(TEXT("policy seed"),Rig.Wait(A))) return false;
        const FString Key=Internals(*FirstEx).LookupKey;
        if (Mode==2) Rig.Clock->Advance(1);
        if (Mode==4 || Mode>=7) Rig.Clock->Advance(60);
        auto Modified=Response(304,TEXT("")); Modified.Headers.Remove(TEXT("Cache-Control"));
        if (Mode>=7)
        {
            Modified.Headers.Set(TEXT("Cache-Control"),TEXT("max-age=60"));
            Modified.Headers.Set(TEXT("Date"),Mode==7 ? FString(TEXT("invalid")) : FDateTime::UtcNow().ToHttpDate());
        }
        if (Mode==5) Modified.Headers.Set(TEXT("Cache-Control"),TEXT("max-age=60"));
        if (Mode==6) Modified.Headers.Set(TEXT("Cache-Control"),TEXT("public"));
        if (Mode==4)
        {
            // The filtered max-age equals the client default; numerical equality cannot prove provenance.
            const auto Date=FDateTime::UtcNow(); Modified.Headers.Set(TEXT("Date"),Date.ToHttpDate());
            Modified.Headers.Set(TEXT("Expires"),(Date+FTimespan::FromHours(1)).ToHttpDate());
        }
        Rig.Fake->Enqueue(MoveTemp(Modified)); auto B=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/inherited-policy")),B).Send();
        auto SecondEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("304 exchange"),SecondEx.IsValid())) return false;
        if (!TestTrue(TEXT("captured304 response"),Rig.Wait(B)) || !TestEqual(TEXT("conditional wire"),Rig.Fake->NumCalls(),2)) return false;
        TestTrue(TEXT("304 still satisfies current bytes"),B->Response.bFromCache);
        if (!TestTrue(TEXT("304 body"),B->Value.IsSet())) return false;
        TestEqual(TEXT("captured body unchanged"),B->Value.GetValue(),FString(TEXT("policy-bytes")));
        if (Mode<6) TestFalse(TEXT("protected policy header stays omitted"),B->Response.Headers.Contains(Mode==3 ? TEXT("Age") : TEXT("Cache-Control")));
        TestEqual(TEXT("unchanged key"),Internals(*SecondEx).LookupKey,Key);
        if (Mode==1) Rig.Connectivity->ReportOffline();
        if (Mode==2) Rig.Clock->Advance(1);
        Rig.Fake->Enqueue(Response(200,TEXT("next-own-wire")));
        auto C=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/inherited-policy")),C).Send();
        if (!TestTrue(TEXT("following request"),Rig.Wait(C))) return false;
        TestEqual(TEXT("only explicit valid fresh policy permits hit"),C->Response.bFromCache,Mode==8);
        if (Mode==1) TestEqual(TEXT("inherited must-revalidate forbids offline stale"),C->Error.Kind,EVaRestErrorKind::Offline);
        else
        {
            TestEqual(TEXT("inherited restriction or valid-date control wire count"),Rig.Fake->NumCalls(),Mode==8 ? 2 : 3);
            if (!TestTrue(TEXT("following wire body"),C->Value.IsSet())) return false;
            TestEqual(TEXT("following response owns new bytes"),C->Value.GetValue(),FString(Mode==8 ? TEXT("policy-bytes") : TEXT("next-own-wire")));
        }
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheRaw304NoStoreTest,"VaRest.Http.Cache.Raw304NoStore",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheRaw304NoStoreTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FScopedCacheControls Controls; FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
    auto Policy=FVaRestCachePolicy::MemoryAndDisk(); Policy.DefaultTtlSeconds=60;
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy);
    auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
    const auto State=FClientAccess::State(Rig.Client);
    Rig.Fake->Enqueue(Response(200,TEXT("durable-original"),TEXT("max-age=0")));
    auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/raw304")),A).Send();
    auto SeedEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("seed exchange"),SeedEx.IsValid())) return false;
    if (!TestTrue(TEXT("seed lookup"),Disk.Drain()) || !TestTrue(TEXT("seed response"),Rig.Wait(A)) || !TestTrue(TEXT("seed durable"),Disk.Drain())) return false;
    const FString Key=Internals(*SeedEx).LookupKey,Identity=Internals(*SeedEx).LookupIdentity;
    TestTrue(TEXT("seed memory retained"),State->GetMemoryCache().Find(Key).IsValid());
    State->GetMemoryCache().Clear();
    auto Modified=Response(304,TEXT(""),TEXT("no-store")); Modified.Headers.Set(TEXT("Connection"),TEXT("Cache-Control"));
    Rig.Fake->Enqueue(MoveTemp(Modified)); auto B=MakeOutcome<FString>(); auto BHandle=Observe(Rig.Client.Get<FString>(TEXT("/raw304")),B).Send();
    if (!TestTrue(TEXT("actual persisted seed read"),Disk.Drain()) || !TestTrue(TEXT("raw304 response"),Rig.Wait(B))) return false;
    TestTrue(TEXT("raw304 returns captured disk bytes"),B->Response.bFromCache);
    TestEqual(TEXT("current304 keeps revalidated note"),Notes(*Trace.Recorder,BHandle.GetId(),EVaRestTraceNoteKind::CacheRevalidated),1);
    if (!TestTrue(TEXT("captured bytes"),B->Value.IsSet())) return false;
    TestEqual(TEXT("captured original"),B->Value.GetValue(),FString(TEXT("durable-original")));
    TestFalse(TEXT("hop policy not returned"),B->Response.Headers.Contains(TEXT("Cache-Control")));
    if (!TestEqual(TEXT("conditional call count"),Rig.Fake->NumCalls(),2)) return false;
    TestEqual(TEXT("actual disk candidate supplies validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
    if (!TestTrue(TEXT("invalidation durable"),Disk.Drain())) return false;
    TestFalse(TEXT("raw304 no-store invalidates memory"),State->GetMemoryCache().Find(Key).IsValid());
    State->GetMemoryCache().Clear();
    FScopedPersistenceHooks Hooks(Directory(Rig)); auto Barrier=MakeShared<FPersistenceBarrier,ESPMode::ThreadSafe>(); Hooks.Hooks->BeforeRead=Barrier;
    ON_SCOPE_EXIT { Barrier->Released=true; Disk.Drain(); Rig.Client.CancelAll(); Rig.Drain(); };
    Rig.Fake->Enqueue(Response(200,TEXT("cold-own-wire")));
    auto C=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/raw304")),C).Send();
    auto ColdEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("cold exchange"),ColdEx.IsValid())) return false;
    if (!TestTrue(TEXT("cold disk lookup really held"),PumpUntil([Barrier] { return Barrier->Entered.load(); }))) return false;
    TestFalse(TEXT("cold lookup is not inline"),C->IsDone()); Barrier->Released=true;
    if (!TestTrue(TEXT("cold read handoff"),Disk.Drain()) || !TestTrue(TEXT("cold request result"),Rig.Wait(C))) return false;
    TestEqual(TEXT("same cold key"),Internals(*ColdEx).LookupKey,Key); TestEqual(TEXT("same cold identity"),Internals(*ColdEx).LookupIdentity,Identity);
    TestFalse(TEXT("raw304 no-store invalidates disk"),C->Response.bFromCache);
    if (!TestTrue(TEXT("cold own bytes"),C->Value.IsSet())) return false;
    TestEqual(TEXT("own wire after cold miss"),C->Value.GetValue(),FString(TEXT("cold-own-wire")));
    TestEqual(TEXT("third physical call"),Rig.Fake->NumCalls(),3);
    TestFalse(TEXT("owned gate did not expire"),Barrier->TimedOut.load());
    return TestTrue(TEXT("drain"),Disk.Drain() && Rig.Drain());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheAgeAcross304Test,"VaRest.Http.Cache.AgeAcross304",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheAgeAcross304Test::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    // Malformed alone, either ordering of mixed duplicate Age, and valid explicit replacement.
    for (int32 Mode=0;Mode<4;++Mode)
    {
        FTestRig Rig; FCleanup Cleanup(Rig); FScopedTraceRecorder Trace;
        auto Policy=FVaRestCachePolicy::Memory(); Policy.DefaultTtlSeconds=60; Rig.Client.WithCache(Policy);
        auto Capture=MakeShared<FCapture,ESPMode::ThreadSafe>(); Rig.Client.Use(Capture,EVaRestStageSlot::Outer);
        const auto State=FClientAccess::State(Rig.Client);
        auto Seed=Response(200,TEXT("aged-original")); Seed.Headers.Set(TEXT("Age"),TEXT("120"));
        Rig.Fake->Enqueue(MoveTemp(Seed)); auto A=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/age-chain")),A).Send();
        auto SeedEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("seed exchange"),SeedEx.IsValid()) || !TestTrue(TEXT("seed completes"),Rig.Wait(A))) return false;
        const FString Key=Internals(*SeedEx).LookupKey;
        auto Stored=State->GetMemoryCache().Find(Key); if (!TestTrue(TEXT("actual seed retained"),Stored.IsValid())) return false;
        TestEqual(TEXT("seed lifetime"),Stored->Metadata.Lifetime,60.0); TestEqual(TEXT("seed age floor"),Stored->Metadata.InitialAge,120.0);
        auto First304=Response(304,TEXT("")); First304.Headers.Set(TEXT("Date"),FDateTime::UtcNow().ToHttpDate());
        First304.Headers.Add(TEXT("Age"),Mode==1 || Mode==3 ? TEXT("0") : TEXT("invalid"));
        if (Mode==1 || Mode==2) First304.Headers.Add(TEXT("Age"),Mode==1 ? TEXT("invalid") : TEXT("0"));
        Rig.Fake->Enqueue(MoveTemp(First304)); auto B=MakeOutcome<FString>(); auto BHandle=Observe(Rig.Client.Get<FString>(TEXT("/age-chain")),B).Send();
        auto FirstEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("first304 exchange"),FirstEx.IsValid()) || !TestTrue(TEXT("first304 completes"),Rig.Wait(B))) return false;
        TestEqual(TEXT("first304 same key"),Internals(*FirstEx).LookupKey,Key);
        if (!TestEqual(TEXT("first304 actually dispatched"),Rig.Fake->NumCalls(),2)) return false;
        TestEqual(TEXT("first304 validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
        TestTrue(TEXT("first304 captured provenance"),B->Response.bFromCache);
        if (!TestTrue(TEXT("first304 captured value"),B->Value.IsSet())) return false;
        TestEqual(TEXT("first304 captured bytes"),B->Value.GetValue(),FString(TEXT("aged-original")));
        TestEqual(TEXT("first304 captured note"),Notes(*Trace.Recorder,BHandle.GetId(),EVaRestTraceNoteKind::CacheRevalidated),1);
        Stored=State->GetMemoryCache().Find(Key); if (!TestTrue(TEXT("first304 metadata retained"),Stored.IsValid())) return false;
        TestEqual(TEXT("malformed Age immediately stale"),Stored->Metadata.Lifetime,Mode==3 ? 60.0 : 0.0);
        TestEqual(TEXT("only valid explicit Age replaces inherited floor"),Stored->Metadata.InitialAge>=120.0,Mode!=3);
        if (Mode!=3)
        {
            Rig.Fake->Enqueue(Response(304,TEXT(""))); auto C=MakeOutcome<FString>(); auto CHandle=Observe(Rig.Client.Get<FString>(TEXT("/age-chain")),C).Send();
            auto SecondEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("second304 exchange"),SecondEx.IsValid()) || !TestTrue(TEXT("second304 completes"),Rig.Wait(C))) return false;
            TestEqual(TEXT("second304 same key"),Internals(*SecondEx).LookupKey,Key);
            if (!TestEqual(TEXT("second304 actually dispatched"),Rig.Fake->NumCalls(),3)) return false;
            TestEqual(TEXT("second304 validator"),Rig.Fake->GetCall(2).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
            TestTrue(TEXT("second304 captured provenance"),C->Response.bFromCache);
            if (!TestTrue(TEXT("second304 captured value"),C->Value.IsSet())) return false;
            TestEqual(TEXT("second304 captured bytes"),C->Value.GetValue(),FString(TEXT("aged-original")));
            TestEqual(TEXT("second304 captured note"),Notes(*Trace.Recorder,CHandle.GetId(),EVaRestTraceNoteKind::CacheRevalidated),1);
            Stored=State->GetMemoryCache().Find(Key); if (!TestTrue(TEXT("second304 metadata retained"),Stored.IsValid())) return false;
            TestEqual(TEXT("second304 restores lifetime"),Stored->Metadata.Lifetime,60.0);
            TestTrue(TEXT("second304 preserves inherited floor"),Stored->Metadata.InitialAge>=120.0);
            Rig.Fake->Enqueue(Response(200,TEXT("age-own-wire")));
        }
        auto D=MakeOutcome<FString>(); Observe(Rig.Client.Get<FString>(TEXT("/age-chain")),D).Send();
        auto LastEx=Capture->Seen.Pin(); if (!TestTrue(TEXT("last exchange"),LastEx.IsValid()) || !TestTrue(TEXT("last completes"),Rig.Wait(D))) return false;
        TestEqual(TEXT("last same key"),Internals(*LastEx).LookupKey,Key);
        TestEqual(TEXT("only valid Age permits fresh provenance"),D->Response.bFromCache,Mode==3);
        TestEqual(TEXT("invalid Age chain needs own wire"),Rig.Fake->NumCalls(),Mode==3 ? 2 : 4);
        if (!TestTrue(TEXT("last value"),D->Value.IsSet())) return false;
        TestEqual(TEXT("invalid Age chain returns own bytes"),D->Value.GetValue(),FString(Mode==3 ? TEXT("aged-original") : TEXT("age-own-wire")));
        TestTrue(TEXT("drain"),Rig.Drain());
    }
    return true;
}


namespace VaRest::Http::CacheTestPrivate
{
    class FScopedAccountAuth final : public IVaRestAuth
    {
    public:
        FName Name=TEXT("CacheAccount"),Contract;
        FString Credential=TEXT("credential-A"),Account=TEXT("subject-1");
        virtual FName GetAuthName() const override { return Name; }
        virtual FName GetIdentityContractName() const override { return Contract; }
        virtual bool GetIdentity(const FVaRestSessionData&,FString& Out) const override { Out=Account; return true; }
        virtual bool Apply(FVaRestAuthTarget& Target) const override
        { Target.Headers.Set(TEXT("Authorization"),Credential); return true; }
    };
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheProviderNamespaceTest,"VaRest.Http.Cache.ProviderNamespace",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheProviderNamespaceTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    // Replacement, same live instance/refresh, compatible contract, different contract/name, changed real account, NoAuth.
    for (bool bDisk : {false,true}) for (int32 Mode=0;Mode<7;++Mode)
    {
        AddInfo(FString::Printf(TEXT("provider disk=%d mode=%d"),bDisk,Mode));
        FScopedPersistenceTest Disk; FTestRig A,B; FCleanup CleanA(A),CleanB(B);
        auto AuthA=MakeShared<FScopedAccountAuth,ESPMode::ThreadSafe>();
        auto AuthB=MakeShared<FScopedAccountAuth,ESPMode::ThreadSafe>(); AuthB->Credential=TEXT("credential-B");
        if (Mode>=2 && Mode<=5) {AuthA->Contract=TEXT("contract-one");AuthB->Contract=TEXT("CONTRACT-ONE");}
        if (Mode==1) AuthB=AuthA;
        if (Mode==3) AuthB->Contract=TEXT("contract-two");
        if (Mode==4) AuthB->Name=TEXT("OtherProvider");
        if (Mode==5) AuthB->Account=TEXT("subject-2");
        const bool bHit=Mode==1 || Mode==2 || Mode==6;
        const auto Policy=bDisk?FVaRestCachePolicy::MemoryAndDisk():FVaRestCachePolicy::Memory();
        A.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy).WithAuth(AuthA);
        B.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy).WithAuth(AuthB);
        A.Fake->Enqueue(Response(200,TEXT("account-A")));
        auto First=MakeOutcome<FString>();auto Seed=A.Client.Get<FString>(TEXT("/namespace"));
        if (Mode==6) Seed=MoveTemp(Seed).NoAuth();
        Observe(MoveTemp(Seed),First).Send();
        if (!TestTrue(TEXT("seed complete"),A.Wait(First)) || !TestTrue(TEXT("seed durable"),Disk.Drain())) return false;
        if (Mode==1) AuthA->Credential=TEXT("credential-refreshed");
        auto& Next=bDisk?B:A; Next.Client.WithAuth(AuthB);
        if (Mode==6) Next.Client.SetSessionHeader(TEXT("X-Tenant"),TEXT("ignored-for-noauth"));
        if (!bHit) Next.Fake->Enqueue(Response(200,TEXT("account-B")));
        auto Second=MakeOutcome<FString>();auto Request=Next.Client.Get<FString>(TEXT("/namespace"));
        if (Mode==6) Request=MoveTemp(Request).NoAuth();
        Observe(MoveTemp(Request),Second).Send();
        if (!TestTrue(TEXT("replacement complete"),Next.Wait(Second))) return false;
        TestEqual(TEXT("provider compatibility alone controls cache sharing"),Second->Response.bFromCache,bHit);
        TestEqual(TEXT("incompatible provider must reach wire"),Next.Fake->NumCalls(),(bDisk?0:1)+(bHit?0:1));
        if (!TestTrue(TEXT("representation present"),Second->Value.IsSet())) return false;
        TestEqual(TEXT("no other account representation"),Second->Value.GetValue(),FString(bHit?TEXT("account-A"):TEXT("account-B")));
        if (!bHit && Next.Fake->NumCalls()>(bDisk?0:1))
            TestEqual(TEXT("new provider credentials applied"),Next.Fake->GetCall(bDisk?0:1).Request.Headers.Get(TEXT("Authorization")),AuthB->Credential);
        if (!TestTrue(TEXT("provider row drains"),Disk.Drain() && A.Drain() && B.Drain())) return false;
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheProviderLookupSnapshotTest,"VaRest.Http.Cache.ProviderLookupSnapshot",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheProviderLookupSnapshotTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    FScopedPersistenceTest Disk; FTestRig Rig; FCleanup Cleanup(Rig); FScopedPersistenceHooks Hooks(Disk.Root);
    auto AuthA=MakeShared<FScopedAccountAuth,ESPMode::ThreadSafe>();auto AuthB=MakeShared<FScopedAccountAuth,ESPMode::ThreadSafe>();AuthB->Credential=TEXT("credential-B");
    Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(FVaRestCachePolicy::MemoryAndDisk()).WithAuth(AuthA);
    Rig.Fake->Enqueue(Response(200,TEXT("account-A"),TEXT("max-age=0")));
    auto Seed=MakeOutcome<FString>();Observe(Rig.Client.Get<FString>(TEXT("/snapshot")),Seed).Send();
    if (!TestTrue(TEXT("seed"),Rig.Wait(Seed)) || !TestTrue(TEXT("seed persisted"),Disk.Drain())) return false;
    FClientAccess::State(Rig.Client)->GetMemoryCache().Clear();
    const auto Gate=MakeShared<FPersistenceBarrier,ESPMode::ThreadSafe>();Hooks.Hooks->BeforeRead=Gate;
    ON_SCOPE_EXIT {Gate->Released=true;Rig.Client.CancelAll();TestTrue(TEXT("snapshot unwind drains"),Rig.Drain());};
    auto Old=MakeOutcome<FString>();Rig.Fake->Enqueue(Response(304,TEXT("")));
    Observe(Rig.Client.Get<FString>(TEXT("/snapshot")),Old).Send();
    if (!TestTrue(TEXT("old A disk lookup held"),PumpUntil([Gate]{return Gate->Entered.load();}))) return false;
    Rig.Client.WithAuth(AuthB);Gate->Released=true;
    if (!TestTrue(TEXT("old snapshot completes"),Rig.Wait(Old)) || !TestTrue(TEXT("old write drains"),Disk.Drain())) return false;
    if (!TestEqual(TEXT("old captured provider validates"),Rig.Fake->NumCalls(),2)) return false;
    TestEqual(TEXT("old request keeps A credential"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("Authorization")),AuthA->Credential);
    TestEqual(TEXT("old request keeps A validator"),Rig.Fake->GetCall(1).Request.Headers.Get(TEXT("If-None-Match")),FString(TEXT("\"one\"")));
    Rig.Fake->Enqueue(Response(200,TEXT("account-B")));auto New=MakeOutcome<FString>();Observe(Rig.Client.Get<FString>(TEXT("/snapshot")),New).Send();
    if (!TestTrue(TEXT("new B request completes"),Rig.Wait(New))) return false;
    TestFalse(TEXT("A handback never relabeled as B"),New->Response.bFromCache);
    if (!TestEqual(TEXT("new B goes to wire"),Rig.Fake->NumCalls(),3)) return false;
    TestFalse(TEXT("B never receives A validator"),Rig.Fake->GetCall(2).Request.Headers.Contains(TEXT("If-None-Match")));
    TestEqual(TEXT("new B credential"),Rig.Fake->GetCall(2).Request.Headers.Get(TEXT("Authorization")),AuthB->Credential);
    return TestTrue(TEXT("snapshot final drain"),Rig.Drain());
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestCacheDirectiveTokensTest,"VaRest.Http.Cache.DirectiveTokens",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestCacheDirectiveTokensTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (const TCHAR* Control : {TEXT("extension=\"no-cache, max-age=0\""),TEXT("extension=\"escaped \\\" , no-cache, max-age=0\""),TEXT("max-age=60"),TEXT("max-age=0junk")})
    {
        FTestRig Rig;FCleanup Cleanup(Rig);Rig.Client.WithCache(FVaRestCachePolicy::Memory());Rig.Fake->Enqueue(Response());
        for (int32 Index=0;Index<2;++Index)
        {
            auto Result=MakeOutcome<FString>();Observe(Rig.Client.Get<FString>(TEXT("/extension")).Header(TEXT("Cache-Control"),Control),Result).Send();
            if (!TestTrue(TEXT("extension request completes"),Rig.Wait(Result))) return false;
            TestEqual(TEXT("only actual zero/no-cache directives force validation"),Result->Response.bFromCache,Index==1);
        }
        TestEqual(TEXT("extension does not dispatch validation"),Rig.Fake->NumCalls(),1);
        TestTrue(TEXT("extension drain"),Rig.Drain());
    }
    return true;
}

#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVaRestLateValidatorTest,"VaRest.Http.Cache.LateValidator",
 EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)
bool FVaRestLateValidatorTest::RunTest(const FString& Parameters)
{
    using namespace VaRest::Http; using namespace VaRest::Http::Testing; using namespace VaRest::Http::CacheTestPrivate;
    for (bool bRemove : {false,true})
    {
        FScopedPersistenceTest Disk; FScopedCacheControls Controls;
        const auto Policy = FVaRestCachePolicy::MemoryAndDisk();
        {
            FTestRig Rig; FCleanup Cleanup(Rig); Rig.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy);
            const auto Read = [&Rig]
            {
                auto Result = MakeOutcome<FString>();
                Observe(Rig.Client.Get<FString>(TEXT("/version")),Result).Send();
                return Result;
            };
            Rig.Fake->Enqueue(Response(200,TEXT("first"),TEXT("max-age=0")));
            auto Seed = Read();
            if (!TestTrue(TEXT("seed"),Rig.Wait(Seed) && Disk.Drain())) return false;
            Rig.Fake->Enqueue(FVaRestFakeResponse::Manual());
            Rig.Fake->Enqueue(FVaRestFakeResponse::Manual());
            auto Later = Read(); auto Earlier = Read();
            if (!TestEqual(TEXT("two conditionals"),Rig.Fake->NumCalls(),3)) return false;
            TestTrue(TEXT("validator sent"),Rig.Fake->GetCall(1).Request.Headers.Contains(TEXT("If-None-Match")));
            Rig.Fake->Complete(2,Response(200,TEXT("second"),bRemove?TEXT("no-store"):TEXT("max-age=60")));
            if (!TestTrue(TEXT("new value"),Rig.Wait(Earlier) && Disk.Drain())) return false;
            Rig.Fake->Complete(1,Response(304,TEXT("")));
            if (!TestTrue(TEXT("old validation"),Rig.Wait(Later) && Disk.Drain())) return false;
            TestEqual(TEXT("memory reflects the newer decision"),FClientAccess::State(Rig.Client)->GetMemoryCache().Num(),bRemove?0:1);
            if (!bRemove)
            {
                auto Latest = Read();
                if (!TestTrue(TEXT("final read"),Rig.Wait(Latest) && Latest->Value.IsSet())) return false;
                TestEqual(TEXT("no stale resurrection"), Latest->Value.GetValue(),FString(TEXT("second")));
                TestEqual(TEXT("memory hit"), Rig.Fake->NumCalls(),3);
            }
            if (!TestTrue(TEXT("first client drained"),Rig.Drain() && Disk.Drain())) return false;
        }
        FTestRig Cold; FCleanup Cleanup(Cold);
        Cold.Client.WithStorageDirectories(Disk.Root,Disk.Root).WithCache(Policy);
        Cold.Fake->Enqueue(Response(200,TEXT("cold-wire")));
        auto Restored = MakeOutcome<FString>();
        Observe(Cold.Client.Get<FString>(TEXT("/version")),Restored).Send();
        if (!TestTrue(TEXT("reopen disk"),Cold.Wait(Restored) && Restored->Value.IsSet())) return false;
        TestEqual(TEXT("late validation cannot replace durable bytes"), Restored->Value.GetValue(),FString(bRemove?TEXT("cold-wire"):TEXT("second")));
        TestEqual(TEXT("durable generation or eviction survives"),Cold.Fake->NumCalls(),bRemove?1:0);
        if (!TestTrue(TEXT("cold client drained"),Cold.Drain() && Disk.Drain())) return false;
    }
    return true;
}
