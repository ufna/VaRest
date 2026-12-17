// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "VaRestNetWire.h"

namespace VaRest::Net
{
#if VAREST_NET_LISTEN
TSharedPtr<IListener> Listen(int32 Port, const FString& Path, const TArray<FString>& Origins, int32 Limit);
#endif
}
