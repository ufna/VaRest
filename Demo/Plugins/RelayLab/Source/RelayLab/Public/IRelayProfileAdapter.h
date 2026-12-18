// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "Features/IModularFeature.h"
#include "VaRestJson.h"

/** Optional lab extension. A stock Relay build has no data model dependencies. */
class IRelayProfileAdapter : public IModularFeature
{
public:
	static FName Feature() { return TEXT("RelayProfileAdapter"); }
	virtual bool Apply(UObject* Owner, const FVaRestJson& Profile, TObjectPtr<UObject>& State, FString& Status) = 0;
};
