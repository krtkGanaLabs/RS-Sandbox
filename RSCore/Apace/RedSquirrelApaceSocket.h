#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

// Loopback sockets for the APACE link: the client transport and the simulator's listener. The only place in
// RedSquirrel that includes the system's socket headers (RedSquirrelApaceSocket.cpp).
namespace redsquirrel::apacesocket
{
	using Handle = std::intptr_t;
	inline constexpr Handle kNoHandle = -1;
	using Clock = std::chrono::steady_clock;

	enum class Received { Data, Closed, Timeout, Failed };

	Handle ConnectLoopback(int port, std::chrono::milliseconds timeout, std::string& error);
	// port 0 picks a free one; the chosen port comes back in port.
	Handle ListenLoopback(int& port, std::string& error);
	Handle AcceptOne(Handle listener, std::chrono::milliseconds timeout);
	// Writes everything or fails: a short write is continued until the deadline.
	bool SendAll(Handle handle, std::string_view bytes, Clock::time_point deadline, std::string& error);
	Received ReceiveSome(Handle handle, std::string& received, std::chrono::milliseconds timeout);
	void CloseHandle(Handle handle);
}
