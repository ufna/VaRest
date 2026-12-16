// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#if WITH_EDITOR
#include "Containers/Ticker.h"

// An opt-in local mailbox. Only the stdio process speaks JSON-RPC.
// No listener, arbitrary URL, game callback, or user-supplied output path.
class FVaRestInspectorMcp
{
public:
	static void CopyConfig();
	void Start();
	void Stop();
private:
	bool Tick(float);
	FTSTicker::FDelegateHandle Handle;
	FString LastReply;
	bool bEnabled = false;
};
#endif
