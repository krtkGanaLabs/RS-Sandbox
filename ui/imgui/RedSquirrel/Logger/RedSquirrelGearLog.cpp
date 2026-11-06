#include "RedSquirrelGearLog.h"

#include <atomic>
#include <memory>
#include <mutex>

#include "RedSquirrelGearLogRingBuffer.h"

namespace redsquirrel
{
	// ---------------------------------------------------------------- file writer
	RedSquirrelGearLogFileWriter::RedSquirrelGearLogFileWriter(LogFileOptions fileOptions)
		: options(std::move(fileOptions)), path(options.folder / options.fileName)
	{
		std::error_code error;
		std::filesystem::create_directories(options.folder, error);
		OpenFile();
		worker = std::thread(&RedSquirrelGearLogFileWriter::Run, this);
	}

	RedSquirrelGearLogFileWriter::~RedSquirrelGearLogFileWriter()
	{
		{
			std::scoped_lock lock(queueMutex);
			stopping = true;
		}
		wake.notify_all();
		if (worker.joinable())
			worker.join();
	}

	void RedSquirrelGearLogFileWriter::Write(RedSquirrelGearLogMessage message)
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

	void RedSquirrelGearLogFileWriter::Run()
	{
		std::unique_lock lock(queueMutex);   // unique_lock: the condition variable unlocks it while waiting
		while (true)
		{
			wake.wait(lock, [this] { return stopping || !queue.empty(); });
			if (queue.empty() && stopping)
				return;

			std::deque<RedSquirrelGearLogMessage> batch;
			batch.swap(queue);
			const size_t dropped = droppedSinceReport;
			droppedSinceReport = 0;
			lock.unlock();

			if (dropped > 0)
				batch.push_front(RedSquirrelGearLogMessage(LogLevel::Warning,
					"log queue overflow: " + std::to_string(dropped) + " older message(s) were dropped"));
			for (const RedSquirrelGearLogMessage& message : batch)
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

	void RedSquirrelGearLogFileWriter::OpenFile()
	{
		stream.open(path, std::ios::app);
		std::error_code error;
		const uintmax_t existingBytes = std::filesystem::file_size(path, error);
		bytesWritten = error ? 0 : existingBytes;
	}

	void RedSquirrelGearLogFileWriter::Rotate()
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
		RedSquirrelGearLogRingBuffer& History()
		{
			static RedSquirrelGearLogRingBuffer history(RedSquirrelGearLog::HistoryCapacity);
			return history;
		}

		struct FileState
		{
			std::mutex mutex;
			std::unique_ptr<RedSquirrelGearLogFileWriter> writer;
		};

		FileState& File()
		{
			static FileState state;
			return state;
		}

		std::atomic<LogLevel> minimumLevel{ LogLevel::Info };
	}

	void RedSquirrelGearLog::Init(const LogFileOptions& options)
	{
		auto writer = std::make_unique<RedSquirrelGearLogFileWriter>(options);
		std::scoped_lock lock(File().mutex);   // held so nothing logged meanwhile is lost or doubled
		for (RedSquirrelGearLogMessage& earlyMessage : History().Snapshot())
			writer->Write(std::move(earlyMessage));
		File().writer = std::move(writer);
	}

	void RedSquirrelGearLog::Shutdown()
	{
		std::unique_ptr<RedSquirrelGearLogFileWriter> writer;
		{
			std::scoped_lock lock(File().mutex);
			writer.swap(File().writer);
		}
		writer.reset();   // joins the writer thread after the queue is flushed
	}

	void RedSquirrelGearLog::SetMinimumLevel(LogLevel level) { minimumLevel.store(level); }
	LogLevel RedSquirrelGearLog::MinimumLevel() { return minimumLevel.load(); }

	void RedSquirrelGearLog::Write(LogLevel level, std::string text)
	{
		RedSquirrelGearLogMessage message(level, std::move(text));
		{
			std::scoped_lock lock(File().mutex);
			if (File().writer)
				File().writer->Write(message);
		}
		History().Push(std::move(message));
	}

	std::vector<RedSquirrelGearLogMessage> RedSquirrelGearLog::Snapshot(size_t maxCount) { return History().Snapshot(maxCount); }
	uint64_t RedSquirrelGearLog::Sequence() { return History().Sequence(); }
	void RedSquirrelGearLog::ClearHistory() { History().Clear(); }

	std::string RedSquirrelGearLog::FilePath()
	{
		std::scoped_lock lock(File().mutex);
		return File().writer ? File().writer->Path().string() : std::string();
	}
}
