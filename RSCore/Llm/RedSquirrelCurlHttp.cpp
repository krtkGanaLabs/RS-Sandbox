// The HTTPS transport on Linux and macOS: libcurl, which every one of them has. It honours the
// proxy settings in the environment (https_proxy, no_proxy) and the system certificates.
#include <curl/curl.h>

#include <mutex>

#include "RedSquirrelHttp.h"

namespace redsquirrel
{
	namespace
	{
		struct Transfer
		{
			CURL* curl = nullptr;
			const ChunkHandler* onChunk = nullptr;
			const std::atomic<bool>* cancel = nullptr;
			HttpResponse response;
		};

		size_t OnBody(char* data, size_t size, size_t count, void* user)
		{
			Transfer& transfer = *static_cast<Transfer*>(user);
			const size_t bytes = size * count;
			long status = 0;
			curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &status);
			// A successful body goes to the stream; an error body is kept for the message.
			if (transfer.onChunk != nullptr && *transfer.onChunk && status >= 200 && status < 300)
				return (*transfer.onChunk)(std::string_view(data, bytes)) ? bytes : 0;
			transfer.response.body.append(data, bytes);
			return bytes;
		}

		int OnProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
		{
			const Transfer& transfer = *static_cast<const Transfer*>(user);
			return (transfer.cancel != nullptr && transfer.cancel->load(std::memory_order_acquire)) ? 1 : 0;
		}

		class CurlTransport : public HttpTransport
		{
		public:
			CurlTransport()
			{
				static std::once_flag started;
				std::call_once(started, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
			}

			HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
			{
				Transfer transfer;
				transfer.curl = curl_easy_init();
				if (transfer.curl == nullptr)
					return { 0, {}, "libcurl could not start a request" };
				transfer.onChunk = &onChunk;
				transfer.cancel = cancel;
				curl_slist* headers = curl_slist_append(nullptr, "Expect:");   // no 100-continue round trip
				for (const auto& [name, value] : request.headers)
					headers = curl_slist_append(headers, (name + ": " + value).c_str());
				curl_easy_setopt(transfer.curl, CURLOPT_URL, request.url.c_str());
				curl_easy_setopt(transfer.curl, CURLOPT_HTTPHEADER, headers);
				if (request.method == "GET")
					curl_easy_setopt(transfer.curl, CURLOPT_HTTPGET, 1L);
				else
				{
					curl_easy_setopt(transfer.curl, CURLOPT_POSTFIELDS, request.body.data());
					curl_easy_setopt(transfer.curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request.body.size()));
				}
				curl_easy_setopt(transfer.curl, CURLOPT_TIMEOUT, static_cast<long>(request.timeoutSeconds));
				curl_easy_setopt(transfer.curl, CURLOPT_CONNECTTIMEOUT, 30L);
				curl_easy_setopt(transfer.curl, CURLOPT_NOSIGNAL, 1L);   // safe on worker threads
				curl_easy_setopt(transfer.curl, CURLOPT_WRITEFUNCTION, OnBody);
				curl_easy_setopt(transfer.curl, CURLOPT_WRITEDATA, &transfer);
				curl_easy_setopt(transfer.curl, CURLOPT_NOPROGRESS, 0L);
				curl_easy_setopt(transfer.curl, CURLOPT_XFERINFOFUNCTION, OnProgress);
				curl_easy_setopt(transfer.curl, CURLOPT_XFERINFODATA, &transfer);
				const CURLcode result = curl_easy_perform(transfer.curl);
				long status = 0;
				curl_easy_getinfo(transfer.curl, CURLINFO_RESPONSE_CODE, &status);
				transfer.response.status = static_cast<int>(status);
				if (result == CURLE_ABORTED_BY_CALLBACK)
					transfer.response.error = "cancelled";
				else if (result != CURLE_OK && !(result == CURLE_WRITE_ERROR && status >= 200 && status < 300))
				{
					transfer.response.error = curl_easy_strerror(result);
					if (status == 0)
						transfer.response.status = 0;
				}
				curl_slist_free_all(headers);
				curl_easy_cleanup(transfer.curl);
				return transfer.response;
			}
		};
	}

	std::unique_ptr<HttpTransport> MakeSystemTransport()
	{
		return std::make_unique<CurlTransport>();
	}
}
