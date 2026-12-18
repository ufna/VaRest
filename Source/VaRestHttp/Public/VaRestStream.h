// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"

/** A complete text/event-stream message. Id persists until the server changes or clears it. */
struct FVaRestServerEvent
{
	FString Type;
	FString Id;
	FString Data;
};

namespace VaRest::Http
{
	/** Kept with the result handler. The transport never owns game callbacks. */
	struct FStreamCallbacks
	{
		TUniqueFunction<void(TConstArrayView<uint8>)> OnChunk;
		TUniqueFunction<void(const FVaRestServerEvent&)> OnEvent;
		FString EmptyEventType;
	};
}
