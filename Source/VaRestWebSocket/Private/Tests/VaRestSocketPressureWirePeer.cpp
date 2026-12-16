// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

#include "VaRestSocketPressureWirePeer.h"

#if WITH_DEV_AUTOMATION_TESTS && (PLATFORM_LINUX || PLATFORM_WINDOWS || PLATFORM_MAC)

#include <chrono>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_START
#include <winsock2.h>
#include <ws2tcpip.h>
THIRD_PARTY_INCLUDES_END
#include "Windows/HideWindowsPlatformTypes.h"
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace VaRestPressureWire
{
namespace
{

#if PLATFORM_WINDOWS
int SocketError() { return WSAGetLastError(); }
bool Interrupted() { return SocketError() == WSAEINTR; }
bool WouldBlock() { return SocketError() == WSAEWOULDBLOCK; }
void CloseSocket(FWireSocket Fd) { closesocket(Fd); }
constexpr int SendFlags = 0;
#else
int SocketError() { return errno; }
bool Interrupted() { return errno == EINTR; }
bool WouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }
void CloseSocket(FWireSocket Fd) { close(Fd); }
#if PLATFORM_MAC
constexpr int SendFlags = 0; // SO_NOSIGPIPE is set on each socket instead.
#else
constexpr int SendFlags = MSG_NOSIGNAL;
#endif
#endif

// The worker owns its sockets. A loopback wake datagram interrupts its poll even
// on Windows, where poll cannot wait on a pipe and socketpair is unavailable.
bool MakeWakePair(FPeer& Peer)
{
#if PLATFORM_WINDOWS
	Peer.WakeRead = socket(AF_INET, SOCK_DGRAM, 0);
	Peer.WakeWrite = socket(AF_INET, SOCK_DGRAM, 0);
	sockaddr_in Address{};
	Address.sin_family = AF_INET;
	Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	int Length = sizeof(Address);
	auto* Addr = reinterpret_cast<sockaddr*>(&Address);
	return Peer.WakeRead != NoSocket && Peer.WakeWrite != NoSocket &&
		bind(Peer.WakeRead, Addr, Length) == 0 && getsockname(Peer.WakeRead, Addr, &Length) == 0 &&
		connect(Peer.WakeWrite, Addr, Length) == 0;
#else
	int Pair[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, Pair) != 0) return false;
	Peer.WakeRead = Pair[0];
	Peer.WakeWrite = Pair[1];
	return true;
#endif
}

void Fail(FPeer& Peer, EPeerFailure Failure)
{
	EPeerFailure Expected = EPeerFailure::None;
	if (Peer.Failure.compare_exchange_strong(Expected, Failure, std::memory_order_acq_rel)) Peer.ErrorNumber.store(SocketError(), std::memory_order_release);
}

bool Nonblocking(FWireSocket Fd)
{
#if PLATFORM_WINDOWS
	u_long Enable = 1;
	return ioctlsocket(Fd, FIONBIO, &Enable) == 0;
#else
#if PLATFORM_MAC
	const int Enable = 1;
	if (setsockopt(Fd, SOL_SOCKET, SO_NOSIGPIPE, &Enable, sizeof(Enable)) != 0) return false;
#endif
	const int Flags = fcntl(Fd, F_GETFL, 0);
	return Flags >= 0 && fcntl(Fd, F_SETFL, Flags | O_NONBLOCK) == 0 && fcntl(Fd, F_SETFD, FD_CLOEXEC) == 0;
#endif
}

void DrainWake(FWireSocket Fd)
{
	char Bytes[64];
	while (recv(Fd, Bytes, sizeof(Bytes), 0) > 0) {}
}

