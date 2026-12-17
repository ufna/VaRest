// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestSimulation.h"
#if WITH_EDITOR
#include "Containers/Ticker.h"
#include "VaRestTransport.h"

namespace VaRest::Http::ConnectivityPrivate { void PollOverride(); }

namespace VaRest::Simulation
{
	static EVaRestSimulation Current = EVaRestSimulation::Normal;
	static uint32 Sequence = 0;

	EVaRestSimulation Get() { check(IsInGameThread()); return Current; }

	void Set(EVaRestSimulation Mode)
	{
		check(IsInGameThread());
		const bool Refresh = Mode == EVaRestSimulation::Offline || Current == EVaRestSimulation::Offline;
		Current = Mode;
		Sequence = 0;
		if (Refresh) Http::ConnectivityPrivate::PollOverride();
	}

	const TCHAR* Label(EVaRestSimulation Mode)
	{
		switch (Mode)
		{
		case EVaRestSimulation::Slow: return TEXT("HTTP +400 ms");
		case EVaRestSimulation::Loss: return TEXT("Drop each third HTTP attempt");
		case EVaRestSimulation::Busy: return TEXT("First attempt HTTP 503");
		case EVaRestSimulation::Offline: return TEXT("Offline");
		default: return TEXT("Network");
		}
	}

	class FDelayedCall final : public IVaRestTransportCall
	{
		TSharedPtr<IVaRestTransportCall> Inner;
		FVaRestTransportComplete Completion;
		bool bCanceled = false;
	public:
		explicit FDelayedCall(FVaRestTransportComplete&& In) : Completion(MoveTemp(In)) {}
		void Cancel() override
		{
			if (bCanceled) return;
			bCanceled = true;
			if (Inner) Inner->Cancel();
			else if (Completion) Resolve(EVaRestTransportFailure::Canceled);
		}
		void Resolve(EVaRestTransportFailure Failure, int32 Status = 0)
		{
			if (!Completion) return;
			FVaRestTransportResult Result;
			Result.Status = Status;
			Result.Failure = Failure;
			Result.FailureDetail = TEXT("VaRestSimulation");
			auto Callback = MoveTemp(Completion);
			Callback(MoveTemp(Result));
		}
		void Dispatch(IVaRestTransport& Base, FVaRestTransportRequest&& R, double Elapsed)
		{
			if (bCanceled) return;
			if (Get() == EVaRestSimulation::Offline) return Resolve(EVaRestTransportFailure::Connection);
			if (R.Timeout > 0)
			{
				if (Elapsed >= R.Timeout) return Resolve(EVaRestTransportFailure::Timeout);
				R.Timeout -= float(Elapsed);
			}
			Inner = Base.Start(MoveTemp(R), MoveTemp(Completion));
			if (bCanceled) Inner->Cancel();
		}
	};

	class FSimulatedTransport final : public IVaRestTransport
	{
		TSharedRef<IVaRestTransport> Base;
	public:
		explicit FSimulatedTransport(TSharedRef<IVaRestTransport> In) : Base(MoveTemp(In)) {}
		bool SupportsStreaming() const override { return Base->SupportsStreaming(); }
		bool SendsBodyFor(FStringView Verb) const override { return Base->SendsBodyFor(Verb); }
		TSharedRef<IVaRestTransportCall> Start(FVaRestTransportRequest&& R, FVaRestTransportComplete&& Done) override
		{
			using E = EVaRestSimulation;
			const E Mode = Get();
			if (Mode == E::Normal || (Mode == E::Busy && R.Attempt != 1) || (Mode == E::Loss && ++Sequence % 3 != 0))
				return Base->Start(MoveTemp(R), MoveTemp(Done));
			auto Call = MakeShared<FDelayedCall>(MoveTemp(Done));
			if (Mode == E::Slow)
			{
				const float Delay = R.Timeout > 0 ? FMath::Min(0.4f, R.Timeout) : 0.4f;
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
					[Call, Transport = Base, Request = MoveTemp(R), StartTime = FPlatformTime::Seconds()](float) mutable
					{
						Call->Dispatch(*Transport, MoveTemp(Request), FPlatformTime::Seconds() - StartTime);
						return false;
					}), Delay);
			}
			else if (Mode == E::Busy) Call->Resolve(EVaRestTransportFailure::None, 503);
			else Call->Resolve(Mode == E::Loss ? EVaRestTransportFailure::Timeout : EVaRestTransportFailure::Connection);
			return Call;
		}
	};

	TSharedRef<IVaRestTransport> Wrap(TSharedRef<IVaRestTransport> Base)
	{
		return MakeShared<FSimulatedTransport>(MoveTemp(Base));
	}
}
#endif
