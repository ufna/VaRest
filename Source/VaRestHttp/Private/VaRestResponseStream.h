// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "Async/Mutex.h"
#include "VaRestStream.h"

namespace VaRest::Http
{
	struct FStreamBatch
	{
		TArray<uint8> Bytes;
		TArray<FVaRestServerEvent> Events;
	};

	/** Per transport attempt. No UE objects, user code or waits for the game thread in the receive callback. */
	class FResponseStream
	{
	public:
		explicit FResponseStream(bool bParseEvents, FString InEmptyType = {}) : bEvents(bParseEvents), EmptyType(MoveTemp(InEmptyType)) {}
		static constexpr int32 MaxPending = 1024 * 1024;
		static constexpr int32 MaxEvent = 256 * 1024;
		static constexpr int32 MaxMessages = 1024;

		void SetStatus(int32 Code);
		void SetContentType(FStringView Type);
		bool Write(const void* Data, int64 Length);
		FStreamBatch Take();
		FName Seal(int32 Code, FStringView ContentType);
		int64 Num() const;
		bool IsErrorResponse() const;

	private:
		void EndLine();
		mutable UE::FMutex Mutex;
		const bool bEvents;
		const FString EmptyType;
		int32 Status = 0;
		bool bEventType = false;
		bool bSealed = false;
		FName Failure;
		int64 Received = 0;
		FStreamBatch Pending;
		int32 PendingBytes = 0;

		// Split delimiters as bytes. UTF-8 code points may span any number of writes.
		TArray<uint8> Line;
		bool bFirstLine = true;
		bool bAfterCR = false;
		int32 EventBytes = 0;
		FString LastId;
		FString EventType;
		FString EventData;
	};
}
