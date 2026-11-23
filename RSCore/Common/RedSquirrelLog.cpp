#include "RedSquirrelLog.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace redsquirrel
{
	namespace
	{
		struct QueuedLine
		{
			LogLevel level;
			std::string message;
		};

		// Never destroyed: a line logged while the program exits still finds a live mutex. LogShutdown() stops the
		// writer thread (an atexit hook calls it); later lines are written by the logging thread itself.
		struct LogState
		{
			std::mutex sinkMutex;   // short: guards sink, tap and the in-flight count; never held while a sink or tap runs
			std::condition_variable sinkIdle;   // signalled when a sink call ends; SetLogSink waits for a call in flight
			int sinkCallsInFlight = 0;
			LogSink sink;
			LogSink tap;
			std::atomic<int> sinkChangers{ 0 };   // SetLogSink/SetLogTap callers waiting: the writer lets them in between two lines

			std::mutex queueMutex;  // short: only the queue and its counters
			std::condition_variable lineQueued;
			std::condition_variable lineWritten;
			std::deque<QueuedLine> queue;
			unsigned long long linesQueued = 0;
			unsigned long long linesWritten = 0;
			unsigned long long linesDropped = 0;   // thrown away from a full queue, told in one line later
			bool writerRunning = false;
			bool writerStopping = false;
			bool writerExited = false;
			bool discardQueued = false;   // shutdown ran out of time: the rest of the queue is thrown away
			std::condition_variable writerExitedSignal;
			std::thread writer;
			std::thread::id writerId;
		};

		constexpr std::size_t MaxQueuedLines = 4096;   // a flood drops the oldest lines, never blocks a caller

		const char* LevelName(LogLevel level)
		{
			switch (level)
			{
			case LogLevel::Debug: return "DEBUG";
			case LogLevel::Info: return "INFO";
			case LogLevel::Warning: return "WARN";
			case LogLevel::Error: return "ERROR";
			}
			return "INFO";
		}

		// Copies the sink and tap under the lock and calls them after releasing it, so a sink that logs or takes its own
		// locks cannot deadlock on ours. Calls stay one at a time, and SetLogSink still waits for a call in flight.
		// dropIfBusy: after shutdown a line from inside a running sink is dropped instead of waiting for itself.
		bool CallSinks(LogState& state, LogLevel level, std::string_view message, bool dropIfBusy)
		{
			LogSink sink;
			LogSink tap;
			{
				std::unique_lock<std::mutex> lock(state.sinkMutex);
				if (dropIfBusy && state.sinkCallsInFlight > 0)
					return false;
				state.sinkIdle.wait(lock, [&state] { return (state.sinkCallsInFlight == 0); });
				sink = state.sink;
				tap = state.tap;
				++state.sinkCallsInFlight;
			}
			struct CallEnd
			{
				LogState& state;
				~CallEnd()
				{
					{
						std::lock_guard<std::mutex> lock(state.sinkMutex);
						--state.sinkCallsInFlight;
					}
					state.sinkIdle.notify_all();
				}
			} callEnd{ state };
			try
			{
				if (sink)
					sink(level, message);
				else
					std::cerr << "[RedSquirrel] " << LevelName(level) << ": " << message << '\n';
			}
			catch (...)
			{
				// a sink that throws loses its line; it must not end the writer thread, and the log has nowhere to report it
			}
			try
			{
				if (tap)
					tap(level, message);
			}
			catch (...)
			{
			}
			return true;
		}

		void WriteToSinks(LogState& state, LogLevel level, std::string_view message)
		{
			// A std::mutex is not fair: a writer that frees and takes the lock again at once would starve a SetLogSink
			// waiting for a slow call, and the whole queue would drain through the old sink first.
			while (state.sinkChangers.load() > 0)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			CallSinks(state, level, message, false);
		}

		void RunWriter(LogState* state)
		{
			std::unique_lock<std::mutex> lock(state->queueMutex);
			while (true)
			{
				state->lineQueued.wait(lock, [state] { return (!state->queue.empty() || state->writerStopping); });
				if (state->discardQueued && !state->queue.empty())
				{
					state->linesWritten += state->queue.size();   // thrown away counts as done, or every later LogFlush waits for ever
					state->queue.clear();
					state->lineWritten.notify_all();
				}
				if (state->queue.empty())
				{
					state->writerExited = true;   // stopping, and everything is written (or dropped)
					state->writerExitedSignal.notify_all();
					return;
				}
				QueuedLine line = std::move(state->queue.front());
				state->queue.pop_front();
				const unsigned long long dropped = state->linesDropped;
				state->linesDropped = 0;
				lock.unlock();
				if (dropped > 0)
					WriteToSinks(*state, LogLevel::Warning, std::to_string(dropped) + " log lines were dropped: the sink is too slow");
				WriteToSinks(*state, line.level, line.message);
				lock.lock();
				state->linesWritten += dropped;   // a dropped line counts as done, so LogFlush does not wait for it
				++state->linesWritten;
				state->lineWritten.notify_all();
			}
		}

		void StopWriterAtExit();

		LogState& State()
		{
			static LogState* const state = []
			{
				LogState* created = new LogState();
				created->writerRunning = true;
				created->writer = std::thread(RunWriter, created);
				created->writerId = created->writer.get_id();
				std::atexit(StopWriterAtExit);
				return created;
			}();
			return *state;
		}

		void StopWriterAtExit()
		{
			LogShutdown();
		}
	}

	void SetLogSink(LogSink sink)
	{
		State().sinkChangers.fetch_add(1);
		std::unique_lock<std::mutex> lock(State().sinkMutex);
		State().sinkIdle.wait(lock, [] { return (State().sinkCallsInFlight == 0); });
		State().sinkChangers.fetch_sub(1);
		State().sink = std::move(sink);
	}

	void SetLogTap(LogSink tap)
	{
		State().sinkChangers.fetch_add(1);
		std::unique_lock<std::mutex> lock(State().sinkMutex);
		State().sinkIdle.wait(lock, [] { return (State().sinkCallsInFlight == 0); });
		State().sinkChangers.fetch_sub(1);
		State().tap = std::move(tap);
	}

	void LogToFile(const std::filesystem::path& file)
	{
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		if (std::filesystem::exists(file, error) && std::filesystem::file_size(file, error) > 5u * 1024u * 1024u)
			std::filesystem::rename(file, std::filesystem::path(file).concat(".old"), error);
		auto stream = std::make_shared<std::ofstream>(file, std::ios::app);
		SetLogSink([stream](LogLevel level, std::string_view message)
		{
			const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char stamp[32];
			std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
			*stream << stamp << ' ' << LevelName(level) << ' ' << message << '\n';
			stream->flush();   // a crash or a forced stop must not lose the last lines
		});
	}

	void Log(LogLevel level, std::string_view message)
	{
		LogState& state = State();
		{
			std::unique_lock<std::mutex> lock(state.queueMutex);
			if (state.writerRunning && !state.writerStopping && std::this_thread::get_id() != state.writerId)
			{
				if (state.queue.size() >= MaxQueuedLines)
				{
					state.queue.pop_front();
					++state.linesDropped;
				}
				state.queue.push_back({ level, std::string(message) });
				++state.linesQueued;
				state.lineQueued.notify_one();
				return;
			}
		}
		// No writer (shut down, or the sink itself logging): write it right here. After a shutdown a busy sink means the
		// line is dropped, so a thread that still logs never queues up behind a stuck sink while the program exits.
		bool shutDown;
		{
			std::lock_guard<std::mutex> lock(state.queueMutex);
			shutDown = state.writerStopping;
		}
		if (!shutDown)
		{
			WriteToSinks(state, level, message);
			return;
		}
		CallSinks(state, level, message, true);
	}

	void LogFlush()
	{
		LogState& state = State();
		std::unique_lock<std::mutex> lock(state.queueMutex);
		if (std::this_thread::get_id() == state.writerId)
			return;   // a sink waiting for itself
		const unsigned long long target = state.linesQueued;
		// No writer (shut down, or stuck in a sink and abandoned): nothing more will be written, so there is nothing to wait for.
		state.lineWritten.wait(lock, [&state, target] { return (state.linesWritten >= target || !state.writerRunning); });
	}

	void LogShutdown()
	{
		LogShutdown(std::chrono::milliseconds(2000));
	}

	void LogShutdown(std::chrono::milliseconds drainTime)
	{
		LogState& state = State();
		std::thread writer;
		std::unique_lock<std::mutex> lock(state.queueMutex);
		if (!state.writerRunning || std::this_thread::get_id() == state.writerId)
			return;
		state.writerRunning = false;
		state.writerStopping = true;
		state.lineWritten.notify_all();   // a LogFlush waiting now must not wait for a writer that stops
		writer = std::move(state.writer);
		state.lineQueued.notify_all();
		// Drain for the given time, then drop what is left; a sink stuck in one call is given the same time again, then abandoned.
		if (!state.writerExitedSignal.wait_for(lock, drainTime, [&state] { return state.writerExited; }))
		{
			state.discardQueued = true;
			state.lineQueued.notify_all();
			state.writerExitedSignal.wait_for(lock, drainTime, [&state] { return state.writerExited; });
		}
		const bool exited = state.writerExited;
		lock.unlock();
		if (!writer.joinable())
			return;
		if (exited)
			writer.join();
		else
			writer.detach();   // the state is never destroyed, so the stuck writer can finish whenever its sink returns
	}

	bool LogRestartWriter()
	{
		LogState& state = State();
		std::lock_guard<std::mutex> lock(state.queueMutex);
		if (state.writerRunning)
			return true;
		if (!state.writerExited)
			return false;   // the old writer is stuck in a sink: it cannot be replaced
		state.writerExited = false;
		state.writerStopping = false;
		state.discardQueued = false;
		state.linesWritten += state.queue.size();   // lines left from the old writer are gone with it
		state.queue.clear();
		state.writerRunning = true;
		state.writer = std::thread(RunWriter, &state);
		state.writerId = state.writer.get_id();
		return true;
	}
}
