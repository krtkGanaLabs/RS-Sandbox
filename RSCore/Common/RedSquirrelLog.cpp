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
			std::mutex sinkMutex;   // held while a sink or tap runs; SetLogSink waits for a call in flight
			LogSink sink;
			LogSink tap;

			std::mutex queueMutex;  // short: only the queue and its counters
			std::condition_variable lineQueued;
			std::condition_variable lineWritten;
			std::deque<QueuedLine> queue;
			unsigned long long linesQueued = 0;
			unsigned long long linesWritten = 0;
			unsigned long long linesDropped = 0;   // thrown away from a full queue, told in one line later
			bool writerRunning = false;
			bool writerStopping = false;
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

		void WriteToSinks(LogState& state, LogLevel level, std::string_view message)
		{
			std::lock_guard<std::mutex> calling(state.sinkMutex);
			if (state.sink)
				state.sink(level, message);
			else
				std::cerr << "[RedSquirrel] " << LevelName(level) << ": " << message << '\n';
			if (state.tap)
				state.tap(level, message);
		}

		void RunWriter(LogState* state)
		{
			std::unique_lock<std::mutex> lock(state->queueMutex);
			while (true)
			{
				state->lineQueued.wait(lock, [state] { return (!state->queue.empty() || state->writerStopping); });
				if (state->queue.empty())
					return;   // stopping, and everything is written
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
		std::lock_guard<std::mutex> lock(State().sinkMutex);
		State().sink = std::move(sink);
	}

	void SetLogTap(LogSink tap)
	{
		std::lock_guard<std::mutex> lock(State().sinkMutex);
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
		// No writer (shut down, or the sink itself logging): write it right here.
		WriteToSinks(state, level, message);
	}

	void LogFlush()
	{
		LogState& state = State();
		std::unique_lock<std::mutex> lock(state.queueMutex);
		if (std::this_thread::get_id() == state.writerId)
			return;   // a sink waiting for itself
		const unsigned long long target = state.linesQueued;
		state.lineWritten.wait(lock, [&state, target] { return (state.linesWritten >= target); });
	}

	void LogShutdown()
	{
		LogState& state = State();
		std::thread writer;
		{
			std::lock_guard<std::mutex> lock(state.queueMutex);
			if (!state.writerRunning || std::this_thread::get_id() == state.writerId)
				return;
			state.writerRunning = false;
			state.writerStopping = true;
			writer = std::move(state.writer);
			state.lineQueued.notify_all();
		}
		if (writer.joinable())
			writer.join();   // writes what is still queued first
	}
}
