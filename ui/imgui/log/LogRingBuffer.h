#pragma once

// Fixed-size history for the GUI. Every access is under the lock: the GUI takes
// a snapshot instead of reading the live vector, which the original
// GEAR buffer allowed while another thread was writing it.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "LogMessage.h"

class LogRingBuffer
{
public:
	explicit LogRingBuffer(size_t capacity)
		: entries(capacity)
	{
	}

	void Push(LogMessage message)
	{
		std::lock_guard lock(mutex);
		entries[writeIndex] = std::move(message);
		writeIndex = (writeIndex + 1) % entries.size();
		if (count < entries.size())
			++count;
		sequence.fetch_add(1, std::memory_order_release);
	}

	// Changes whenever a message is added. Compare before taking a snapshot so a
	// GUI redraws its copy only when there is something new.
	uint64_t Sequence() const { return sequence.load(std::memory_order_acquire); }

	// Oldest first, at most maxCount of the newest messages.
	std::vector<LogMessage> Snapshot(size_t maxCount = SIZE_MAX) const
	{
		std::lock_guard lock(mutex);
		const size_t taken = (maxCount < count) ? maxCount : count;
		std::vector<LogMessage> copy;
		copy.reserve(taken);
		const size_t start = (writeIndex + entries.size() - taken) % entries.size();
		for (size_t offset = 0; offset < taken; ++offset)
			copy.push_back(entries[(start + offset) % entries.size()]);
		return copy;
	}

	void Clear()
	{
		std::lock_guard lock(mutex);
		writeIndex = 0;
		count = 0;
		sequence.fetch_add(1, std::memory_order_release);
	}

private:
	mutable std::mutex mutex;
	std::vector<LogMessage> entries;
	size_t writeIndex = 0;
	size_t count = 0;
	std::atomic<uint64_t> sequence{ 0 };
};
