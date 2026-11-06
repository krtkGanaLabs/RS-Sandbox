#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "RedSquirrelLogMessage.h"

namespace redsquirrel
{
	// Fixed-size history for the GUI. Readers get a copy, never the live buffer.
	class RedSquirrelLogRingBuffer
	{
	public:
		explicit RedSquirrelLogRingBuffer(size_t capacity)
			: entries(capacity)
		{
		}

		void Push(RedSquirrelLogMessage message)
		{
			std::scoped_lock lock(mutex);
			entries[writeIndex] = std::move(message);
			writeIndex = (writeIndex + 1) % entries.size();
			if (count < entries.size())
				++count;
			sequence.fetch_add(1, std::memory_order_release);
		}

		// Changes whenever a message is added or the history is cleared.
		uint64_t Sequence() const { return sequence.load(std::memory_order_acquire); }

		// The newest `maxCount` messages, oldest first.
		std::vector<RedSquirrelLogMessage> Snapshot(size_t maxCount = SIZE_MAX) const
		{
			std::scoped_lock lock(mutex);
			const size_t taken = (maxCount < count) ? maxCount : count;
			std::vector<RedSquirrelLogMessage> copy;
			copy.reserve(taken);
			const size_t start = (writeIndex + entries.size() - taken) % entries.size();
			for (size_t offset = 0; offset < taken; ++offset)
				copy.push_back(entries[(start + offset) % entries.size()]);
			return copy;
		}

		void Clear()
		{
			std::scoped_lock lock(mutex);
			writeIndex = 0;
			count = 0;
			sequence.fetch_add(1, std::memory_order_release);
		}

	private:
		mutable std::mutex mutex;
		std::vector<RedSquirrelLogMessage> entries;
		size_t writeIndex = 0;
		size_t count = 0;
		std::atomic<uint64_t> sequence{ 0 };
	};
}
