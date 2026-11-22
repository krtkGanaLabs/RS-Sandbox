#include "RedSquirrelClipboardQueue.h"

#include <exception>
#include <string>
#include <utility>

#include "RedSquirrelActionLog.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMostResultsKept = 64;   // a UI that never takes them must not grow the queue without end

		// The one action log entry per clipboard write (RedSquirrelActionLog.h): the size and who asked, never the text.
		void RecordClipboardWrite(std::size_t bytes, const ClipboardWriteOutcome& outcome, std::chrono::steady_clock::time_point started)
		{
			ActionEntry entry;
			entry.source = ActionSource::Person;   // a copy is always a click; the writer thread is only where it runs
			entry.kind = ActionKind::Clipboard;
			entry.target = "clipboard";
			entry.result = (outcome.verified ? std::string("ok") : ("not verified: " + outcome.note.substr(0, 120)));
			entry.durationMillis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
			entry.note = std::to_string(bytes) + " bytes, " + std::to_string(outcome.attempts) + " attempt(s)";
			ActionRecord(std::move(entry));
		}
	}

	ClipboardWriteQueue::ClipboardWriteQueue(WriteFunction writeFunction, bool runOnCallerThread)
		: write(std::move(writeFunction)), onCallerThread(runOnCallerThread)
	{
	}

	ClipboardWriteQueue::~ClipboardWriteQueue()
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			stopping = true;
		}
		wake.notify_all();
		if (worker.joinable())
			worker.join();
	}

	void ClipboardWriteQueue::PushResult(ClipboardWriteResult result)
	{
		results.push_back(std::move(result));
		while (results.size() > kMostResultsKept)
			results.pop_front();
	}

	std::uint64_t ClipboardWriteQueue::Submit(std::string text)
	{
		if (onCallerThread)
		{
			std::uint64_t sequence = 0;
			{
				std::lock_guard<std::mutex> guard(lock);
				sequence = ++newestSequence;
			}
			ClipboardWriteResult result;
			result.sequence = sequence;
			result.bytes = text.size();
			const std::chrono::steady_clock::time_point started = ActionClock();
			result.outcome = write(text, [] { return true; });
			RecordClipboardWrite(text.size(), result.outcome, started);
			{
				std::lock_guard<std::mutex> guard(lock);
				PushResult(std::move(result));
			}
			return sequence;
		}
		std::uint64_t sequence = 0;
		{
			std::lock_guard<std::mutex> guard(lock);
			if (waitingSequence != 0)
			{
				// Never started, and already replaced.
				ClipboardWriteResult dropped;
				dropped.sequence = waitingSequence;
				dropped.bytes = waitingText.size();
				dropped.superseded = true;
				dropped.outcome.note = "replaced by a newer write before it started";
				PushResult(std::move(dropped));
			}
			sequence = ++newestSequence;
			newestText = text;
			newestFinished = false;
			waitingSequence = sequence;
			waitingText = std::move(text);
			if (!worker.joinable())
				worker = std::thread([this] { Work(); });
		}
		wake.notify_one();
		return sequence;
	}

	void ClipboardWriteQueue::Work()
	{
		std::unique_lock<std::mutex> guard(lock);
		for (;;)
		{
			wake.wait(guard, [this] { return stopping || waitingSequence != 0; });
			if (stopping)
				break;
			const std::uint64_t sequence = waitingSequence;
			const std::string text = std::move(waitingText);
			waitingSequence = 0;
			waitingText.clear();
			writing = true;
			guard.unlock();
			const StillWanted stillWanted = [this, sequence]
			{
				std::lock_guard<std::mutex> inner(lock);
				return (!stopping && newestSequence == sequence);
			};
			const std::chrono::steady_clock::time_point started = ActionClock();
			ClipboardWriteOutcome outcome;
			try
			{
				outcome = write(text, stillWanted);
			}
			catch (const std::exception& problem)
			{
				outcome.note = std::string("the write threw: ") + problem.what();   // else the thread ends the process and WaitUntilIdle never returns
			}
			catch (...)
			{
				outcome.note = "the write threw an unknown error";
			}
			RecordClipboardWrite(text.size(), outcome, started);
			guard.lock();
			writing = false;
			ClipboardWriteResult result;
			result.sequence = sequence;
			result.bytes = text.size();
			result.superseded = (newestSequence != sequence);
			result.outcome = std::move(outcome);
			PushResult(std::move(result));
			if (newestSequence == sequence)
				newestFinished = true;
			idle.notify_all();
		}
		idle.notify_all();
	}

	bool ClipboardWriteQueue::TakeResult(ClipboardWriteResult& result)
	{
		std::lock_guard<std::mutex> guard(lock);
		if (results.empty())
			return false;
		result = std::move(results.front());
		results.pop_front();
		return true;
	}

	bool ClipboardWriteQueue::NewestUnfinishedText(std::string& text) const
	{
		std::lock_guard<std::mutex> guard(lock);
		if (newestFinished)
			return false;
		text = newestText;
		return true;
	}

	void ClipboardWriteQueue::WaitUntilIdle()
	{
		std::unique_lock<std::mutex> guard(lock);
		idle.wait(guard, [this] { return stopping || (waitingSequence == 0 && !writing); });
	}
}
