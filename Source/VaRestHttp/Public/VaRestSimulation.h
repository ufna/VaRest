// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "CoreMinimal.h"

#if WITH_EDITOR
// Game thread only, per editor process. Never persisted in project settings.
enum class EVaRestSimulation : uint8 { Normal, Slow, Loss, Busy, Offline };
namespace VaRest::Simulation
{
	VARESTHTTP_API EVaRestSimulation Get();
	VARESTHTTP_API void Set(EVaRestSimulation Mode);
	VARESTHTTP_API const TCHAR* Label(EVaRestSimulation Mode);
}
#endif
