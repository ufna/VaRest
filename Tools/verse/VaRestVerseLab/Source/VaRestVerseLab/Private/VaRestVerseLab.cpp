// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
// Standalone VNI experiment, intentionally absent from the UE5 plugin descriptor.
#include "Modules/ModuleManager.h"
#include "AutoRTFM.h"
#include "RelayOperations.h"
#include "VaRestConnectivity.h"
#include "Verse.h"
#include "VaRestVerseLab.VaRestLab.gen.h"
#include "VaRestVerseLab.VaRestLab.gen.ipp"

namespace VaRestVerseLabPrivate
{
	// A single explicitly opened local fixture. No credentials, account state or arbitrary URLs.
	TUniquePtr<FRelayOperations> Service;

	bool Allowed()
	{
		return IsInGameThread() && !AutoRTFM::IsTransactional();
	}

	FRelayOperations::FResult Read(int64 Ticket)
	{
		if (Allowed() && Service) return Service->Poll(Ticket);
		FRelayOperations::FResult Result;
		Result.State = FRelayOperations::EState::Unknown;
		return Result;
	}
}

namespace verse::VaRestLab
{
	using namespace VaRestVerseLabPrivate;
	int64 Echo(int64 Value) { return Value; }
	bool OpenSession()
	{
		if (!Allowed() || Service) return false;
		auto Client = FVaRestClient::Make(TEXT("http://127.0.0.1:18772"));
		if (!Client.IsValid()) return false;
		Client.WithConnectivity(FVaRestConnectivity::Make(FVaRestRealClock::Get()));
		Service = MakeUnique<FRelayOperations>(MoveTemp(Client));
		return true;
	}
	void CloseSession() { if (Allowed()) Service.Reset(); }
	int64 BeginProfile() { return Allowed() && Service ? Service->GetPlayerProfile() : 0; }
	int64 BeginRetryProbe() { return Allowed() && Service ? Service->CheckRetry() : 0; }
	int64 BeginCancelProbe() { return Allowed() && Service ? Service->CheckCancel() : 0; }
	int64 PollState(int64 Ticket) { return int64(Read(Ticket).State); }
	bool Cancel(int64 Ticket) { return Allowed() && Service && Service->Cancel(Ticket); }
	void Release(int64 Ticket) { if (Allowed() && Service) Service->Release(Ticket); }
	int64 HttpStatus(int64 Ticket) { return Read(Ticket).Status; }
	int64 Attempts(int64 Ticket) { return Read(Ticket).Attempts; }
	int64 ErrorKind(int64 Ticket) { return int64(Read(Ticket).Error); }
	bool CanRetry(int64 Ticket) { return Read(Ticket).bRetryable; }
	string DisplayName(int64 Ticket) { return FStringToVerseString(Read(Ticket).DisplayName); }
	int64 PlayerLevel(int64 Ticket) { return Read(Ticket).Level; }
	bool PlayerOnline(int64 Ticket) { return Read(Ticket).bOnline; }
}

class FVaRestVerseLabModule final : public IModuleInterface
{
public:
	virtual void ShutdownModule() override { VaRestVerseLabPrivate::Service.Reset(); }
};
IMPLEMENT_MODULE(FVaRestVerseLabModule, VaRestVerseLab)
