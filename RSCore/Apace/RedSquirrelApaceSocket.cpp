#include "RedSquirrelApaceSocket.h"

#include <algorithm>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace redsquirrel::apacesocket
{
	namespace
	{
#ifdef _WIN32
		using NativeSocket = SOCKET;
		const NativeSocket kNativeNone = INVALID_SOCKET;
		bool StartSockets()
		{
			static const bool started = []
			{
				WSADATA data{};
				return (WSAStartup(MAKEWORD(2, 2), &data) == 0);
			}();
			return started;
		}
		void CloseNative(NativeSocket socketHandle) { closesocket(socketHandle); }
		bool SetNonBlocking(NativeSocket socketHandle)
		{
			u_long enabled = 1;
			return (ioctlsocket(socketHandle, FIONBIO, &enabled) == 0);
		}
		bool WouldBlock() { return (WSAGetLastError() == WSAEWOULDBLOCK); }
		using TransferSize = int;
#else
		using NativeSocket = int;
		const NativeSocket kNativeNone = -1;
		bool StartSockets() { return true; }
		void CloseNative(NativeSocket socketHandle) { close(socketHandle); }
		bool SetNonBlocking(NativeSocket socketHandle)
		{
			const int flags = fcntl(socketHandle, F_GETFL, 0);
			return (flags >= 0 && fcntl(socketHandle, F_SETFL, flags | O_NONBLOCK) == 0);
		}
		bool WouldBlock() { return (errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS); }
		using TransferSize = ssize_t;
#endif

		NativeSocket Native(Handle handle) { return static_cast<NativeSocket>(handle); }

		sockaddr_in Loopback(int port)
		{
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_port = htons(static_cast<unsigned short>(port));
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			return address;
		}

		// True when the socket is ready within the time; forWriting also reports a failed connect through failed.
		bool WaitReady(NativeSocket socketHandle, bool forWriting, std::chrono::milliseconds timeout, bool* failed = nullptr)
		{
			const long long milliseconds = std::max<long long>(0, timeout.count());
			timeval wait{};
			wait.tv_sec = static_cast<decltype(wait.tv_sec)>(milliseconds / 1000);
			wait.tv_usec = static_cast<decltype(wait.tv_usec)>((milliseconds % 1000) * 1000);
			fd_set ready;
			fd_set broken;
			FD_ZERO(&ready);
			FD_ZERO(&broken);
			FD_SET(socketHandle, &ready);
			FD_SET(socketHandle, &broken);
#ifdef _WIN32
			const int highest = 0;   // ignored by Winsock
#else
			const int highest = socketHandle + 1;
#endif
			const int count = select(highest, forWriting ? nullptr : &ready, forWriting ? &ready : nullptr, &broken, &wait);
			if (failed != nullptr)
				*failed = (count > 0 && FD_ISSET(socketHandle, &broken) != 0);
			return (count > 0 && FD_ISSET(socketHandle, &ready) != 0);
		}

		std::chrono::milliseconds Until(Clock::time_point deadline)
		{
			return std::max(std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()));
		}
	}

	Handle ConnectLoopback(int port, std::chrono::milliseconds timeout, std::string& error)
	{
		if (!StartSockets())
		{
			error = "the socket library did not start";
			return kNoHandle;
		}
		const NativeSocket socketHandle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (socketHandle == kNativeNone || !SetNonBlocking(socketHandle))
		{
			if (socketHandle != kNativeNone)
				CloseNative(socketHandle);
			error = "no socket";
			return kNoHandle;
		}
		const sockaddr_in address = Loopback(port);
		bool connected = (connect(socketHandle, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof(address))) == 0);
		if (!connected && WouldBlock())
		{
			bool failed = false;
			connected = WaitReady(socketHandle, true, timeout, &failed) && !failed;
			if (connected)
			{
				int pending = 0;
				socklen_t length = static_cast<socklen_t>(sizeof(pending));
				connected = (getsockopt(socketHandle, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&pending), &length) == 0 && pending == 0);
			}
		}
		if (!connected)
		{
			CloseNative(socketHandle);
			error = "nothing listens on 127.0.0.1:" + std::to_string(port);
			return kNoHandle;
		}
		return static_cast<Handle>(socketHandle);
	}

	Handle ListenLoopback(int& port, std::string& error)
	{
		if (!StartSockets())
		{
			error = "the socket library did not start";
			return kNoHandle;
		}
		const NativeSocket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (listener == kNativeNone)
		{
			error = "no socket";
			return kNoHandle;
		}
		sockaddr_in address = Loopback(port);
		socklen_t length = static_cast<socklen_t>(sizeof(address));
		const bool listening = bind(listener, reinterpret_cast<const sockaddr*>(&address), static_cast<int>(sizeof(address))) == 0
			&& listen(listener, 4) == 0
			&& getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) == 0
			&& SetNonBlocking(listener);
		if (!listening)
		{
			CloseNative(listener);
			error = "port " + std::to_string(port) + " on 127.0.0.1 is taken";
			return kNoHandle;
		}
		port = ntohs(address.sin_port);
		return static_cast<Handle>(listener);
	}

	Handle AcceptOne(Handle listener, std::chrono::milliseconds timeout)
	{
		if (!WaitReady(Native(listener), false, timeout))
			return kNoHandle;
		const NativeSocket accepted = accept(Native(listener), nullptr, nullptr);
		if (accepted == kNativeNone)
			return kNoHandle;
		if (!SetNonBlocking(accepted))
		{
			CloseNative(accepted);
			return kNoHandle;
		}
		return static_cast<Handle>(accepted);
	}

	bool SendAll(Handle handle, std::string_view bytes, Clock::time_point deadline, std::string& error)
	{
		std::size_t done = 0;
		while (done < bytes.size())
		{
			const std::size_t chunk = std::min<std::size_t>(bytes.size() - done, 32 * 1024);
#ifdef _WIN32
			const TransferSize sent = send(Native(handle), bytes.data() + done, static_cast<int>(chunk), 0);
#else
			const TransferSize sent = send(Native(handle), bytes.data() + done, chunk, MSG_NOSIGNAL);
#endif
			if (sent > 0)
			{
				done += static_cast<std::size_t>(sent);
				continue;
			}
			if (!WouldBlock())
			{
				error = "connection closed";
				return false;
			}
			if (Clock::now() >= deadline || !WaitReady(Native(handle), true, Until(deadline)))
			{
				error = "timeout";
				return false;
			}
		}
		return true;
	}

	Received ReceiveSome(Handle handle, std::string& received, std::chrono::milliseconds timeout)
	{
		if (!WaitReady(Native(handle), false, timeout))
			return Received::Timeout;
		char block[8192];
#ifdef _WIN32
		const TransferSize count = recv(Native(handle), block, static_cast<int>(sizeof(block)), 0);
#else
		const TransferSize count = recv(Native(handle), block, sizeof(block), 0);
#endif
		if (count > 0)
		{
			received.append(block, static_cast<std::size_t>(count));
			return Received::Data;
		}
		if (count == 0)
			return Received::Closed;
		return (WouldBlock() ? Received::Timeout : Received::Failed);
	}

	void CloseHandle(Handle handle)
	{
		if (handle != kNoHandle)
			CloseNative(Native(handle));
	}
}
