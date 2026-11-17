// The HTTPS transport on Windows: WinHTTP, part of Windows, so no extra library. It uses the
// system proxy settings and certificate store, like the rest of APACE.
#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

#include <string>
#include <vector>

#include "RedSquirrelHttp.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		// Closes a WinHTTP handle on every way out.
		class InternetHandle
		{
		public:
			explicit InternetHandle(HINTERNET handle) : handle(handle) {}
			~InternetHandle() { if (handle != nullptr) WinHttpCloseHandle(handle); }
			InternetHandle(const InternetHandle&) = delete;
			InternetHandle& operator=(const InternetHandle&) = delete;

			HINTERNET Get() const { return handle; }
			explicit operator bool() const { return handle != nullptr; }

		private:
			HINTERNET handle = nullptr;
		};

		std::wstring Widen(const std::string& text)
		{
			if (text.empty())
				return {};
			const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			std::wstring wide(static_cast<std::size_t>(length), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		}

		std::string Failure(const char* step)
		{
			const DWORD code = GetLastError();
			std::string reason;
			switch (code)
			{
			case ERROR_WINHTTP_TIMEOUT: reason = "timed out"; break;
			case ERROR_WINHTTP_NAME_NOT_RESOLVED: reason = "server name not found"; break;
			case ERROR_WINHTTP_CANNOT_CONNECT: reason = "could not connect"; break;
			case ERROR_WINHTTP_CONNECTION_ERROR: reason = "connection lost"; break;
			case ERROR_WINHTTP_SECURE_FAILURE: reason = "certificate or TLS problem"; break;
			case ERROR_WINHTTP_OPERATION_CANCELLED: reason = "cancelled"; break;
			default: reason = "error " + std::to_string(code); break;
			}
			return (std::string(step) + " failed: " + reason);
		}

		class WinHttpTransport : public HttpTransport
		{
		public:
			HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
			{
				AssertNotUiThread("network");
				HttpResponse response;
				const std::wstring url = Widen(request.url);
				URL_COMPONENTS parts{};
				parts.dwStructSize = sizeof(parts);
				parts.dwHostNameLength = static_cast<DWORD>(-1);
				parts.dwUrlPathLength = static_cast<DWORD>(-1);
				parts.dwExtraInfoLength = static_cast<DWORD>(-1);
				if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts))
				{
					response.error = "The model server address is not valid: " + request.url;
					return response;
				}
				const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
				std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
				if (parts.lpszExtraInfo != nullptr)
					path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

				const InternetHandle session(WinHttpOpen(L"RedSquirrel/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
					WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
				if (!session)
				{
					response.error = Failure("Opening WinHTTP");
					return response;
				}
				const int timeoutMs = request.timeoutSeconds * 1000;
				WinHttpSetTimeouts(session.Get(), timeoutMs, timeoutMs, timeoutMs, timeoutMs);

				const InternetHandle connection(WinHttpConnect(session.Get(), host.c_str(), parts.nPort, 0));
				if (!connection)
				{
					response.error = Failure("Connecting");
					return response;
				}
				const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
				const InternetHandle call(WinHttpOpenRequest(connection.Get(), request.method == "GET" ? L"GET" : L"POST", path.c_str(), nullptr,
					WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
				if (!call)
				{
					response.error = Failure("Opening the request");
					return response;
				}

				std::string headerText;
				for (const auto& [name, value] : request.headers)
					headerText += name + ": " + value + "\r\n";
				const std::wstring headers = Widen(headerText);
				const DWORD bodyBytes = static_cast<DWORD>(request.body.size());
				// A company proxy may ask who is calling (407): answer once with the Windows sign-in, so no
				// password is stored and nothing is asked of the person.
				DWORD logonPolicy = WINHTTP_AUTOLOGON_SECURITY_LEVEL_LOW;
				WinHttpSetOption(call.Get(), WINHTTP_OPTION_AUTOLOGON_POLICY, &logonPolicy, sizeof(logonPolicy));
				DWORD status = 0;
				for (int attempt = 0; attempt < 2; ++attempt)
				{
					if (!WinHttpSendRequest(call.Get(), headers.c_str(), static_cast<DWORD>(-1L),
							const_cast<char*>(request.body.data()), bodyBytes, bodyBytes, 0))
					{
						response.error = Failure("Sending");
						return response;
					}
					if (!WinHttpReceiveResponse(call.Get(), nullptr))
					{
						response.error = Failure("Waiting for the answer");
						return response;
					}
					DWORD statusBytes = sizeof(status);
					WinHttpQueryHeaders(call.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
						WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusBytes, WINHTTP_NO_HEADER_INDEX);
					DWORD supported = 0, preferred = 0, target = 0;
					if (status != HTTP_STATUS_PROXY_AUTH_REQ || attempt > 0
						|| !WinHttpQueryAuthSchemes(call.Get(), &supported, &preferred, &target)
						|| !WinHttpSetCredentials(call.Get(), WINHTTP_AUTH_TARGET_PROXY, preferred, nullptr, nullptr, nullptr))
						break;
				}
				response.status = static_cast<int>(status);
				const bool streamBody = onChunk && status >= 200 && status < 300;

				// Each read returns as soon as data arrives, so cancel is seen between pieces; a silent
				// server is bounded by the timeout.
				std::vector<char> buffer;
				for (;;)
				{
					if (cancel != nullptr && cancel->load(std::memory_order_acquire))
					{
						response.error = "Cancelled";
						return response;
					}
					DWORD available = 0;
					if (!WinHttpQueryDataAvailable(call.Get(), &available))
					{
						response.error = Failure("Reading the answer");
						return response;
					}
					if (available == 0)
						break;
					buffer.resize(available);
					DWORD read = 0;
					if (!WinHttpReadData(call.Get(), buffer.data(), available, &read))
					{
						response.error = Failure("Reading the answer");
						return response;
					}
					if (read == 0)
						break;
					const std::string_view piece(buffer.data(), read);
					if (streamBody)
					{
						if (!onChunk(piece))
							break;
					}
					else
					{
						response.body.append(piece);
					}
				}
				return response;
			}
		};
	}

	std::unique_ptr<HttpTransport> MakeSystemTransport()
	{
		return std::make_unique<WinHttpTransport>();
	}
}

#endif