int Wait(FPeer& Peer, FWireSocket Fd, short Events, double Until)
{
	for (;;)
	{
		if (Peer.bStop.load(std::memory_order_acquire)) return 0;
		const double Left = Until - NativeSeconds();
		if (Left <= 0.0) { Fail(Peer, EPeerFailure::Deadline); return -1; }
		pollfd Fds[2]{{Fd, Events, 0}, {Peer.WakeRead, POLLIN, 0}};
		const int Milliseconds = Left >= 1.0 ? 1000 : static_cast<int>(Left * 1000.0) + 1;
#if PLATFORM_WINDOWS
		const int Result = Fd == NoSocket ? WSAPoll(Fds + 1, 1, Milliseconds) : WSAPoll(Fds, 2, Milliseconds);
#else
		const int Result = poll(Fds, 2, Milliseconds);
#endif
		if (Result < 0 && Interrupted()) continue;
		if (Result < 0) { Fail(Peer, EPeerFailure::Poll); return -1; }
		if (Fds[1].revents & POLLIN) DrainWake(Peer.WakeRead);
		if (Peer.bStop.load(std::memory_order_acquire)) return 0;
		if (Fds[0].revents & (Events | POLLHUP | POLLERR | POLLNVAL)) return 1;
		// A controller wake is a positive reason to re-read native phase flags even without socket readiness.
		if (Fds[1].revents & POLLIN) return 1;
	}
}

bool SendAll(FPeer& Peer, FWireSocket Fd, const uint8_t* Bytes, uint32_t Num, double Until)
{
	uint32_t Offset = 0;
	while (Offset < Num && !Peer.bStop.load(std::memory_order_acquire))
	{
		if (NativeSeconds() >= Until) { Fail(Peer, EPeerFailure::Deadline); return false; }
		const auto Sent = send(Fd, reinterpret_cast<const char*>(Bytes + Offset), Num - Offset, SendFlags);
		if (Sent > 0) { Offset += static_cast<uint32_t>(Sent); Peer.ResponseBytes.store(Offset, std::memory_order_release); continue; }
		if (Sent < 0 && Interrupted()) continue;
		if (Sent < 0 && WouldBlock()) { if (Wait(Peer, Fd, POLLOUT, Until) > 0) continue; return false; }
		Fail(Peer, EPeerFailure::Write); return false;
	}
	return Offset == Num;
}

bool EqualIgnoreCase(const char* A, const char* B)
{
	for (; *A && *B; ++A, ++B)
	{
		const char Left = *A >= 'A' && *A <= 'Z' ? static_cast<char>(*A + ('a' - 'A')) : *A;
		const char Right = *B >= 'A' && *B <= 'Z' ? static_cast<char>(*B + ('a' - 'A')) : *B;
		if (Left != Right) return false;
	}
	return *A == *B;
}

bool HasUpgradeToken(char* Value)
{
	for (char* Token = Value; Token;)
	{
		char* Comma = std::strchr(Token, ',');
		if (Comma) *Comma = 0;
		while (*Token == ' ' || *Token == '\t') ++Token;
		char* End = Token + std::strlen(Token);
		while (End > Token && (End[-1] == ' ' || End[-1] == '\t')) *--End = 0;
		if (EqualIgnoreCase(Token, "Upgrade")) return true;
		Token = Comma ? Comma + 1 : nullptr;
	}
	return false;
}

