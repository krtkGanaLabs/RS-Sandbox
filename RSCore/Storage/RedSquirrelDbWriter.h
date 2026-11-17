#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	// The only thread that writes to one Database (threading model, rule 2). Everyone else sends work and gets a
	// future. Reads stay on the per-thread connections of Database::ForThisThread().
	//
	// Ordering: jobs run strictly in the order they were queued. The work runs on the writer thread with the
	// writer's own connection; it must not keep the Connection reference after it returns and must not block on
	// other services.
	//
	// Grouping: short jobs that are queued together run in ONE transaction (each inside a savepoint, so a job that
	// throws undoes only itself and its future carries the exception). Work that sees its future complete has been
	// committed.
	//
	// Long writes: WriteChunked runs alone and calls YieldPoint() between whole units; the open part commits once
	// it has run past the budget, or early when short writes are waiting, and those run between two parts, so a short
	// write never waits for the end of a long one. They may therefore overtake the running long write (never each
	// other, and never a Flush). Not committed work rolls back if the job throws.
	//
	// Lifetime: Stop() (also the destructor) runs what is queued, then ends the thread. Write after Stop returns a
	// future that already holds an exception.
	class DbWriter
	{
	public:
		explicit DbWriter(Database& database);
		~DbWriter();
		DbWriter(const DbWriter&) = delete;
		DbWriter& operator=(const DbWriter&) = delete;

		// label: what the write is, for the log and the slow-scope names; a string literal.
		std::future<void> Write(std::function<void(Connection&)> work, const char* label);

		// Like Write, for a caller that does not wait: a failure is written to the log.
		std::future<void> WriteDetached(std::function<void(Connection&)> work, const char* label);

		// All the works in one transaction, in order, or none of them (one throws: all undone, the future throws).
		std::future<void> WriteBatch(std::vector<std::function<void(Connection&)>> works, const char* label);

		// Like Write, but alone and in parts: the work calls YieldPoint() between units. The future completes
		// after the last part commits.
		std::future<void> WriteChunked(std::function<void(Connection&)> work, const char* label,
			std::chrono::milliseconds partBudget = std::chrono::milliseconds(150));

		// Call from inside a WriteChunked work only; elsewhere it does nothing. True when it committed a part.
		// The open part commits once it ran past the budget, or after about 20 ms when short writes are waiting; the
		// short writes then run before the next part begins. force: commit now (a unit that ends a step of the write).
		bool YieldPoint();
		bool YieldPoint(bool force);

		// Returns when every write queued before this call is done.
		void Flush();

		// Runs what is queued, then ends the thread. Idempotent.
		void Stop();

		bool OnWriterThread() const { return (std::this_thread::get_id() == writerId.load()); }
		std::size_t QueuedCount() const;

	private:
		struct Job
		{
			std::vector<std::function<void(Connection&)>> works;
			const char* label = "";
			std::promise<void> done;
			bool chunked = false;
			bool logFailure = false;   // WriteDetached: nobody may be waiting to see the exception
			bool barrier = false;   // Flush: no work, just completes in order
			std::chrono::milliseconds partBudget{ 150 };
		};

		std::future<void> Enqueue(Job job);
		void Loop();
		void RunGroup(Connection& connection, std::vector<Job>& group);
		bool ShortWritesWaiting() const;
		void RunWaitingShortWrites(Connection& connection);
		void RunChunked(Connection& connection, Job& job);
		static void Fail(Job& job, std::exception_ptr problem);

		Database& database;
		mutable std::mutex mutex;
		std::condition_variable wake;
		std::deque<Job> queue;
		bool stopping = false;
		std::atomic<std::thread::id> writerId{};
		WriteParts* activeParts = nullptr;   // writer thread only
		ThreadOwner owner;
		std::thread thread;
	};
}
