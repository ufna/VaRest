// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#if defined(__EMSCRIPTEN__)
#include "VaRestBrowser.h"
#include "VaRestSocketLink.h"
#include "VaRestSocketState.h"
#include "VaRestSocketTransport.h"
#include "VaRestWebSocketLog.h"
#include "Containers/Ticker.h"
#include "Misc/CoreDelegates.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonWriter.h"

DEFINE_LOG_CATEGORY(LogVaRestSocket);
LLM_DEFINE_TAG(VaRest_WebSocket);

namespace VaRest::WebSocket::Wasm
{
class FConnection final : public IVaRestSocketConnection
{
	FVaRestSocketConnectRequest Config;
	FSocketLink Link;
	FVaRestBrowser Browser;
	TArray<uint8> Buffer;
	double Last = 0, Idle = 0;
	bool bOpen = false, bBlocked = false;
	using EFailure = EVaRestSocketFailure;
	using EBy = EVaRestSocketCloseBy;
	using EKind = EVaRestSocketFrameKind;

	void End(EBy By, EFailure Failure, int32 Code, FString Reason)
	{
		if (HasEnded()) return;
		Browser.Close();
		FVaRestSocketEvent Event;
		Event.Type = bOpen ? EVaRestSocketEventType::Closed : EVaRestSocketEventType::Error;
		Event.End.By = By;
		Event.End.Failure = Failure;
		Event.End.Code = Code;
		Event.End.bWasClean = Code == 1000 && Failure == EFailure::None;
		Event.End.Reason = MoveTemp(Reason);
		Link.Push(MoveTemp(Event));
	}

public:
	FConnection(FVaRestSocketConnectRequest&& Request, TFunction<void()> Notify)
		: Config(MoveTemp(Request)), Link(MoveTemp(Notify), Config.LogName) {}

	void Start()
	{
		// Browser WebSocket cannot send a custom upgrade header. Never drop credentials silently.
		if (!Config.Headers.IsEmpty())
			return End(EBy::Transport, EFailure::NotAllowed, 0, TEXT("Browser forbids custom upgrade headers"));
		FString Options;
		auto Json = TJsonWriterFactory<>::Create(&Options);
		Json->WriteObjectStart();
		Json->WriteValue(TEXT("timeout"), FMath::RoundToInt(Config.ConnectTimeout * 1000.0));
		Json->WriteArrayStart(TEXT("protocols"));
		for (const FString& Protocol : Config.Protocols) Json->WriteValue(Protocol);
		Json->WriteArrayEnd();
		Json->WriteObjectEnd();
		if (!Json->Close() || !Browser.Connect("ws", TCHAR_TO_UTF8(*Config.Url), TCHAR_TO_UTF8(*Options)))
			return End(EBy::Transport, EFailure::ConnectFailed, 0, TEXT("Browser rejected connection"));
		Buffer.SetNumUninitialized(FVaRestBrowser::Capacity + 1);
	}

