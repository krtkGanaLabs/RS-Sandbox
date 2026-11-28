#pragma once

#include <cstddef>
#include <deque>
#include <string>
#include <utility>

namespace redsquirrel
{
	// Requests that arrive while one task of a place is still running: none is silently dropped.
	//   - A read waits behind the running task; a newer read of the same kind replaces a queued one (the latest wins),
	//     unless a write was queued after it (the read must then come after that write).
	//   - A write is never coalesced and runs in the order it came. It is refused when the same operation (its
	//     exclusive tag) is already running or queued, or when the queue is full; the refusal says why.
	// Not thread safe: the owner holds its own lock. Work is whatever the owner runs (a callable).
	template <typename Work>
	class RequestQueue
	{
	public:
		struct Request
		{
			std::string title;
			std::string kind;        // reads of one kind coalesce
			bool write = false;
			std::string exclusive;   // a write with this tag is refused while the same one runs or waits
			std::string key;         // handed on to the task hub
			Work work;
		};
		enum class Verdict { Queued, Replaced, Refused };
		struct Result
		{
			Verdict verdict = Verdict::Queued;
			std::string reason;      // set when refused
		};

		static constexpr std::size_t kMaxWaiting = 16;

		Result Offer(Request request)
		{
			if (request.write)
			{
				if (!request.exclusive.empty())
				{
					if (request.exclusive == runningExclusive)
						return Refuse(request.title + " is already running");
					for (const Request& waiting : waiting_)
						if (waiting.write && waiting.exclusive == request.exclusive)
							return Refuse(request.title + " is already waiting");
				}
				if (waiting_.size() >= kMaxWaiting)
					return Refuse("Too many Git actions are waiting (" + std::to_string(waiting_.size()) + "); " + request.title + " was not queued");
				waiting_.push_back(std::move(request));
				return { Verdict::Queued, std::string() };
			}
			for (std::size_t index = waiting_.size(); index > 0; --index)
			{
				Request& waiting = waiting_[index - 1];
				if (waiting.write)
					break;   // a write sits between: this read follows it
				if (waiting.kind == request.kind)
				{
					waiting = std::move(request);
					return { Verdict::Replaced, std::string() };
				}
			}
			if (waiting_.size() >= kMaxWaiting)
				return Refuse("Too many Git actions are waiting (" + std::to_string(waiting_.size()) + "); " + request.title + " was not queued");
			waiting_.push_back(std::move(request));
			return { Verdict::Queued, std::string() };
		}

		// The next request to run, if any; the owner starts it and tells Started so a conflicting write is refused meanwhile.
		bool Take(Request& out)
		{
			if (waiting_.empty())
				return false;
			out = std::move(waiting_.front());
			waiting_.pop_front();
			runningExclusive = out.write ? out.exclusive : std::string();
			return true;
		}

		void SetRunning(const std::string& exclusive) { runningExclusive = exclusive; }
		void Idle() { runningExclusive.clear(); }
		bool Empty() const { return waiting_.empty(); }
		std::size_t Size() const { return waiting_.size(); }
		const std::deque<Request>& Waiting() const { return waiting_; }

		// Where a request waits: 1 for the one that starts next; 0 when no request with this title waits.
		std::size_t PositionOf(const std::string& title) const
		{
			for (std::size_t index = 0; index < waiting_.size(); ++index)
				if (waiting_[index].title == title)
					return index;
			return 0;
		}

		// Takes back a request that has not started; false when none with this title waits. A running one is not touched.
		bool Withdraw(const std::string& title)
		{
			for (auto request = waiting_.begin(); request != waiting_.end(); ++request)
				if (request->title == title)
				{
					waiting_.erase(request);
					return true;
				}
			return false;
		}

	private:
		static Result Refuse(std::string reason) { return { Verdict::Refused, std::move(reason) }; }

		std::deque<Request> waiting_;
		std::string runningExclusive;
	};
}
