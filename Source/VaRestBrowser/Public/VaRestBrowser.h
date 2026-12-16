// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
#pragma once
#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#include <cstdint>

// One session per instance. UBT embeds the page adapter in the Wasm link.
// No pointers into Wasm are retained by promises. Call from the game thread only.
class FVaRestBrowser
{
public:
	enum class EEvent : int32_t { None, Open, Message, Text, Response, Offer, Answer, Error, Closed, Queued, Pending, Discarded, Ack };
	static constexpr int32_t Capacity = 65536;
	FVaRestBrowser() = default;
	FVaRestBrowser(const FVaRestBrowser&) = delete;
	FVaRestBrowser& operator=(const FVaRestBrowser&) = delete;
	~FVaRestBrowser() { Close(); }

	bool Get(const char* Url, const char* OptionsJson = "{}") { return Connect("get", Url, OptionsJson); }
	void Cancel() { Close(); }
	static void ClearCache() { MAIN_THREAD_EM_ASM({ globalThis.VaRestWeb.clearCache(); }); }

	// The snapshot contains counters only. Read before consuming Closed/Error.
	int32_t Snapshot(uint8_t* Out, int32_t Space) const
	{
		if (!Id || !Out || Space < 1) return 0;
		return MAIN_THREAD_EM_ASM_INT({
			const stats = globalThis.VaRestWeb.snapshot($0);
			if (!stats) return 0;
			const data = new TextEncoder().encode(JSON.stringify(stats));
			if (data.length >= $2) return 0;
			HEAPU8.set(data, Number($1));
			HEAPU8[Number($1) + data.length] = 0;
			return data.length;
		}, Id, Out, Space);
	}

	// All strings are zero-terminated UTF-8. See the Web contract in docs/dev/realtime.md.
	// Kind is fetch, ws, sio, rtc, datagram, stream, enqueue, pending, deliver or discard.
	bool Connect(const char* Kind, const char* Url = "", const char* OptionsJson = "{}")
	{
		if (Id || !Kind || !Url || !OptionsJson) return false;
		Id = MAIN_THREAD_EM_ASM_INT({
			try {
				return globalThis.VaRestWeb.connect(UTF8ToString($0), UTF8ToString($1), JSON.parse(UTF8ToString($2)));
			} catch (e) { return 0; }
		}, Kind, Url, OptionsJson);
		return Id != 0;
	}

	bool Signal(const char* Type, const char* Sdp = "")
	{
		return Id && Type && Sdp && MAIN_THREAD_EM_ASM_INT({
			return +globalThis.VaRestWeb.signal($0, UTF8ToString($1), UTF8ToString($2));
		}, Id, Type, Sdp);
	}

	bool SendText(const char* Text)
	{
		return Id && Text && MAIN_THREAD_EM_ASM_INT({
			return +globalThis.VaRestWeb.sendText($0, UTF8ToString($1));
		}, Id, Text);
	}

	bool Send(const uint8_t* Data, int32_t Size)
	{
		return Id && Data && Size > 0 && Size <= Capacity && MAIN_THREAD_EM_ASM_INT({
			// A copy is required when the Wasm heap is backed by shared memory.
			return +globalThis.VaRestWeb.send($0, new Uint8Array(HEAPU8.subarray(Number($1), Number($1) + $2)));
		}, Id, Data, Size);
	}

	// Frame length is authoritative. A WebSocket text message may contain NUL.
	bool SendFrame(const uint8_t* Data, int32_t Size, bool Text)
	{
		if (!Id || Size < 0 || Size > Capacity || (!Data && Size)) return false;
		return MAIN_THREAD_EM_ASM_INT({
			return +globalThis.VaRestWeb.frame($0, new Uint8Array(HEAPU8.subarray(Number($1), Number($1) + $2)), !!$3);
		}, Id, Data, Size, int(Text));
	}

	int32_t BufferedAmount() const
	{
		return Id ? MAIN_THREAD_EM_ASM_INT({ return globalThis.VaRestWeb.buffered($0); }, Id) : 0;
	}

	void CloseSocket(int32_t Code, const uint8_t* Reason, int32_t Size)
	{
		if (Id) MAIN_THREAD_EM_ASM({
			globalThis.VaRestWeb.closeSocket($0, $1, new Uint8Array(HEAPU8.subarray(Number($2), Number($2) + $3)));
		}, Id, Code, Reason, Size);
	}

	// Supply Capacity + 1 bytes. Size is authoritative even for embedded zeros.
	EEvent Poll(uint8_t* Out, int32_t Space, int32_t& Size, int32_t& HttpStatus)
	{
		Size = HttpStatus = 0;
		if (!Id || !Out || Space <= Capacity) return EEvent::None;
		const int32_t Value = MAIN_THREAD_EM_ASM_INT({
			const event = globalThis.VaRestWeb.poll($0);
			if (!event) return 0;
			const data = event.data;
			if (data.length > 65536) return 7;
			HEAPU8.set(data, Number($1));
			HEAPU8[Number($1) + data.length] = 0;
			HEAP32[Number($2) / 4] = data.length;
			HEAP32[Number($3) / 4] = event.status;
			return "none open message text response offer answer error closed queued pending discarded ack".split(" ").indexOf(event.type);
		}, Id, Out, &Size, &HttpStatus);
		const auto Event = static_cast<EEvent>(Value);
		if (Event == EEvent::Closed || Event == EEvent::Error) Close();
		return Event;
	}

	void Close()
	{
		if (Id) MAIN_THREAD_EM_ASM({ globalThis.VaRestWeb.close($0); }, Id);
		Id = 0;
	}
private:
	int32_t Id = 0;
};
#endif
