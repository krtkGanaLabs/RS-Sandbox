#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "RedSquirrelLogMessage.h"

namespace redsquirrel
{
	struct LogFileOptions
	{
		std::filesystem::path folder;
		std::string fileName = "redsquirrel.log";
		uintmax_t maxFileBytes = 10ull * 1024 * 1024;
		int maxBackups = 5;
		size_t maxQueued = 250000;
		size_t dropWhenFull = 10000;
	};

	// Writes on its own thread and rotates by size. Producers only enqueue.
	class RedSquirrelLogFileWriter
	{
	public:
		explicit RedSquirrelLogFileWriter(LogFileOptions fileOptions);
		~RedSquirrelLogFileWriter();

		RedSquirrelLogFileWriter(const RedSquirrelLogFileWriter&) = delete;
		RedSquirrelLogFileWriter& operator=(const RedSquirrelLogFileWriter&) = delete;

		void Write(RedSquirrelLogMessage message);
		const std::filesystem::path& Path() const { return path; }

	private:
		void Run();
		void OpenFile();
		void Rotate();

		LogFileOptions options;
		std::filesystem::path path;
		std::ofstream stream;
		uintmax_t bytesWritten = 0;

		std::mutex queueMutex;
		std::condition_variable wake;
		std::deque<RedSquirrelLogMessage> queue;
		size_t droppedSinceReport = 0;
		bool stopping = false;
		std::thread worker;
	};
}
