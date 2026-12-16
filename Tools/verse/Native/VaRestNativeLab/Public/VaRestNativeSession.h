// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#include "AutoRTFM.h"

// One script owns the program's event loop. No VM objects cross a tick.
namespace VaRestNativeSession
{
    AUTORTFM_DISABLE bool Start();
    AUTORTFM_DISABLE void Tick();
    AUTORTFM_DISABLE void Stop();
}
