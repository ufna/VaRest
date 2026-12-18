// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "VaRestResponseStream.h"
#include "Async/UniqueLock.h"
#include "Containers/StringConv.h"

namespace VaRest::Http
{
	static bool IsEventStreamType(FStringView Value)
	{
		int32 Separator;
		if (Value.FindChar(TEXT(';'), Separator)) Value = Value.Left(Separator);
		return Value.TrimStartAndEnd().Equals(TEXTVIEW("text/event-stream"), ESearchCase::IgnoreCase);
	}

	void FResponseStream::SetStatus(int32 Code)
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		Status = Code;
		bEventType = false;
	}

	void FResponseStream::SetContentType(FStringView Type)
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		bEventType = IsEventStreamType(Type);
	}

	bool FResponseStream::IsErrorResponse() const
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		return Status >= 300;
	}

	int64 FResponseStream::Num() const
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		return Received;
	}

	bool FResponseStream::Write(const void* Data, int64 Length)
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		if (bSealed || !Failure.IsNone()) return false;
		if (!Length) return true;
		if (Status < 200 || Status >= 300) Failure = TEXT("StreamStatusUnavailable");
		else if (bEvents && !bEventType) Failure = TEXT("StreamContentType");
		else if (Length < 0 || !Data) Failure = TEXT("ResponseBodyRejected");
		if (!Failure.IsNone()) return false;
		const uint8* Buffer = static_cast<const uint8*>(Data);
		Received += Length;
		if (!bEvents)
		{
			if (Length > MaxPending - Pending.Bytes.Num())
			{
				Failure = TEXT("StreamBackpressure");
				return false;
			}
			Pending.Bytes.Append(Buffer, static_cast<int32>(Length));
			return true;
		}
		for (int64 Index = 0; Index < Length; ++Index)
		{
			const uint8 Byte = Buffer[Index];
			if (bAfterCR && Byte == '\n') { bAfterCR = false; continue; }
			bAfterCR = Byte == '\r';
			if (bAfterCR || Byte == '\n')
			{
				EndLine();
				if (!Failure.IsNone()) return false;
			}
			else if (Line.Num() < MaxEvent) Line.Add(Byte);
			else { Failure = TEXT("StreamEventTooLarge"); return false; }
		}
		return true;
	}

	void FResponseStream::EndLine()
	{
		int32 Skip = 0;
		if (bFirstLine && Line.Num() >= 3 && Line[0] == 0xef && Line[1] == 0xbb && Line[2] == 0xbf) Skip = 3;
		bFirstLine = false;
		if (Line.Num() == Skip)
		{
			Line.Reset();
			if (!EventData.IsEmpty() || (!EmptyType.IsEmpty() && EventType.Equals(EmptyType, ESearchCase::CaseSensitive)))
			{
				const int32 Size = (EventType.Len() + LastId.Len() + EventData.Len()) * sizeof(TCHAR);
				if (Pending.Events.Num() >= MaxMessages || Size > MaxPending - PendingBytes)
				{
					Failure = TEXT("StreamBackpressure");
					return;
				}
				PendingBytes += Size;
				if (!EventData.IsEmpty()) EventData.LeftChopInline(1, EAllowShrinking::No);
				Pending.Events.Add(FVaRestServerEvent{EventType.IsEmpty() ? FString(TEXT("message")) : MoveTemp(EventType),
					LastId, MoveTemp(EventData)});
			}
			EventType.Reset();
			EventBytes = 0;
			return;
		}
		if (Line[Skip] == ':') { Line.Reset(); return; }
		EventBytes += Line.Num() + 1;
		if (EventBytes > MaxEvent) { Failure = TEXT("StreamEventTooLarge"); return; }
		const FUTF8ToTCHAR Converted(reinterpret_cast<const UTF8CHAR*>(Line.GetData() + Skip), Line.Num() - Skip);
		Line.Reset();
		const FStringView Text(Converted.Get(), Converted.Length());
		int32 Colon;
		const bool bValue = Text.FindChar(TEXT(':'), Colon);
		const FStringView Key = bValue ? Text.Left(Colon) : Text;
		FStringView Value = bValue ? Text.RightChop(Colon + 1) : FStringView();
		if (!Value.IsEmpty() && Value[0] == TEXT(' ')) Value.RightChopInline(1);
		if (Key == TEXTVIEW("data"))
		{
			EventData.Append(Value);
			EventData.AppendChar(TEXT('\n'));
		}
		else if (Key == TEXTVIEW("event")) EventType = FString(Value);
		else if (Key == TEXTVIEW("id") && !Value.FindChar(0, Colon)) LastId = FString(Value);
	}

	FStreamBatch FResponseStream::Take()
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		PendingBytes = 0;
		return MoveTemp(Pending);
	}

	FName FResponseStream::Seal(int32 Code, FStringView ContentType)
	{
		UE::TUniqueLock<UE::FMutex> Lock(Mutex);
		bSealed = true;
		// EOF never dispatches an unterminated SSE record. A 204 ends the stream without a body.
		if (Failure.IsNone() && bEvents && Code >= 200 && Code < 300 && Code != 204
			&& !bEventType && !IsEventStreamType(ContentType))
			Failure = TEXT("StreamContentType");
		return Failure;
	}
}
