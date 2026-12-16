// A small standalone Wasm consumer of the same public header used by Unreal.
#include "VaRestBrowser.h"
#include <emscripten/threading.h>
#include <emscripten/heap.h>
#include <cstdio>
#include <cstring>

using Client = FVaRestBrowser;
using Event = Client::EEvent;
static uint8_t Payload[Client::Capacity + 1];
static int32_t Size, Status;
static const uint8_t Ping[] = {42, 0, 255, 7};
static const char* Text() { return reinterpret_cast<const char*>(Payload); }
static Event Next(Client& C) { return C.Poll(Payload, sizeof Payload, Size, Status); }
static bool Echoed() { return Size == sizeof Ping && !memcmp(Payload, Ping, sizeof Ping); }
static bool WaitEcho(const char* Kind, const char* Target, const char* Options)
{
	Client C;
	if (!C.Connect(Kind, Target, Options)) return false;
	for (int I = 0; I < 1200; ++I)
	{
		switch (Next(C))
		{
		case Event::Open: if (!C.Send(Ping, sizeof Ping)) return false; break;
		case Event::Message: return Echoed();
		case Event::None: emscripten_thread_sleep(10); break;
		default: std::printf("Unexpected %s event %s\n", Kind, Text()); return false;
		}
	}
	return false;
}
static bool Peers()
{
	Client A, B;
	if (!A.Connect("rtc") || !B.Connect("rtc") || !A.Signal("start")) return false;
	for (int I = 0; I < 1200; ++I)
	{
		Client* Peers[] = {&A, &B};
		for (auto* C : Peers)
		{
			switch (Next(*C))
			{
			case Event::Offer: if (!B.Signal("offer", Text())) return false; break;
			case Event::Answer: if (!A.Signal("answer", Text())) return false; break;
			case Event::Open: if (C == &A && !C->Send(Ping, sizeof Ping)) return false; break;
			case Event::Message:
				if (!Echoed()) return false;
				if (C == &A) return true;
				if (!B.Send(Payload, Size)) return false;
				break;
			case Event::None: break;
			default: return false;
			}
		}
		emscripten_thread_sleep(10);
	}
	return false;
}
static Event Await(Client& C)
{
	for (int I = 0; I < 1200; ++I)
	{
		const auto Type = Next(C);
		if (Type != Event::None) return Type;
		emscripten_thread_sleep(5);
	}
	return Event::None;
}

static bool Relay()
{
	Client C;
	if (!C.Get("/profile") || Await(C) != Event::Response || Status != 200 || !strstr(Text(), "online")) return false;
	C.Close();
	if (!C.Get("/status/0123456789abcdef0123456789abcdef", R"({"retries":1,"retryDelay":1})")
		|| Await(C) != Event::Response || Status != 200 || !C.Snapshot(Payload, sizeof Payload)
		|| !strstr(Text(), R"("attempts":2)")) return false;
	C.Close();
	if (!C.Get("/slow")) return false;
	C.Cancel();
	if (Next(C) != Event::None || !C.Get("/delay/200", R"({"timeout":25})") || Await(C) != Event::Error) return false;
	for (int I = 0; I < 2; ++I)
	{
		if (!C.Get("/config", R"({"cacheMs":5000})") || Await(C) != Event::Response || Status != 200
			|| !C.Snapshot(Payload, sizeof Payload) || (strstr(Text(), R"("cached":true)") != nullptr) != (I == 1)) return false;
		C.Close();
	}
	Client::ClearCache();
	return true;
}

static bool Offline()
{
	Client C;
	const char* Write = R"({"scope":"alpha","key":"demo-1","body":"{\"open\":true}"})";
	const char* Read = R"({"scope":"alpha","key":"demo-1"})";
	if (!C.Connect("enqueue", "/presence", Write) || Await(C) != Event::Queued) return false;
	C.Close();
	if (!C.Connect("pending", "/presence", R"({"scope":"beta"})") || Await(C) != Event::Pending || strcmp(Text(), "[]")) return false;
	C.Close();
	if (!C.Connect("pending", "/presence", Read) || Await(C) != Event::Pending || !strstr(Text(), "demo-1")) return false;
	C.Close();
	if (!C.Connect("deliver", "/presence", Read) || Await(C) != Event::Response || Status != 200) return false;
	C.Close();
	return C.Connect("pending", "/presence", Read) && Await(C) == Event::Pending && !strcmp(Text(), "[]");
}

static bool SocketIo()
{
	Client C;
	static const char Message[] = R"({"name":"join","args":["lobby-02"],"ack":true})";
	if (!C.Connect("sio", "/") || Await(C) != Event::Open) return false;
	return C.SendText(Message) && Await(C) == Event::Ack
		&& strstr(Text(), "joined");
}

int main()
{
	Client C;
	if (!C.Connect("fetch", "/ping")) return 1;
	for (int I = 0; I < 1000 && Next(C) == Event::None; ++I) emscripten_thread_sleep(5);
	if (Status != 200 || std::strcmp(Text(), "pong")) return 2;
	puts("PASS fetch");
	if (!emscripten_resize_heap(emscripten_get_heap_size() + 65536)) return 7;
	puts("PASS shared heap growth");
	if (!WaitEcho("ws", "ws://127.0.0.1:18773/ws/echo", "{}")) return 3;
	puts("PASS websocket");
	if (!Peers()) return 4;
	puts("PASS rtc");
	char Options[256];
	MAIN_THREAD_EM_ASM({ const bytes = new TextEncoder().encode(JSON.stringify({certificateHash:globalThis.testPin})); HEAPU8.set(bytes, Number($0)); HEAPU8[Number($0)+bytes.length]=0; }, Options);
	if (!WaitEcho("datagram", "https://127.0.0.1:18774/echo", Options)) return 5;
	puts("PASS datagram");
	if (!WaitEcho("stream", "https://127.0.0.1:18774/echo", Options)) return 6;
	puts("PASS stream");
	if (!Relay()) return 8;
	puts("PASS Relay retry, deadline, cancel and public cache");
	if (!Offline()) return 9;
	puts("PASS durable PUT and account isolation");
	if (!SocketIo()) return 10;
	puts("PASS Socket.IO event ack");
	return 0;
}
