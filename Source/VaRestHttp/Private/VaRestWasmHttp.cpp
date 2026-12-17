// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#if defined(__EMSCRIPTEN__)
#include "VaRestTransport.h"
#include "VaRestHttpTransportInternal.h"
#include "VaRestResponseStream.h"
#include "Containers/Ticker.h"
#include "HttpManager.h"
#include "HttpModule.h"
#include "Serialization/JsonSerializer.h"
#include <emscripten/emscripten.h>

namespace VaRest::Http::Wasm
{
class FAttempt final : public IVaRestTransportCall
{
	using E = EVaRestTransportFailure;
	int32 Id = 0;
	FVaRestTransportComplete Done;
	FVaRestTransportResult Result;
	TSharedRef<FVaRestTransportProbe> Probe;
	TSharedPtr<FResponseStream> Stream;

	void Release()
	{
		if (Id) MAIN_THREAD_EM_ASM({ globalThis.VaRestWeb.cancelAttempt($0); }, Id);
		Id = 0;
	}
	bool Finish(E Failure, FName Detail = NAME_None)
	{
		Release();
		Result.Failure = Failure;
		Result.FailureDetail = Detail;
		auto Callback = MoveTemp(Done);
		if (Callback) Callback(MoveTemp(Result));
		return false;
	}
public:
	FAttempt(FVaRestTransportComplete&& Callback, TSharedRef<FVaRestTransportProbe> InProbe)
		: Done(MoveTemp(Callback)), Probe(MoveTemp(InProbe)) {}
	~FAttempt() override { Release(); }
	void Cancel() override { Finish(E::Canceled); }
	bool Start(const FVaRestTransportRequest& R)
	{
		if (!FHttpModule::Get().IsHttpEnabled()) return Finish(E::Other, TEXT("HttpDisabled"));
		if (!FHttpModule::Get().GetHttpManager().IsDomainAllowed(DomainFilterInput(R.Url)))
			return Finish(E::Other, TEXT("DomainNotAllowed"));
		// Browser Fetch has no streamed upload or direct filesystem sink.
		if (!R.BodyFile.IsEmpty() || !R.BodySegments.IsEmpty() || !R.ResponseFile.IsEmpty())
			return Finish(E::Other, TEXT("BodyRejected"));
		FString Headers;
		auto Writer = TJsonWriterFactory<>::Create(&Headers);
		Writer->WriteArrayStart();
		for (const auto& Pair : R.Headers)
		{
			if (Pair.Key.Equals(TEXT("Cookie"), ESearchCase::IgnoreCase))
				return Finish(E::Other, TEXT("InvalidHeader"));
			Writer->WriteArrayStart();
			Writer->WriteValue(Pair.Key);
			Writer->WriteValue(Pair.Value);
			Writer->WriteArrayEnd();
		}
		Writer->WriteArrayEnd();
		if (!Writer->Close()) return Finish(E::Other, TEXT("InvalidHeader"));
		const auto Millis = [](float Seconds) { return FMath::CeilToInt(FMath::Clamp(Seconds, 0.f, 2147483.f) * 1000.f); };
		const int32 Limit = int32(FMath::Min<int64>(R.MaxBodyBytes > 0 ? R.MaxBodyBytes : 64 * 1024 * 1024, MAX_int32 - 1));
		Stream = R.Stream;
		Id = MAIN_THREAD_EM_ASM_INT({
			try {
				return globalThis.VaRestWeb.beginAttempt(UTF8ToString($0), UTF8ToString($1), JSON.parse(UTF8ToString($2)),
					new Uint8Array(HEAPU8.subarray(Number($3), Number($3) + $4)), $5, $6, $7, $8);
			} catch (e) { return 0; }
		}, TCHAR_TO_UTF8(*R.Url), TCHAR_TO_UTF8(*R.Verb), TCHAR_TO_UTF8(*Headers), R.Body.GetData(), R.Body.Num(),
			Limit, Millis(R.Timeout), Millis(R.ActivityTimeout), int32(Stream.IsValid()));
		if (!Id) return Finish(E::Other, TEXT("BodyRejected"));
		Result.EffectiveUrl = R.Url;
		Result.BytesUp = R.Body.Num();
		Probe->BytesSent.store(Result.BytesUp);
		return true;
	}
	bool Poll()
	{
		if (!Id) return false;
		int32 Sizes[3]{};
		const int32 State = MAIN_THREAD_EM_ASM_INT({
			const entry = globalThis.VaRestWeb.attempt($0);
			if (!entry) return -1;
			if (entry.part) {
				HEAP32[Number($1)/4] = entry.part.length;
				HEAP32[Number($1)/4+1] = entry.status;
				HEAP32[Number($1)/4+2] = entry.sse ? 1 : 0;
				return -4;
			}
			if (entry.state > 0) {
				HEAP32[Number($1)/4] = entry.data.length;
				HEAP32[Number($1)/4+1] = entry.meta.length;
			}
			return entry.state;
		}, Id, &Sizes[0]);
		if (!State) return true;
		if (State == -4)
		{
			if (!Stream || Sizes[0] <= 0 || Sizes[0] > 65536) return Finish(E::Other, TEXT("ResponseBodyRejected"));
			TArray<uint8> Part;
			Part.SetNumUninitialized(Sizes[0]);
			const int32 Copied = MAIN_THREAD_EM_ASM_INT({
				const part = globalThis.VaRestWeb.takePart($0);
				if (!part || part.length !== $2) return 0;
				HEAPU8.set(part, Number($1));
				return 1;
			}, Id, Part.GetData(), Sizes[0]);
			if (!Copied) return Finish(E::Connection);
			Stream->SetStatus(Sizes[1]);
			if (Sizes[2]) Stream->SetContentType(TEXTVIEW("text/event-stream"));
			if (!Stream->Write(Part.GetData(), Part.Num())) return Finish(E::Other, TEXT("ResponseBodyRejected"));
			Result.BytesDown = Stream->Num();
			Probe->BytesReceived.store(Result.BytesDown);
			return true;
		}
		if (State == -3) return Finish(E::Other, TEXT("ResponseTooLarge"));
		if (State == -2) return Finish(E::Timeout);
		if (State < 0) return Finish(E::Connection);
		Result.Body.Reserve(Sizes[0] + 1);
		Result.Body.SetNumUninitialized(Sizes[0]);
		TArray<uint8> Meta;
		Meta.SetNumZeroed(Sizes[1] + 1);
		MAIN_THREAD_EM_ASM({
			const entry = globalThis.VaRestWeb.attempt($0);
			HEAPU8.set(entry.data, Number($1));
			HEAPU8.set(entry.meta, Number($2));
		}, Id, Result.Body.GetData(), Meta.GetData());
		const FString Json(UTF8_TO_TCHAR(reinterpret_cast<const char*>(Meta.GetData())));
		TArray<TSharedPtr<FJsonValue>> Fields;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Fields)) return Finish(E::Other, TEXT("InvalidHeader"));
		for (auto& Field : Fields)
		{
			const auto& Pair = Field->AsArray();
			if (Pair.Num() != 2) return Finish(E::Other, TEXT("InvalidHeader"));
			Result.Headers.Add(Pair[0]->AsString(), Pair[1]->AsString());
		}
		Result.ContentType = Result.Headers.Get(TEXT("Content-Type"));
		Result.Status = State;
		Result.BytesDown += Sizes[0];
		Probe->BytesReceived.store(Result.BytesDown);
		Probe->DownloadTotal.store(Result.BytesDown);
		return Finish(E::None);
	}
};

class FTransport final : public IVaRestTransport
{
public:
	bool SupportsStreaming() const override { return true; }
	bool SendsBodyFor(FStringView Verb) const override { return IsBodyVerb(Verb); }
	TSharedRef<IVaRestTransportCall> Start(FVaRestTransportRequest&& R, FVaRestTransportComplete&& Callback) override
	{
		auto Attempt = MakeShared<FAttempt>(MoveTemp(Callback), R.Probe);
		if (Attempt->Start(R))
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Attempt](float) { return Attempt->Poll(); }));
		return Attempt;
	}
};
}

TSharedRef<IVaRestTransport> VaRest::Http::GetDefaultTransport()
{
	return MakeShared<Wasm::FTransport>();
}
#endif
