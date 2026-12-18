// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "IRelayProfileAdapter.h"
#include "Features/IModularFeatures.h"
#include "Modules/ModuleManager.h"
#include "RelayModel.h"
#include "VaRestPsData.h"

class FVaRestPsDataLab final : public IModuleInterface, public IRelayProfileAdapter
{
public:
	void StartupModule() override
	{
		IModularFeatures::Get().RegisterModularFeature(Feature(), this);
	}
	void ShutdownModule() override
	{
		IModularFeatures::Get().UnregisterModularFeature(Feature(), this);
	}
	bool Apply(UObject* Owner, const FVaRestJson& Profile, TObjectPtr<UObject>& State, FString& Status) override
	{
		using namespace VaRest::PsData;
		auto* Pilot = NewObject<URelayProfile>(Owner);
		State = Pilot;
		int32 Updates = 0;
		auto Listener = Pilot->Level.Bind(FPsDataDelegate::CreateLambda([&](UPsDataEvent*) { ++Updates; }));
		auto Result = Into(Pilot).Inspect(TEXT("Relay"), {TEXT("level"), TEXT("online")}).Apply(Profile);
		Listener.Unbind();
		if (!Result.IsSuccess()) { Status = Result.Message(); return false; }
		Status = FString::Printf(TEXT("PsData   /   %s   /   Level %d   /   %d level event   /   Inspector > Models"),
			**Pilot->DisplayName, *Pilot->Level, Updates);
		return Updates == 1 && *Pilot->Level > 0 && !(*Pilot->DisplayName).IsEmpty();
	}
};

IMPLEMENT_MODULE(FVaRestPsDataLab, VaRestPsDataLab)