bool Handshake(FPeer& Peer, FWireSocket Fd, double Until)
{
	uint32_t Used = 0;
	for (;;)
	{
		if (Peer.bStop.load(std::memory_order_acquire)) return false;
		if (NativeSeconds() >= Until) { Fail(Peer, EPeerFailure::Deadline); return false; }
		if (Used == sizeof(Peer.Request) - 1) { Fail(Peer, EPeerFailure::Limit); return false; }
		const auto Got = recv(Fd, Peer.Request + Used, int(sizeof(Peer.Request) - 1 - Used), 0);
		if (Got > 0)
		{
			Used += static_cast<uint32_t>(Got); Peer.Request[Used] = 0;
			Peer.RequestBytes.store(Used, std::memory_order_release);
			if (std::strstr(Peer.Request, "\r\n\r\n")) break;
			continue;
		}
		if (Got < 0 && Interrupted()) continue;
		if (Got < 0 && WouldBlock()) { if (Wait(Peer, Fd, POLLIN, Until) > 0) continue; return false; }
		Fail(Peer, EPeerFailure::Read); return false;
	}
	char Expected[160];
	std::snprintf(Expected, sizeof(Expected), "GET %s HTTP/1.1", Peer.Path);
	char* LineEnd = std::strstr(Peer.Request, "\r\n");
	if (!LineEnd) { Fail(Peer, EPeerFailure::Handshake); return false; }
	*LineEnd = 0;
	bool Host = false, Upgrade = false, Connection = false, Version = false, Key = false;
	if (std::strcmp(Peer.Request, Expected) != 0) { Fail(Peer, EPeerFailure::Handshake); return false; }
	for (char* Line = LineEnd + 2; *Line; Line = LineEnd + 2)
	{
		LineEnd = std::strstr(Line, "\r\n");
		if (!LineEnd) { Fail(Peer, EPeerFailure::Handshake); return false; }
		*LineEnd = 0;
		if (!*Line) break;
		char* Colon = std::strchr(Line, ':');
		if (!Colon) { Fail(Peer, EPeerFailure::Handshake); return false; }
		*Colon++ = 0; while (*Colon == ' ' || *Colon == '\t') ++Colon;
		char* End = Colon + std::strlen(Colon);
		while (End > Colon && (End[-1] == ' ' || End[-1] == '\t')) *--End = 0;
		if (EqualIgnoreCase(Line, "Host"))
		{
			if (Host || std::strcmp(Colon, Peer.Host) != 0) { Fail(Peer, EPeerFailure::Handshake); return false; }
			Host = true;
		}
		else if (EqualIgnoreCase(Line, "Upgrade"))
		{
			if (Upgrade || !EqualIgnoreCase(Colon, "websocket")) { Fail(Peer, EPeerFailure::Handshake); return false; }
			Upgrade = true;
		}
		else if (EqualIgnoreCase(Line, "Connection"))
		{
			if (Connection || !HasUpgradeToken(Colon)) { Fail(Peer, EPeerFailure::Handshake); return false; }
			Connection = true;
		}
		else if (EqualIgnoreCase(Line, "Sec-WebSocket-Version"))
		{
			if (Version || std::strcmp(Colon, "13") != 0) { Fail(Peer, EPeerFailure::Handshake); return false; }
			Version = true;
		}
		else if (EqualIgnoreCase(Line, "Sec-WebSocket-Key"))
		{
			if (Key || std::strlen(Colon) != 24) { Fail(Peer, EPeerFailure::Handshake); return false; }
			std::memcpy(Peer.Key, Colon, 24); Key = true;
		}
	}
	if (!Host || !Upgrade || !Connection || !Version || !Key) { Fail(Peer, EPeerFailure::Handshake); return false; }
	Peer.bRequestReady.store(true, std::memory_order_release);
	while (!Peer.bResponseReady.load(std::memory_order_acquire))
		if (Wait(Peer, NoSocket, 0, Until) <= 0) return false;
	if (Peer.ResponseLength == 0 || Peer.ResponseLength > sizeof(Peer.Response)) { Fail(Peer, EPeerFailure::Handshake); return false; }
	return SendAll(Peer, Fd, reinterpret_cast<const uint8_t*>(Peer.Response), Peer.ResponseLength, Until);
}

