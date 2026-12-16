// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once

#include "CoreMinimal.h"
#include "VaRestClient.h"

// Shared by Relay's automation and the optional Verse lab. No reflection or VM-owned references.
// One game-thread owner per simulation. Dropping the owner invalidates all outstanding tickets.
class FRelayOperations
{
public:
	enum class EState : uint8 { Unknown, Pending, Ready, Failed, Canceled };
	struct FResult
	{
		EState State = EState::Pending;
		EVaRestErrorKind Error = EVaRestErrorKind::None;
		int32 Status = 0, Attempts = 0, Level = 0;
		bool bRetryable = false, bOnline = false;
		FString DisplayName;
	};
	explicit FRelayOperations(FVaRestClient InClient) : Client(MoveTemp(InClient)) { check(IsInGameThread()); }
	FRelayOperations(const FRelayOperations&) = delete;
	FRelayOperations& operator=(const FRelayOperations&) = delete;
	~FRelayOperations() { Stop(); }

	int64 GetPlayerProfile() { return Begin(TEXT("/profile"), true); }
	int64 CheckRetry() { return Begin(TEXT("/status/") + FGuid::NewGuid().ToString(EGuidFormats::Digits), false); }
	int64 CheckCancel() { return Begin(TEXT("/slow"), false); }

	FResult Poll(int64 Ticket) const
	{
		check(IsInGameThread());
		if (const auto* Entry = Entries.Find(Ticket)) return (*Entry)->Result;
		FResult Missing;
		Missing.State = EState::Unknown;
		return Missing;
	}
	bool Cancel(int64 Ticket)
	{
		check(IsInGameThread());
		auto* Entry = Entries.Find(Ticket);
		if (!Entry || (*Entry)->Result.State != EState::Pending) return false;
		(*Entry)->Result.State = EState::Canceled;
		(*Entry)->Result.Error = EVaRestErrorKind::Canceled;
		(*Entry)->Handle.Cancel();
		return true;
	}
	void Release(int64 Ticket)
	{
		Cancel(Ticket);
		Entries.Remove(Ticket);
	}
	void Stop()
	{
		check(IsInGameThread());
		bStopped = true;
		for (const auto& Entry : Entries) Cancel(Entry.Key);
		Entries.Reset();
	}

private:
	struct FEntry
	{
		FVaRestRequestHandle Handle;
		FResult Result;
	};

	int64 Begin(const FString& Path, bool bProfile)
	{
		check(IsInGameThread());
		// Monotonically unique across sessions of this module, including a PIE restart.
		static int64 LastTicket = 0;
		if (bStopped || !Client.IsValid() || Entries.Num() >= 32 || LastTicket == MAX_int64) return 0;
		const int64 Ticket = ++LastTicket;
		const auto Entry = MakeShared<FEntry>();
		Entries.Add(Ticket, Entry);
		Entry->Handle = Client.Get(Path).Retry(FVaRestRetryPolicy::Exponential(1)).Deadline(5.f)
			.OnComplete([Weak = TWeakPtr<FEntry>(Entry), bProfile](const TVaRestResult<FVaRestJson>& Reply)
			{
				check(IsInGameThread());
				const auto Active = Weak.Pin();
				if (!Active || Active->Result.State != EState::Pending) return;
				auto& Out = Active->Result;
				Out.Status = Reply.IsSuccess() ? Reply.Response.Status : Reply.Error.HttpStatus;
				Out.Attempts = Reply.IsSuccess() ? Reply.Response.Attempts : Reply.Error.Attempts;
				if (!Reply.IsSuccess())
				{
					Out.State = Reply.Error.Kind == EVaRestErrorKind::Canceled ? EState::Canceled : EState::Failed;
					Out.Error = Reply.Error.Kind;
					Out.bRetryable = Reply.Error.bRetryable;
					return;
				}
				Out.State = EState::Failed;
				Out.Error = EVaRestErrorKind::Decode;
				if (Out.Status != 200 || !Reply.Value.IsSet() || !Reply.GetValue().IsObject()) return;
				if (bProfile)
				{
					const auto& Json = Reply.GetValue();
					const auto Name = Json.Get(TEXT("displayName"));
					const auto Online = Json.Get(TEXT("online"));
					const auto Level = Json.Get(TEXT("level"));
					const auto Number = Level.TryGet<int32>();
					if (!Name.IsString() || !Online.IsBool() || !Level.IsNumber() || !Number.IsSet()
						|| Number.GetValue() < 1) return;
					const FString DisplayName = Name.AsString();
					if (DisplayName.IsEmpty() || DisplayName.Len() > 128 || DisplayName.Contains(TEXT("\n"))) return;
					Out.DisplayName = DisplayName;
					Out.Level = Number.GetValue();
					Out.bOnline = Online.AsBool();
				}
				Out.State = EState::Ready;
				Out.Error = EVaRestErrorKind::None;
			}).Send();
		return Ticket;
	}

	FVaRestClient Client;
	TMap<int64, TSharedRef<FEntry>> Entries;
	bool bStopped = false;
};
