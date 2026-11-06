#pragma once

// Background file writer with size-based rotation (from the GEAR logger).
// Producers only enqueue; formatting and disk I/O happen on the worker thread.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "LogMessage.h"

struct LogFileOptions
{
	std::filesystem::path folder;
	std::string fileName = "redsquirrel.log";
	uintmax_t maxFileBytes = 10ull * 1024 * 1024;
	int maxBackups = 5;
	size_t maxQueued = 250000;
	size_t dropWhenFull = 10000;
};

class LogFileWriter
{
public:
	explicit LogFileWriter(LogFileOptions options);
	~LogFileWriter();

	LogFileWriter(const LogFileWriter&) = delete;
	LogFileWriter& operator=(const LogFileWriter&) = delete;

	void Write(LogMessage message);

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
	std::deque<LogMessage> queue;
	size_t droppedSinceReport = 0;
	bool stopping = false;
	std::thread worker;
};
