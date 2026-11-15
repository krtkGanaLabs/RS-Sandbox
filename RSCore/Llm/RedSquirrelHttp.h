#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace redsquirrel
{
	struct HttpRequest
	{
		std::string url;   // https://, or http:// for a model server on the local network
		std::vector<std::pair<std::string, std::string>> headers;
		std::string body;
		int timeoutSeconds = 120;
		std::string method = "POST";   // "GET" for a health check; a GET carries no body (last, so brace-initialised requests keep working)
	};

	struct HttpResponse
	{
		int status = 0;      // 0 when no answer came back
		std::string body;    // the error text on a failed status; empty when streamed
		std::string error;   // could not connect, cancelled, timed out
	};

	// Receives the response body in pieces while it arrives; false stops reading.
	using ChunkHandler = std::function<bool(std::string_view chunk)>;

	// One POST (or GET, see HttpRequest::method). WinHTTP on Windows, libcurl on Linux and macOS (system proxy and certificates included);
	// tests use recorded replies.
	class HttpTransport
	{
	public:
		virtual ~HttpTransport() = default;
		// With onChunk, a successful body goes to it piece by piece instead of into the response.
		virtual HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) = 0;
	};

	// The transport of this platform; on platforms without one every request fails with a reason.
	std::unique_ptr<HttpTransport> MakeSystemTransport();

	struct RetryPolicy
	{
		int maxRetries = 3;
		double firstDelaySeconds = 1.0;   // doubles each time, at most 16 s
	};

	// Retries overload and rate limits (429, 500, 502, 503, 504, 529) and failed connections. A
	// streamed request is only retried while nothing has arrived yet.
	HttpResponse PostWithRetries(HttpTransport& transport, const HttpRequest& request, const ChunkHandler& onChunk,
		const std::atomic<bool>* cancel, const RetryPolicy& policy, const std::function<void(double seconds)>& sleep = nullptr);

	// base + "/" + path, with exactly one slash between them.
	std::string JoinUrl(std::string_view base, std::string_view path);

	// Turns a server-sent event stream into its "data:" payloads, across chunk boundaries.
	class SseReader
	{
	public:
		void Feed(std::string_view chunk, const std::function<void(std::string_view data)>& onData);

	private:
		std::string partial;
	};
}
