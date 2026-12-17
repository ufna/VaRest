// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#include "NetWire.h"
#if VAREST_NET_LISTEN

THIRD_PARTY_INCLUDES_START
#pragma push_macro("check")
#pragma push_macro("verify")
#undef check
#undef verify
#ifndef BOOST_ALL_NO_LIB
#define BOOST_ALL_NO_LIB
#endif
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/websocket.hpp>
#include <deque>
#pragma pop_macro("verify")
#pragma pop_macro("check")
THIRD_PARTY_INCLUDES_END

namespace VaRest::Net
{
namespace Asio = boost::asio;
namespace Beast = boost::beast;
namespace Http = Beast::http;
using FTcp = Asio::ip::tcp;
using FError = boost::system::error_code;

// The listener is loopback-only. A remote deployment terminates TLS and applies
// admission policy at its reverse proxy. All callbacks run inside Poll.
static bool OriginAllowed(const std::string& Value, const TArray<FString>& Allowed)
{
	if (Value.empty()) return true; // Native clients omit Origin.
	if (!Allowed.IsEmpty())
	{
		for (const FString& Item : Allowed)
			if (Value == TCHAR_TO_UTF8(*Item)) return true;
		return false;
	}
	for (std::string_view Base : {"http://localhost", "http://127.0.0.1"})
	{
		if (Value == Base) return true;
		if (Value.starts_with(Base) && Value[Base.size()] == ':' && Value.size() > Base.size() + 1 &&
			Value.size() <= Base.size() + 6 && Value.find_first_not_of("0123456789", Base.size() + 1) == std::string::npos)
			return true;
	}
	return false;
}

class FServerWire final : public IWire, public TSharedFromThis<FServerWire>
{
	Beast::websocket::stream<FTcp::socket> Stream;
	Beast::flat_buffer Input{MaxSignal};
	Http::request_parser<Http::empty_body> Upgrade;
	std::deque<TArray<uint8>> Out;
	TArray<TArray<uint8>> In;
	int32 Queued = 0, Received = 0;
	const int32 Limit;
	bool bOpen = false, bFailed = false;

	void Read()
	{
		Stream.async_read(Input, [Self = AsShared()](FError Error, size_t Size)
		{
			if (Error || !Self->Stream.got_binary() || !Size || Size > size_t(Self->Limit) ||
				Self->Received + Size > MaxPending || Self->In.Num() >= 256)
			{
				Self->bFailed = true;
				return;
			}
			Self->In.Emplace(static_cast<const uint8*>(Self->Input.data().data()), int32(Size));
			Self->Received += int32(Size);
			Self->Input.consume(Size);
			Self->Read();
		});
	}

	void Write()
	{
		auto& Packet = Out.front();
		Stream.async_write(Asio::buffer(Packet.GetData(), Packet.Num()), [Self = AsShared()](FError Error, size_t)
		{
			if (Error) { Self->bFailed = true; return; }
			Self->Queued -= Self->Out.front().Num();
			Self->Out.pop_front();
			if (!Self->Out.empty()) Self->Write();
		});
	}

public:
	FServerWire(FTcp::socket&& Socket, int32 MaxSize) : Stream(MoveTemp(Socket)), Limit(MaxSize) {}

	void Start(std::string Path, TArray<FString> Origins)
	{
		Upgrade.header_limit(8192);
		Upgrade.body_limit(0);
		Stream.read_message_max(Limit);
		Stream.binary(true);
		FError OptionError;
		Stream.next_layer().set_option(FTcp::no_delay(true), OptionError);
		if (OptionError) { bFailed = true; return; }
		Http::async_read(Stream.next_layer(), Input, Upgrade,
			[Self = AsShared(), Path = MoveTemp(Path), Origins = MoveTemp(Origins)](FError Error, size_t)
			{
				const auto& Request = Self->Upgrade.get();
				if (Error || Self->Input.size() || Request.target() != Path || !Beast::websocket::is_upgrade(Request) ||
					Request.count(Http::field::origin) > 1 || !OriginAllowed(std::string(Request[Http::field::origin]), Origins))
				{
					Self->bFailed = true;
					return;
				}
				Self->Stream.async_accept(Request, [Self](FError Err)
				{
					if (Err) { Self->bFailed = true; return; }
					Self->bOpen = true;
					Self->Read();
				});
			});
	}
	void Close() override
	{
		FError Ignored;
		Stream.next_layer().close(Ignored);
		bFailed = true;
	}
	bool Ready() const override { return bOpen && !bFailed; }
	bool Send(TConstArrayView<uint8> Bytes) override
	{
		if (!Ready() || Bytes.IsEmpty() || Bytes.Num() > Limit || Queued + Bytes.Num() > MaxPending || Out.size() >= 256)
			return false;
		Queued += Bytes.Num();
		Out.emplace_back(Bytes.GetData(), Bytes.Num());
		if (Out.size() == 1) Write();
		return true;
	}
	bool Pump(TArray<TArray<uint8>>& Packets) override
	{
		Packets = MoveTemp(In);
		Received = 0;
		return !bFailed;
	}
};

class FListener final : public IListener
{
	Asio::io_context Context;
	FTcp::acceptor Acceptor{Context};
	std::string Path;
	TArray<FString> Origins;
	int32 Limit;
public:
	FListener(int32 Port, const FString& Endpoint, const TArray<FString>& Allowed, int32 MaxSize)
		: Path(TCHAR_TO_UTF8(*Endpoint)), Origins(Allowed), Limit(MaxSize)
	{
		Acceptor.open(FTcp::v4());
#if !PLATFORM_WINDOWS
		Acceptor.set_option(FTcp::acceptor::reuse_address(true));
#endif
		Acceptor.bind({Asio::ip::address_v4::loopback(), uint16(Port)});
		Acceptor.listen(32);
		Acceptor.non_blocking(true);
	}
	void Poll(int32 Available, TArray<TSharedPtr<IWire>>& Incoming) override
	{
		if (Context.stopped()) Context.restart();
		for (int32 I = 0; I < 512 && Context.poll_one(); ++I) {}
		for (int32 I = 0; I < FMath::Min(Available, 8); ++I)
		{
			FError Error;
			auto Socket = Acceptor.accept(Error);
			if (Error) break;
			auto Wire = MakeShared<FServerWire>(MoveTemp(Socket), Limit);
			Wire->Start(Path, Origins);
			Incoming.Add(Wire);
		}
	}
};

TSharedPtr<IListener> Listen(int32 Port, const FString& Path, const TArray<FString>& Origins, int32 Limit)
{
	try { return MakeShared<FListener>(Port, Path, Origins, Limit); }
	catch (const boost::system::system_error&) { return nullptr; }
}
}
#endif
