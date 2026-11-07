#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>

namespace redsquirrel
{
	// How another thread talks to a running worker without touching its state: it leaves ONE request,
	// and only the worker takes and answers it, at a point where that is safe.
	//
	//   Closed -> Open: the worker opens it when its work starts (use Mailbox::OpenScope).
	//   Empty -> Pending: Send leaves a request. Pending -> Processing: the worker takes it.
	//   Processing -> Done: the worker answers; Send returns the answer.
	//
	// The sender waits in real time. A request not taken in time is withdrawn; one already being
	// processed is waited for. Closing answers a pending request with the closing reply, so a sender
	// never hangs on work that has ended.
	template <typename Request, typename Reply>
	class Mailbox
	{
	public:
		enum class Outcome { Answered, Closed, NotTaken, Busy };

		struct Result
		{
			Outcome outcome = Outcome::Closed;
			Reply reply{};
		};

		// --- sender side
		Result Send(Request request, std::chrono::milliseconds wait)
		{
			std::unique_lock<std::mutex> lock(mutex);
			if (state == State::Closed)
				return { Outcome::Closed, closingReply };
			if (state != State::Empty)
				return { Outcome::Busy, {} };
			pending = std::move(request);
			state = State::Pending;
			changed.notify_all();
			const bool taken = changed.wait_for(lock, wait, [this] { return state != State::Pending; });
			if (!taken)
			{
				pending.reset();
				state = State::Empty;   // withdrawn: the worker never saw it
				return { Outcome::NotTaken, {} };
			}
			changed.wait(lock, [this] { return answer.has_value() || state == State::Closed; });
			if (!answer)
				return { Outcome::Closed, closingReply };   // closed while processing, without an answer
			// An answer counts even when the worker closed right after giving it.
			Reply reply = std::move(*answer);
			answer.reset();
			if (state == State::Done)
				state = State::Empty;
			return { Outcome::Answered, std::move(reply) };
		}

		// --- worker side
		void Open()
		{
			std::lock_guard<std::mutex> lock(mutex);
			state = State::Empty;
			pending.reset();
			answer.reset();
		}

		void Close(Reply reply)
		{
			std::lock_guard<std::mutex> lock(mutex);
			closingReply = std::move(reply);
			pending.reset();
			state = State::Closed;
			changed.notify_all();
		}

		// A request waits to be taken.
		bool HasRequest() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return state == State::Pending;
		}

		// The request, if one waits; from now on its sender waits for Answer.
		std::optional<Request> Take()
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (state != State::Pending)
				return std::nullopt;
			state = State::Processing;
			changed.notify_all();
			std::optional<Request> request = std::move(pending);
			pending.reset();
			return request;
		}

		void Answer(Reply reply)
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (state != State::Processing)
				return;
			answer = std::move(reply);
			state = State::Done;
			changed.notify_all();
		}

		// Opens for a scope and closes on every way out of it.
		class OpenScope
		{
		public:
			OpenScope(Mailbox& box, Reply closing) : box(box), closing(std::move(closing)) { box.Open(); }
			~OpenScope() { box.Close(std::move(closing)); }
			OpenScope(const OpenScope&) = delete;
			OpenScope& operator=(const OpenScope&) = delete;

		private:
			Mailbox& box;
			Reply closing;
		};

	private:
		enum class State { Closed, Empty, Pending, Processing, Done };

		mutable std::mutex mutex;
		std::condition_variable changed;
		State state = State::Closed;
		std::optional<Request> pending;
		std::optional<Reply> answer;
		Reply closingReply{};
	};

	// A note sent to a running flow, e.g. "also check the header", and what became of it.
	using SteeringMailbox = Mailbox<std::string, std::string>;
}
