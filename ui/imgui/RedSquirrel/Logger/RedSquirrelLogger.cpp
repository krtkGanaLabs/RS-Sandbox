#include "RedSquirrelLogger.h"

#include <atomic>
#include <memory>
#include <mutex>

#include "RedSquirrelLogRingBuffer.h"

namespace redsquirrel
{
	// ---------------------------------------------------------------- file writer
	RedSquirrelLogFileWriter::RedSquirrelLogFileWriter(LogFileOptions fileOptions)
		: options(std::move(fileOptions)), path(options.folder / options.fileName)
	{
		std::error_code error;
		std::filesystem::create_directories(options.folder, error);
		OpenFile();
		worker = std::thread(&RedSquirrelLogFileWriter::Run, this);
	}

	RedSquirrelLogFileWriter::~RedSquirrelLogFileWriter()
	{
		{
			std::scoped_lock lock(queueMutex);
			stopping = true;
		}
		wake.notify_all();
		if (worker.joinable())
			worker.join();
	}

	void RedSquirrelLogFileWriter::Write(RedSquirrelLogMessage message)
	{
		{
			std::scoped_lock lock(queueMutex);
			if (queue.size() >= options.maxQueued)
			{
				const size_t dropped = (options.dropWhenFull < queue.size()) ? options.dropWhenFull : queue.size();
				queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(dropped));
				droppedSinceReport += dropped;
			}
			queue.push_back(std::move(message));
		}
		wake.notify_one();
	}

	void RedSquirrelLogFileWriter::Run()
	{
		std::unique_lock lock(queueMutex);   // unique_lock: the condition variable unlocks it while waiting
		while (true)
		{
			wake.wait(lock, [this] { return stopping || !queue.empty(); });
			if (queue.empty() && stopping)
				return;

			std::deque<RedSquirrelLogMessage> batch;
			batch.swap(queue);
			const size_t dropped = droppedSinceReport;
			droppedSinceReport = 0;
			lock.unlock();

			if (dropped > 0)
				batch.push_front(RedSquirrelLogMessage(LogLevel::Warning,
					"log queue overflow: " + std::to_string(dropped) + " older message(s) were dropped"));
			for (const RedSquirrelLogMessage& message : batch)
			{
				if (!stream.is_open())
					OpenFile();
				const std::string line = message.ToFileLine();
				stream << line << '\n';
				bytesWritten += line.size() + 1;
				if (bytesWritten > options.maxFileBytes)
					Rotate();
			}
			stream.flush();

			lock.lock();
		}
	}

	void RedSquirrelLogFileWriter::OpenFile()
	{
		stream.open(path, std::ios::app);
		std::error_code error;
		const uintmax_t existingBytes = std::filesystem::file_size(path, error);
		bytesWritten = error ? 0 : existingBytes;
	}

	void RedSquirrelLogFileWriter::Rotate()
	{
		stream.close();
		std::error_code error;
		const auto backupPath = [this](int index) {
			return options.folder / (options.fileName + "." + std::to_string(index));
		};
		std::filesystem::remove(backupPath(options.maxBackups), error);
		for (int index = options.maxBackups - 1; index >= 1; --index)
			std::filesystem::rename(backupPath(index), backupPath(index + 1), error);
		std::filesystem::rename(path, backupPath(1), error);
		OpenFile();
	}

	// ---------------------------------------------------------------- logger
	namespace
	{
		// Created on first use, so logging from a static initializer is safe.
		RedSquirrelLogRingBuffer& History()
		{
			static RedSquirrelLogRingBuffer history(RedSquirrelLogger::HistoryCapacity);
			return history;
		}

		struct FileState
		{
			std::mutex mutex;
			std::unique_ptr<RedSquirrelLogFileWriter> writer;
		};

		FileState& File()
		{
			static FileState state;
			return state;
		}

		std::atomic<LogLevel> minimumLevel{ LogLevel::Info };
	}

	void RedSquirrelLogger::Init(const LogFileOptions& options)
	{
		auto writer = std::make_unique<RedSquirrelLogFileWriter>(options);
		std::scoped_lock lock(File().mutex);   // held so nothing logged meanwhile is lost or doubled
		for (RedSquirrelLogMessage& earlyMessage : History().Snapshot())
			writer->Write(std::move(earlyMessage));
		File().writer = std::move(writer);
	}

	void RedSquirrelLogger::Shutdown()
	{
		std::unique_ptr<RedSquirrelLogFileWriter> writer;
		{
			std::scoped_lock lock(File().mutex);
			writer.swap(File().writer);
		}
		writer.reset();   // joins the writer thread after the queue is flushed
	}

	void RedSquirrelLogger::SetMinimumLevel(LogLevel level) { minimumLevel.store(level); }
	LogLevel RedSquirrelLogger::MinimumLevel() { return minimumLevel.load(); }

	void RedSquirrelLogger::Write(LogLevel level, std::string text)
	{
		RedSquirrelLogMessage message(level, std::move(text));
		{
			std::scoped_lock lock(File().mutex);
			if (File().writer)
				File().writer->Write(message);
		}
		History().Push(std::move(message));
	}

	std::vector<RedSquirrelLogMessage> RedSquirrelLogger::Snapshot(size_t maxCount) { return History().Snapshot(maxCount); }
	uint64_t RedSquirrelLogger::Sequence() { return History().Sequence(); }
	void RedSquirrelLogger::ClearHistory() { History().Clear(); }

	std::string RedSquirrelLogger::FilePath()
	{
		std::scoped_lock lock(File().mutex);
		return File().writer ? File().writer->Path().string() : std::string();
	}
}