/** Finish only the already-started server frame before echoing a Close control frame. */
bool FinishCurrentFrame(const uint8_t* Bytes, uint32_t Num, uint32_t Offset, uint32_t& End)
{
	if (Offset > Num) return false;
	uint32_t Position = 0;
	while (Position < Offset)
	{
		if (Num - Position < 2 || (Bytes[Position + 1] & 0x80)) return false;
		uint64_t Length = Bytes[Position + 1] & 127;
		uint32_t Header = 2;
		if (Length == 126)
		{
			if (Num - Position < 4) return false;
			Length = static_cast<uint32_t>(Bytes[Position + 2]) * 256 + Bytes[Position + 3]; Header = 4;
		}
		else if (Length == 127)
		{
			if (Num - Position < 10 || (Bytes[Position + 2] & 0x80)) return false;
			Length = 0; Header = 10;
			for (uint32_t Index = 2; Index < 10; ++Index) Length = (Length << 8) | Bytes[Position + Index];
		}
		if (Length > Num - Position - Header) return false;
		Position += Header + static_cast<uint32_t>(Length);
	}
	End = Position;
	return true;
}

void Exchange(FPeer& Peer, FWireSocket Fd, double Until)
{
	uint8_t Input[4110]{}, Control[127]{};
	uint32_t Have = 0, ControlBytes = 0, ControlOffset = 0, TxBytes = 0, TxOffset = 0, Frames = 0;
	uint64_t Command = 0;
	bool Closing = false, FirstPong = false;
	while (!Peer.bStop.load(std::memory_order_acquire))
	{
		if (NativeSeconds() >= Until) { Fail(Peer, EPeerFailure::Deadline); return; }
		const uint64_t Requested = Peer.TxRequest.load(std::memory_order_acquire);
		if (!Closing && Command != Requested && TxOffset == TxBytes)
		{
			Command = Requested; TxBytes = Peer.TxLength; TxOffset = 0; Peer.TxSent.store(0, std::memory_order_release);
			if (TxBytes > FPeer::TxCapacity) { Fail(Peer, EPeerFailure::Limit); return; }
		}
		if (TxOffset < TxBytes)
		{
			const auto Sent = send(Fd, reinterpret_cast<const char*>(Peer.Tx + TxOffset), TxBytes - TxOffset, SendFlags);
			if (Sent > 0) { TxOffset += static_cast<uint32_t>(Sent); Peer.TxSent.store(TxOffset, std::memory_order_release); }
			else if (Sent < 0 && !Interrupted() && !WouldBlock()) { Fail(Peer, EPeerFailure::Write); return; }
		}
		if (TxOffset == TxBytes && Command && Peer.TxCompleted.load(std::memory_order_relaxed) != Command)
			Peer.TxCompleted.store(Command, std::memory_order_release);
		if (TxOffset == TxBytes && ControlOffset < ControlBytes)
		{
			const auto Sent = send(Fd, reinterpret_cast<const char*>(Control + ControlOffset), ControlBytes - ControlOffset, SendFlags);
			if (Sent > 0) ControlOffset += static_cast<uint32_t>(Sent);
			else if (Sent < 0 && !Interrupted() && !WouldBlock()) { Fail(Peer, EPeerFailure::Write); return; }
			if (ControlOffset == ControlBytes)
			{
				if (Closing) { Peer.bCloseEchoed.store(true, std::memory_order_release); return; }
				Peer.bFirstPongSent.store(true, std::memory_order_release);
				ControlBytes = ControlOffset = 0;
			}
		}
		const auto Got = recv(Fd, reinterpret_cast<char*>(Input + Have), int(sizeof(Input) - Have), 0);
		if (Got > 0) Have += static_cast<uint32_t>(Got);
		else if (Got == 0) { if (!Closing) Fail(Peer, EPeerFailure::Read); return; }
		else if (!Interrupted() && !WouldBlock()) { Fail(Peer, EPeerFailure::Read); return; }
		while (Have >= 2)
		{
			const uint8_t Op = Input[0] & 15;
			if ((Input[0] & 0xf0) != 0x80 || !(Input[1] & 0x80) || (Op != 1 && Op != 2 && Op != 8 && Op != 9 && Op != 10)) { Fail(Peer, EPeerFailure::Frame); return; }
			uint32_t Length = Input[1] & 127, Header = 2;
			if (Length == 127) { Fail(Peer, EPeerFailure::Limit); return; }
			if (Length == 126)
			{
				if (Have < 4) break;
				Length = static_cast<uint32_t>(Input[2]) * 256 + Input[3]; Header = 4;
			}
			if (Length > 4096 || (Op >= 8 && Length > 125)) { Fail(Peer, EPeerFailure::Limit); return; }
			if (Have < Header + 4 + Length) break;
			if (++Frames > 4096) { Fail(Peer, EPeerFailure::Limit); return; }
			uint8_t* Payload = Input + Header + 4;
			for (uint32_t Index = 0; Index < Length; ++Index) Payload[Index] ^= Input[Header + Index % 4];
			if (Op == 9)
			{
				Peer.PingsSeen.fetch_add(1, std::memory_order_relaxed);
				if (!FirstPong)
				{
					FirstPong = true; Control[0] = 0x8a; Control[1] = static_cast<uint8_t>(Length);
					std::memcpy(Control + 2, Payload, Length); ControlBytes = Length + 2; ControlOffset = 0;
				}
			}
			else if (Op == 8)
			{
				if (Length < 2 || ControlBytes != ControlOffset) { Fail(Peer, EPeerFailure::Frame); return; }
				Peer.CloseCode.store(static_cast<uint32_t>(Payload[0]) * 256 + Payload[1], std::memory_order_relaxed);
				Peer.bCloseSeen.store(true, std::memory_order_release);
				Closing = true; Control[0] = 0x88; Control[1] = static_cast<uint8_t>(Length);
				std::memcpy(Control + 2, Payload, Length); ControlBytes = Length + 2; ControlOffset = 0;
				if (TxOffset < TxBytes)
				{
					uint32_t FrameEnd = 0;
					if (!FinishCurrentFrame(Peer.Tx, TxBytes, TxOffset, FrameEnd)) { Fail(Peer, EPeerFailure::Frame); return; }
					TxBytes = FrameEnd;
				}
			}
			else if (Op == 1 || Op == 2) Peer.ClientMessages.fetch_add(1, std::memory_order_release);
			const uint32_t Used = Header + 4 + Length;
			Have -= Used; std::memmove(Input, Input + Used, Have);
		}
		if (Have == sizeof(Input)) { Fail(Peer, EPeerFailure::Limit); return; }
		const bool Writable = TxOffset < TxBytes || ControlOffset < ControlBytes;
		if (Wait(Peer, Fd, static_cast<short>(POLLIN | (Writable ? POLLOUT : 0)), Until) <= 0) return;
	}
}