	bool Tick()
	{
		using E = FVaRestBrowser::EEvent;
		for (int32 N = 0; N < 64 && !HasEnded(); ++N)
		{
			int32 Size, Status;
			const E Kind = Browser.Poll(Buffer.GetData(), Buffer.Num(), Size, Status);
			if (Kind == E::None) break;
			Last = FPlatformTime::Seconds();
			FVaRestSocketEvent Event;
			if (Kind == E::Open)
			{
				bOpen = true;
				Event.Type = EVaRestSocketEventType::Open;
				Event.Protocol = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Buffer.GetData()));
			}
			else if (Kind == E::Text || Kind == E::Message)
			{
				if (Size > Config.MaxMessageBytes || GetPendingInboundBytes() + Size > Config.MaxPendingInboundBytes ||
					Link.PendingInboundMessages.load() >= 1024)
				{
					End(EBy::Transport, EFailure::MessageTooBig, 1009, TEXT("Inbound budget exceeded"));
					break;
				}
				Event.Type = EVaRestSocketEventType::Message;
				Event.Kind = Kind == E::Text ? EKind::Text : EKind::Binary;
				Event.Bytes.Append(Buffer.GetData(), Size);
				if (Kind == E::Text)
					for (const auto& Rule : Config.AutoReplies)
						if (Rule.Match == Event.Bytes)
						{
							Event.bAutoReplied = Browser.SendFrame(Rule.Reply.GetData(), Rule.Reply.Num(), true);
							if (Event.bAutoReplied && Config.ServiceStats) Config.ServiceStats->RecordAutoReply(0.0);
							break;
						}
			}
			else
			{
				if (Kind == E::Closed && bOpen) End(EBy::Server, EFailure::None, Status, TEXT("Remote close"));
				else End(EBy::Transport, EFailure::ConnectFailed, 1006, TEXT("WebSocket failed"));
				break;
			}
			Link.Push(MoveTemp(Event));
		}
		if (!HasEnded() && bOpen && Idle > 0 && FPlatformTime::Seconds() - Last >= Idle)
			End(EBy::Timeout, EFailure::IdleTimeout, 1006, TEXT("Idle timeout"));
		if (!HasEnded() && bBlocked && GetBufferedAmount() == 0)
		{
			bBlocked = false;
			FVaRestSocketEvent Event;
			Event.Type = EVaRestSocketEventType::Drained;
			Link.Push(MoveTemp(Event));
		}
		return !HasEnded();
	}

	int32 PopEvents(TArray<FVaRestSocketEvent>& Out) override { return Link.PopAll(Out); }
	bool Send(FVaRestSocketFrame&& Frame) override
	{
		if (!bOpen || HasEnded() || !Frame.IsValid() || Frame.Length > FVaRestBrowser::Capacity) return false;
		if (GetBufferedAmount() > 0 && GetBufferedAmount() + Frame.Length > Config.SendHighWater)
		{
			bBlocked = true;
			return false;
		}
		const bool Ok = Browser.SendFrame(Frame.GetPayload().GetData(), Frame.Length, Frame.Kind == EKind::Text);
		bBlocked |= !Ok || GetBufferedAmount() >= Config.SendHighWater;
		return Ok;
	}
	void Close(int32 Code, FStringView Reason) override
	{
		const auto Clean = MakeOutboundClose(Config.LogName, Code, Reason);
		Browser.CloseSocket(Clean.Code, Clean.Reason.GetData(), Clean.Reason.Num());
		End(EBy::Client, bOpen ? EFailure::None : EFailure::Canceled, Clean.Code, FString(Reason));
	}
	bool Abort(FStringView Reason, EBy By, EFailure Failure) override
	{
		if (HasEnded()) return false;
		End(By, Failure, 1006, FString(Reason));
		return true;
	}
	bool SetIdleDeadline(double Seconds) override
	{
		if (!FMath::IsFinite(Seconds) || Seconds < 0 || HasEnded()) return false;
		Idle = Seconds;
		return true;
	}
	void Consumed(int64 Bytes) override { ConsumedMessages(Bytes, 1); }
	void ConsumedMessages(int64 Bytes, int32 Messages) override
	{
		Link.PendingInboundBytes.fetch_sub(Bytes);
		Link.PendingInboundMessages.fetch_sub(Messages);
	}
	int64 GetBufferedAmount() const override { return Browser.BufferedAmount(); }
	int64 GetPendingInboundBytes() const override { return Link.PendingInboundBytes.load(); }
	bool HasEnded() const override { return Link.bEnded.load(); }
};

class FTransport final : public IVaRestSocketTransport
{
public:
	TSharedRef<IVaRestSocketConnection, ESPMode::ThreadSafe> Connect(FVaRestSocketConnectRequest&& Request, TFunction<void()> Notify) override
	{
		auto Socket = MakeShared<FConnection>(MoveTemp(Request), MoveTemp(Notify));
		TWeakPtr<FConnection> Weak(Socket);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, Start = true](float) mutable
		{
			auto Live = Weak.Pin();
			if (!Live || Live->HasEnded()) return false;
			if (Start) { Start = false; Live->Start(); }
			return Live->Tick();
		}));
		return Socket;
	}
};

class FModule final : public IModuleInterface
{
	FDelegateHandle Exit;
public:
	void StartupModule() override
	{
		StartSocketsOnGT();
		Exit = FCoreDelegates::OnEnginePreExit.AddStatic(&StopSocketsOnGT);
	}
	void ShutdownModule() override
	{
		FCoreDelegates::OnEnginePreExit.Remove(Exit);
		StopSocketsOnGT();
	}
};
}

TSharedRef<IVaRestSocketTransport, ESPMode::ThreadSafe> VaRest::WebSocket::GetDefaultTransport()
{
	return MakeShared<Wasm::FTransport>();
}
IMPLEMENT_MODULE(VaRest::WebSocket::Wasm::FModule, VaRestWebSocket);
#endif
