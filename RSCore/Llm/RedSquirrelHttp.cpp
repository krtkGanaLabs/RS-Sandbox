#include "RedSquirrelHttp.h"

#include <algorithm>
#include <chrono>
#include <thread>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		bool Retryable(int status)
		{
			return status == 429 || status == 500 || status == 502 || status == 503 || status == 504 || status == 529;
		}

#if !defined(_WIN32) && !defined(REDSQUIRREL_HAVE_CURL)
		class MissingTransport : public HttpTransport
		{
		public:
			HttpResponse Post(const HttpRequest&, const ChunkHandler&, const std::atomic<bool>*) override
			{
				return { 0, {}, "No HTTPS transport is built for this platform" };
			}
		};
#endif
	}

#if !defined(_WIN32) && !defined(REDSQUIRREL_HAVE_CURL)
	std::unique_ptr<HttpTransport> MakeSystemTransport()
	{
		return std::make_unique<MissingTransport>();
	}
#endif

	HttpResponse PostWithRetries(HttpTransport& transport, const HttpRequest& request, const ChunkHandler& onChunk,
		const std::atomic<bool>* cancel, const RetryPolicy& policy, const std::function<void(double seconds)>& sleep)
	{
		double delay = policy.firstDelaySeconds;
		HttpResponse response;
		for (int attempt = 0; attempt <= policy.maxRetries; ++attempt)
		{
			bool received = false;
			const ChunkHandler counting = onChunk ? ChunkHandler([&](std::string_view chunk) { received = true; return onChunk(chunk); }) : ChunkHandler();
			response = transport.Post(request, counting, cancel);
			const bool failedToConnect = response.status == 0 && !response.error.empty();
			if (cancel != nullptr && cancel->load(std::memory_order_acquire))
				return response;
			if ((!failedToConnect && !Retryable(response.status)) || received || attempt == policy.maxRetries)
				return response;
			Log(LogLevel::Warning, "Model server answered " + std::to_string(response.status) + (response.error.empty() ? "" : " (" + response.error + ")") +
				", trying again in " + std::to_string(static_cast<int>(delay)) + " s");
			if (sleep)
				sleep(delay);
			else
				std::this_thread::sleep_for(std::chrono::duration<double>(delay));
			delay = (std::min)(delay * 2.0, 16.0);
		}
		return response;
	}

	std::string JoinUrl(std::string_view base, std::string_view path)
	{
		while (!base.empty() && base.back() == '/')
			base.remove_suffix(1);
		while (!path.empty() && path.front() == '/')
			path.remove_prefix(1);
		return (std::string(base) + "/" + std::string(path));
	}

	void SseReader::Feed(std::string_view chunk, const std::function<void(std::string_view data)>& onData)
	{
		partial.append(chunk);
		std::size_t start = 0;
		for (std::size_t end = partial.find('\n'); end != std::string::npos; end = partial.find('\n', start))
		{
			std::string_view line(partial.data() + start, end - start);
			start = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			if (line.substr(0, 5) != "data:")
				continue;
			line.remove_prefix(5);
			while (!line.empty() && line.front() == ' ')
				line.remove_prefix(1);
			if (!line.empty() && line != "[DONE]")
				onData(line);
		}
		partial.erase(0, start);
	}
}