void Run(FPeer* Argument)
{
	FPeer& Peer = *Argument;
	FWireSocket Accepted = NoSocket;
	const double HandshakeUntil = NativeSeconds() + 5.0;
	while (!Peer.bStop.load(std::memory_order_acquire))
	{
		if (NativeSeconds() >= HandshakeUntil) { Fail(Peer, EPeerFailure::Deadline); break; }
		sockaddr_in Address{}; socklen_t AddressBytes = sizeof(Address);
		Accepted = accept(Peer.Listener, reinterpret_cast<sockaddr*>(&Address), &AddressBytes);
		if (Accepted != NoSocket)
		{
			Peer.AcceptedTcp.store(1, std::memory_order_release);
			if (Address.sin_family != AF_INET || ntohl(Address.sin_addr.s_addr) != INADDR_LOOPBACK || !Nonblocking(Accepted)) Fail(Peer, EPeerFailure::Accept);
			break;
		}
		if (Interrupted()) continue;
		if (WouldBlock()) { if (Wait(Peer, Peer.Listener, POLLIN, HandshakeUntil) > 0) continue; break; }
		Fail(Peer, EPeerFailure::Accept); break;
	}
	if (Accepted != NoSocket && Peer.Failure.load(std::memory_order_acquire) == EPeerFailure::None && Handshake(Peer, Accepted, HandshakeUntil))
		Exchange(Peer, Accepted, NativeSeconds() + 120.0);
	if (Accepted != NoSocket) CloseSocket(Accepted);
	if (Peer.Listener != NoSocket) CloseSocket(Peer.Listener);
	if (Peer.WakeRead != NoSocket) CloseSocket(Peer.WakeRead);
	Peer.bDone.store(true, std::memory_order_release);
}

}

