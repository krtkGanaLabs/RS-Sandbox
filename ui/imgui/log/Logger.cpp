#include "Logger.h"

#include <atomic>
#include <memory>
#include <mutex>

#include "LogRingBuffer.h"

// ---------------------------------------------------------------- LogFileWriter
LogFileWriter::LogFileWriter(LogFileOptions fileOptions)
	: options(std::move(fileOptions)), path(options.folder / options.fileName)
{
	std::error_code error;
	std::filesystem::create_directories(options.folder, error);
	OpenFile();
	worker = std::thread(&LogFileWriter::Run, this);
}

LogFileWriter::~LogFileWriter()
{
	{
		std::lock_guard lock(queueMutex);
		stopping = true;
	}
	wake.notify_all();
	if (worker.joinable())
		worker.join();
}

void LogFileWriter::Write(LogMessage message)
{
	{
		std::lock_guard lock(queueMutex);
		if (queue.size() >= options.maxQueued)
		{
			// The disk cannot keep up. Drop the oldest batch, count it, and say
			// so in the file instead of silently losing everything.
			const size_t dropped = (options.dropWhenFull < queue.size()) ? options.dropWhenFull : queue.size();
			queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(dropped));
			droppedSinceReport += dropped;
		}
		queue.push_back(std::move(message));
	}
	wake.notify_one();
}

void LogFileWriter::Run()
{
	std::unique_lock lock(queueMutex);
	while (true)
	{
		wake.wait(lock, [this] { return stopping || !queue.empty(); });
		if (queue.empty() && stopping)
			return;

		std::deque<LogMessage> batch;
		batch.swap(queue);
		const size_t dropped = droppedSinceReport;
		droppedSinceReport = 0;
		lock.unlock();

		if (dropped > 0)
			batch.push_front(LogMessage(LogLevel::Warning,
				"log queue overflow: " + std::to_string(dropped) + " older message(s) were dropped"));
		for (const LogMessage& message : batch)
		{
			if (!stream.is_open())
				OpenFile();
			const std::string line = message.ToFileLine();
			stream << line << '\n';
			bytesWritten += line.size() + 1;
			if (bytesWritten > options.maxFileBytes)
				Rotate();
		}
		stream.flush();  // once per batch: crash-safe enough, far cheaper than per line

		lock.lock();
	}
}

void LogFileWriter::OpenFile()
{
	stream.open(path, std::ios::app);
	std::error_code error;
	const uintmax_t existing = std::filesystem::file_size(path, error);
	bytesWritten = error ? 0 : existing;
}

void LogFileWriter::Rotate()
{
	stream.close();
	std::error_code error;
	const auto backup = [this](int index) {
		return options.folder / (options.fileName + "." + std::to_string(index));
	};
	std::filesystem::remove(backup(options.maxBackups), error);
	for (int index = options.maxBackups - 1; index >= 1; --index)
		std::filesystem::rename(backup(index), backup(index + 1), error);
	std::filesystem::rename(path, backup(1), error);
	OpenFile();
}

// ---------------------------------------------------------------- Logger
namespace
{
	// Function-local statics: constructed on first use, never before main, so
	// logging from another static initializer is safe.
	LogRingBuffer& History()
	{
		static LogRingBuffer history(Logger::HistoryCapacity);
		return history;
	}

	struct FileState
	{
		std::mutex mutex;
		std::unique_ptr<LogFileWriter> writer;
	};

	FileState& File()
	{
		static FileState state;
		return state;
	}

	std::atomic<LogLevel> minimumLevel{ LogLevel::Info };
}

void Logger::Init(const LogFileOptions& options)
{
	auto writer = std::make_unique<LogFileWriter>(options);
	// Held across the replay so a message logged meanwhile is neither lost nor doubled.
	std::lock_guard lock(File().mutex);
	for (LogMessage& early : History().Snapshot())  // what was logged before Init
		writer->Write(std::move(early));
	File().writer = std::move(writer);
}

void Logger::Shutdown()
{
	std::unique_ptr<LogFileWriter> writer;
	{
		std::lock_guard lock(File().mutex);
		writer.swap(File().writer);
	}
	writer.reset();  // joins the worker after the queue is written
}

void Logger::SetMinimumLevel(LogLevel level) { minimumLevel.store(level); }
LogLevel Logger::MinimumLevel() { return minimumLevel.load(); }

void Logger::Write(LogLevel level, std::string text)
{
	LogMessage message(level, std::move(text));
	{
		std::lock_guard lock(File().mutex);
		if (File().writer)
			File().writer->Write(message);
	}
	History().Push(std::move(message));
}

std::vector<LogMessage> Logger::Snapshot(size_t maxCount) { return History().Snapshot(maxCount); }
uint64_t Logger::Sequence() { return History().Sequence(); }
void Logger::ClearHistory() { History().Clear(); }

std::string Logger::FilePath()
{
	std::lock_guard lock(File().mutex);
	return File().writer ? File().writer->Path().string() : std::string();
}
