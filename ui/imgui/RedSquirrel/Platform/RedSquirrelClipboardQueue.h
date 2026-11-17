#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace redsquirrel
{
	// What one write to the system clipboard came to (made by the injected write function).
	struct ClipboardWriteOutcome
	{
		bool verified = false;   // the text was read back from the clipboard and equals what was written
		int attempts = 0;
		std::string note;        // why not, for the log
	};

	// Reported back to the UI thread for every submitted write.
	struct ClipboardWriteResult
	{
		std::uint64_t sequence = 0;
		std::size_t bytes = 0;
		bool superseded = false;   // a newer write was submitted before this one finished (or started): only the newest text may stay
		ClipboardWriteOutcome outcome;
	};

	// Writes to the clipboard off the UI thread: newest request wins. A request that is still waiting when a newer one arrives is
	// dropped (reported as superseded); one that is being written is told through StillWanted so it can stop retrying.
	// Platform-free: the write itself is injected. With onCallerThread the write runs inside Submit (for platforms where it is cheap).
	class ClipboardWriteQueue
	{
	public:
		using StillWanted = std::function<bool()>;
		using WriteFunction = std::function<ClipboardWriteOutcome(const std::string& text, const StillWanted& stillWanted)>;

		ClipboardWriteQueue(WriteFunction write, bool onCallerThread);
		~ClipboardWriteQueue();
		ClipboardWriteQueue(const ClipboardWriteQueue&) = delete;
		ClipboardWriteQueue& operator=(const ClipboardWriteQueue&) = delete;

		// The sequence number of the request (1, 2, ...).
		std::uint64_t Submit(std::string text);
		// The oldest result not taken yet; false when there is none.
		bool TakeResult(ClipboardWriteResult& result);
		// The text of the newest request while its write has not finished; false when it has.
		bool NewestUnfinishedText(std::string& text) const;
		// Blocks until no request waits or is being written (tests, shutdown).
		void WaitUntilIdle();

	private:
		void Work();
		void PushResult(ClipboardWriteResult result);   // call with the lock held

		WriteFunction write;
		const bool onCallerThread;
		mutable std::mutex lock;
		std::condition_variable wake;
		std::condition_variable idle;
		std::thread worker;
		bool stopping = false;
		std::uint64_t newestSequence = 0;
		std::string newestText;
		bool newestFinished = true;
		std::uint64_t waitingSequence = 0;   // 0: nothing waits
		std::string waitingText;
		bool writing = false;
		std::deque<ClipboardWriteResult> results;
	};
}