double NativeSeconds()
{
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool StartPeer(FPeer& Peer, const char* Path)
{
	if (std::strlen(Path) >= sizeof(Peer.Path)) return false;
#if PLATFORM_WINDOWS
	WSADATA Data{};
	if (WSAStartup(MAKEWORD(2, 2), &Data) != 0) return false;
	Peer.bWinsock = true;
#endif
	std::memcpy(Peer.Path, Path, std::strlen(Path) + 1);
	Peer.Listener = socket(AF_INET, SOCK_STREAM, 0);
	if (Peer.Listener == NoSocket || !Nonblocking(Peer.Listener) || !MakeWakePair(Peer)) { Fail(Peer, EPeerFailure::Setup); }
	else
	{
		sockaddr_in Address{}; Address.sin_family = AF_INET; Address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t AddressBytes = sizeof(Address);
		if (!Nonblocking(Peer.WakeRead) || !Nonblocking(Peer.WakeWrite)
			|| bind(Peer.Listener, reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) != 0
			|| getsockname(Peer.Listener, reinterpret_cast<sockaddr*>(&Address), &AddressBytes) != 0 || listen(Peer.Listener, 1) != 0)
			Fail(Peer, EPeerFailure::Setup);
		else
		{
			Peer.Port = ntohs(Address.sin_port);
			std::snprintf(Peer.Host, sizeof(Peer.Host), "127.0.0.1:%u", static_cast<unsigned>(Peer.Port));
			Peer.Thread = std::thread(&Run, &Peer);
			Peer.bStarted = true;
			return true;
		}
	}
	// No worker exists on setup failure, so these descriptors still belong to this caller.
	if (Peer.Listener != NoSocket) { CloseSocket(Peer.Listener); Peer.Listener = NoSocket; }
	if (Peer.WakeRead != NoSocket) { CloseSocket(Peer.WakeRead); Peer.WakeRead = NoSocket; }
	if (Peer.WakeWrite != NoSocket) { CloseSocket(Peer.WakeWrite); Peer.WakeWrite = NoSocket; }
	Peer.bDone.store(true, std::memory_order_release);
	return false;
}

void WakePeer(FPeer& Peer)
{
	if (Peer.WakeWrite == NoSocket || Peer.bDone.load(std::memory_order_acquire)) return;
	const char Byte = 1;
	const double Until = NativeSeconds() + 0.1;
	for (;;)
	{
		const auto Wrote = send(Peer.WakeWrite, &Byte, 1, SendFlags);
		// EAGAIN already leaves a readable wake byte; other non-EINTR results also cover intentional peer exit.
		if (Wrote >= 0 || !Interrupted() || Peer.bDone.load(std::memory_order_acquire)) return;
		if (NativeSeconds() >= Until) { Fail(Peer, EPeerFailure::Deadline); return; }
	}
}

void CancelPeer(FPeer& Peer)
{
	Peer.bStop.store(true, std::memory_order_release);
	if (!Peer.bStarted) Peer.bDone.store(true, std::memory_order_release);
	WakePeer(Peer);
}

void JoinPeer(FPeer& Peer)
{
	if (Peer.bStarted && !Peer.bJoined)
	{
		CancelPeer(Peer);
		Peer.Thread.join();
		Peer.bJoined = true;
	}
	if (Peer.WakeWrite != NoSocket) { CloseSocket(Peer.WakeWrite); Peer.WakeWrite = NoSocket; }
#if PLATFORM_WINDOWS
	if (Peer.bWinsock) { WSACleanup(); Peer.bWinsock = false; }
#endif
}

}

#endif
