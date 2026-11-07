#pragma once

#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelHttp.h"

namespace redsquirrel
{
	// A transport for tests and offline runs: keeps every request it was sent (capture) and answers
	// with replies queued in advance (replay). No network.
	class RecordedTransport : public HttpTransport
	{
	public:
		struct Reply
		{
			int status = 200;
			std::string body;                  // the whole reply when not streamed, or an error body
			std::vector<std::string> chunks;   // the streamed body, piece by piece
			std::string error;                 // a transport failure instead of a reply
		};

		void Queue(Reply reply)
		{
			const std::scoped_lock lock(mutex);
			replies.push_back(std::move(reply));
		}

		std::vector<HttpRequest> Requests() const
		{
			const std::scoped_lock lock(mutex);
			return requests;
		}

		HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
		{
			Reply reply;
			{
				const std::scoped_lock lock(mutex);
				requests.push_back(request);
				if (replies.empty())
					return { 0, {}, "No recorded reply left" };
				reply = std::move(replies.front());
				replies.pop_front();
			}
			if (!reply.error.empty())
				return { 0, {}, reply.error };
			const bool success = reply.status >= 200 && reply.status < 300;
			if (!success || !onChunk)
			{
				std::string body = reply.body;
				for (const std::string& chunk : reply.chunks)
					body += chunk;
				return { reply.status, body, {} };
			}
			for (const std::string& chunk : reply.chunks)
			{
				if (cancel != nullptr && cancel->load(std::memory_order_acquire))
					return { reply.status, {}, "Cancelled" };
				if (!onChunk(chunk))
					break;
			}
			return { reply.status, {}, {} };
		}

	private:
		mutable std::mutex mutex;
		std::vector<HttpRequest> requests;
		std::deque<Reply> replies;
	};
}
