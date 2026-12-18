// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "Features/IModularFeature.h"
#include "VaRestJson.h"

class FVaRestRedactor;

/** Synchronous GT observation. Borrowed values, never retain a request, a credential or a JSON document. */
struct FVaRestOperationEvent
{
	uint64 Scope = 0, Id = 0;
	FString Kind, Name, Transport, State;
	int32 Status = 0, Events = 0, Reconnects = 0;
	double Seconds = 0;
	FStringView Document;
	FVaRestJson Variables, Data, Errors;
	const FVaRestRedactor* Redactor = nullptr;
};

class IVaRestOperationObserver : public IModularFeature
{
public:
	static FName Feature() { return TEXT("VaRest.OperationObserver"); }
	virtual void Observe(const FVaRestOperationEvent& Event) = 0;
};

class FVaRestClient;

namespace VaRest::Http
{
	/** For protocol adapters that outlive one HTTP exchange. GT only. A retired Hub returns an invalid ID. */
	VARESTHTTP_API FGuid OperationIdentity(const FVaRestClient& Client);
	/** Empty disables derived caches. Includes credential partition, session and client cache generation. */
	VARESTHTTP_API FString OperationCacheScope(const FVaRestClient& Client, bool bRequired);
}
