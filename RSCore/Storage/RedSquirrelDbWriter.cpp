#include "RedSquirrelDbWriter.h"

#include <stdexcept>
#include <utility>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMostJobsPerTransaction = 64;
		constexpr std::chrono::milliseconds kLeastPartBeforeShortWrites{ 20 };
	}

	namespace
	{
		void LogFailure(const char* label, const std::exception_ptr& problem)
		{
			try
			{
				if (problem)
					std::rethrow_exception(problem);
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, std::string("Database write \"") + (label != nullptr ? label : "") + "\" failed: " + error.what());
			}
			catch (...)
			{
				Log(LogLevel::Warning, std::string("Database write \"") + (label != nullptr ? label : "") + "\" failed");
			}
		}
	}

	DbWriter::DbWriter(Database& databaseToUse)
		: database(databaseToUse)
	{
		thread = std::thread([this] { Loop(); });
	}

	DbWriter::~DbWriter()
	{
		Stop();
	}

	std::future<void> DbWriter::Enqueue(Job job)
	{
		std::future<void> result = job.done.get_future();
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (stopping)
			{
				job.done.set_exception(std::make_exception_ptr(std::runtime_error("the database writer is stopped")));
				return result;
			}
			queue.push_back(std::move(job));
		}
		wake.notify_one();
		return result;
	}

	std::future<void> DbWriter::Write(std::function<void(Connection&)> work, const char* label)
	{
		Job job;
		job.works.push_back(std::move(work));
		job.label = label;
		return Enqueue(std::move(job));
	}

	std::future<void> DbWriter::WriteDetached(std::function<void(Connection&)> work, const char* label)
	{
		Job job;
		job.works.push_back(std::move(work));
		job.label = label;
		job.logFailure = true;
		return Enqueue(std::move(job));
	}

	std::future<void> DbWriter::WriteBatch(std::vector<std::function<void(Connection&)>> works, const char* label)
	{
		Job job;
		job.works = std::move(works);
		job.label = label;
		return Enqueue(std::move(job));
	}

	std::future<void> DbWriter::WriteChunked(std::function<void(Connection&)> work, const char* label, std::chrono::milliseconds partBudget)
	{
		Job job;
		job.works.push_back(std::move(work));
		job.label = label;
		job.chunked = true;
		job.partBudget = partBudget;
		return Enqueue(std::move(job));
	}

	bool DbWriter::YieldPoint()
	{
		return YieldPoint(false);
	}

	bool DbWriter::YieldPoint(bool force)
	{
		if (!OnWriterThread() || activeParts == nullptr)
			return false;
		const bool early = (activeParts->RunningFor() >= kLeastPartBeforeShortWrites && ShortWritesWaiting());
		return activeParts->Boundary(force || early);
	}

	bool DbWriter::ShortWritesWaiting() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return (!queue.empty() && !queue.front().chunked && !queue.front().barrier);
	}

	void DbWriter::RunWaitingShortWrites(Connection& connection)
	{
		for (;;)
		{
			std::vector<Job> group;
			{
				std::lock_guard<std::mutex> lock(mutex);
				// Only the short writes in front: a Flush (barrier) and everything behind a long write keep their place.
				while (!queue.empty() && !queue.front().chunked && !queue.front().barrier && group.size() < kMostJobsPerTransaction)
				{
					group.push_back(std::move(queue.front()));
					queue.pop_front();
				}
			}
			if (group.empty())
				return;
			RunGroup(connection, group);
		}
	}

	void DbWriter::Flush()
	{
		if (OnWriterThread())
			return;   // a work waiting for its own queue would never finish
		Job job;
		job.barrier = true;
		Enqueue(std::move(job)).wait();
	}

	void DbWriter::Stop()
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopping = true;
		}
		wake.notify_all();
		if (thread.joinable() && thread.get_id() != std::this_thread::get_id())
			thread.join();
	}

	std::size_t DbWriter::QueuedCount() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return queue.size();
	}

	void DbWriter::Fail(Job& job, std::exception_ptr problem)
	{
		if (job.logFailure)
			LogFailure(job.label, problem);
		job.done.set_exception(std::move(problem));
	}

	void DbWriter::Loop()
	{
		SetThreadRoleName("db writer");
		writerId.store(std::this_thread::get_id());
		owner.Bind();
		for (;;)
		{
			std::vector<Job> group;
			{
				std::unique_lock<std::mutex> lock(mutex);
				wake.wait(lock, [this] { return (stopping || !queue.empty()); });
				if (queue.empty())
					break;   // stopping and drained
				// A chunked job runs alone; short jobs run together until the next chunked job or the cap.
				if (queue.front().chunked)
				{
					group.push_back(std::move(queue.front()));
					queue.pop_front();
				}
				else
				{
					while (!queue.empty() && !queue.front().chunked && group.size() < kMostJobsPerTransaction)
					{
						group.push_back(std::move(queue.front()));
						queue.pop_front();
					}
				}
			}
			Connection* connection = nullptr;
			try
			{
				owner.Assert("db writer loop");
				connection = &database.WriterConnection();
			}
			catch (...)
			{
				for (Job& job : group)
					Fail(job, std::current_exception());
				continue;
			}
			if (group.front().chunked)
				RunChunked(*connection, group.front());
			else
				RunGroup(*connection, group);
		}
		owner.Unbind();
	}

	void DbWriter::RunGroup(Connection& connection, std::vector<Job>& group)
	{
		// Barriers carry no work: they only complete in order.
		bool anyWork = false;
		for (const Job& job : group)
			anyWork = anyWork || !job.barrier;
		if (!anyWork)
		{
			for (Job& job : group)
				job.done.set_value();
			return;
		}
		std::vector<bool> succeeded(group.size(), false);
		std::vector<std::exception_ptr> problems(group.size());
		try
		{
			Transaction transaction(connection);
			for (std::size_t index = 0; index < group.size(); ++index)
			{
				Job& job = group[index];
				if (job.barrier)
				{
					succeeded[index] = true;
					continue;
				}
				connection.Execute("SAVEPOINT rs_write");
				try
				{
					for (auto& work : job.works)
						work(connection);
					connection.Execute("RELEASE rs_write");
					succeeded[index] = true;
				}
				catch (...)
				{
					problems[index] = std::current_exception();
					connection.Execute("ROLLBACK TO rs_write");
					connection.Execute("RELEASE rs_write");
				}
			}
			transaction.Commit();
		}
		catch (...)
		{
			// The transaction itself failed (busy, disk full): nothing of the group was saved.
			const std::exception_ptr problem = std::current_exception();
			for (std::size_t index = 0; index < group.size(); ++index)
				Fail(group[index], problems[index] ? problems[index] : problem);
			return;
		}
		for (std::size_t index = 0; index < group.size(); ++index)
		{
			if (succeeded[index])
				group[index].done.set_value();
			else
				Fail(group[index], problems[index]);
		}
	}

	void DbWriter::RunChunked(Connection& connection, Job& job)
	{
		try
		{
			WriteParts parts(connection, job.partBudget);
			parts.SetBetweenParts([this, &connection] { RunWaitingShortWrites(connection); });
			activeParts = &parts;
			try
			{
				for (auto& work : job.works)
					work(connection);
			}
			catch (...)
			{
				activeParts = nullptr;
				throw;
			}
			activeParts = nullptr;
			parts.Commit();
			job.done.set_value();
		}
		catch (...)
		{
			Fail(job, std::current_exception());
		}
	}
}
