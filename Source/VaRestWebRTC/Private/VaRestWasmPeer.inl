// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
// Included inside VaRest::Rtc. Keep the handle and trace lifetime common to both transports.
class FConnection
{
	FVaRestBrowser Browser;
	FPeerTrace Trace;
	TArray<uint8> Buffer;
	int32 Limit, Buffered, Pending;
	bool bStarted = false, bCaller = false, bPublished = false, bRemote = false, bClosed = false;
public:
	explicit FConnection(const UVaRestWebRTCSettings& Settings)
		: Limit(FMath::Clamp(Settings.MaxMessageBytes, 1, 16384))
		, Buffered(FMath::Clamp(Settings.MaxBufferedBytes, 16384, 16777216))
		, Pending(FMath::Clamp(Settings.MaxPendingEvents, 4, 128)) {}

	bool Initialize(TConstArrayView<FVaRestIceServer> Servers, uint64 Scope, EVaRestPeerDelivery Delivery)
	{
		FString Options;
		auto Json = TJsonWriterFactory<>::Create(&Options);
		Json->WriteObjectStart();
		Json->WriteValue(TEXT("datagrams"), Delivery == EVaRestPeerDelivery::UnreliableUnordered);
		Json->WriteValue(TEXT("maxBuffered"), Buffered);
		Json->WriteValue(TEXT("maxEvents"), Pending);
		Json->WriteArrayStart(TEXT("iceServers"));
		for (const auto& Server : Servers)
		{
			if (!(Server.Url.StartsWith(TEXT("stun:")) || Server.Url.StartsWith(TEXT("turn:")) ||
				Server.Url.StartsWith(TEXT("turns:"))) || Server.Url.Contains(TEXT("@"))) return false;
			Json->WriteObjectStart();
			Json->WriteValue(TEXT("urls"), Server.Url);
			Json->WriteValue(TEXT("username"), Server.Username);
			Json->WriteValue(TEXT("credential"), Server.Credential);
			Json->WriteObjectEnd();
		}
		Json->WriteArrayEnd();
		Json->WriteObjectEnd();
		if (!Json->Close() || !Browser.Connect("rtc", "", TCHAR_TO_UTF8(*Options))) return false;
		Buffer.SetNumUninitialized(FVaRestBrowser::Capacity + 1);
		Trace.Begin(Scope);
		return true;
	}
	bool StartOffer()
	{
		if (bStarted || !Browser.Signal("start")) return false;
		bStarted = bCaller = true;
		Trace.Start(true);
		return true;
	}
	bool AcceptOffer(const FString& Sdp)
	{
		if (bStarted || Sdp.IsEmpty() || Sdp.Len() > MaxSdp || !Browser.Signal("offer", TCHAR_TO_UTF8(*Sdp))) return false;
		bStarted = bRemote = true;
		Trace.Start(false);
		return true;
	}
	bool AcceptAnswer(const FString& Sdp)
	{
		if (!bCaller || !bPublished || bRemote || Sdp.IsEmpty() || Sdp.Len() > MaxSdp ||
			!Browser.Signal("answer", TCHAR_TO_UTF8(*Sdp))) return false;
		bRemote = true;
		Trace.Signal(TEXT("Received answer"));
		return true;
	}
	bool Poll(FVaRestPeerEvent& Out)
	{
		using E = FVaRestBrowser::EEvent;
		int32 Size, Status;
		const E Event = Browser.Poll(Buffer.GetData(), Buffer.Num(), Size, Status);
		if (Event == E::None) return false;
		Out = {};
		if (Event == E::Offer || Event == E::Answer)
		{
			Out.Kind = Event == E::Offer ? EEvent::Offer : EEvent::Answer;
			Out.Description = UTF8_TO_TCHAR(reinterpret_cast<const char*>(Buffer.GetData()));
			bPublished = true;
			Trace.Signal(TEXT("Local description ready"));
		}
		else if (Event == E::Open)
		{
			Out.Kind = EEvent::Open;
			Trace.Open();
		}
		else if (Event == E::Message && Size > 0 && Size <= Limit)
		{
			Out.Kind = EEvent::Message;
			Out.Bytes.Append(Buffer.GetData(), Size);
			Trace.Message(Out.Bytes, EVaRestTraceSocketDirection::In);
		}
		else
		{
			bClosed = true;
			Browser.Close();
			Out.Kind = Event == E::Closed ? EEvent::Closed : EEvent::Error;
			Out.Description = Event == E::Closed ? TEXT("DataChannel closed") : TEXT("WebRTC channel failed");
			Trace.Finish(Out.Description, false, Event != E::Closed);
		}
		return true;
	}
	bool Send(TConstArrayView<uint8> Payload)
	{
		if (Payload.Num() > Limit || !Browser.Send(Payload.GetData(), Payload.Num())) return Trace.Drop(TEXT("Send rejected"));
		Trace.Message(Payload, EVaRestTraceSocketDirection::Out);
		return true;
	}
	void Close()
	{
		if (bClosed) return;
		bClosed = true;
		Browser.Close();
		Trace.Finish(TEXT("Closed locally"), true, false);
	}
};
