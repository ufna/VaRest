// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestEngineSubsystem.h"

#include "CoreGlobals.h"
#include "VaRestHttpLog.h"
#include "VaRestHttpSettings.h"
#include "VaRestHub.h"

void UVaRestEngineSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (IsRunningCookCommandlet()) return;
	Hub=NewObject<UVaRestHub>(this);
	FString Error;
	if (!Hub->InitializeOnGT(nullptr,true,Error)) { UE_LOG(LogVaRestHttp,Warning,TEXT("VaRest fallback Hub refused: %s"),*Error); Hub=nullptr; }
}

void UVaRestEngineSubsystem::Deinitialize()
{
	if (Hub) Hub->DeinitializeOnGT();
	Hub=nullptr;
	Super::Deinitialize();
}
