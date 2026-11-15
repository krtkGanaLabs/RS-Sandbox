#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	// How a local model server (llama.cpp's llama-server) is started. The GPU profile puts every layer
	// on the graphics card; the CPU profile is for short, optional tasks on laptops.
	struct LocalModelSettings
	{
		std::filesystem::path program;   // llama-server(.exe)
		std::filesystem::path model;     // a GGUF file the person put there
		bool useGpu = true;
		int contextTokens = 8192;
		int threads = 0;                 // CPU profile; 0 is RecommendedThreads()
		int port = 8080;
		std::string sha256;              // when set, the model file must have this hash
		std::string host = "127.0.0.1";  // the manager refuses anything that is not this PC (127.0.0.1 or localhost)
	};

	// Runs one local model server on 127.0.0.1. Start blocks until it listens (or fails), so call it
	// off the UI thread; State and Stop are safe from any thread.
	class LocalModelServer
	{
	public:
		enum class Status { Stopped, Starting, Running, Failed };

		~LocalModelServer();
		bool Start(const LocalModelSettings& settings, std::string& error);
		void Stop();
		Status State() const { return status.load(); }
		// The process is still there. State stays Running after a crash until somebody notices; the manager does.
		bool Alive() const;
		// Ends the process as a crash would (no Stop call, State unchanged); for the walk and the tests.
		void Crash();
		std::string Address() const;   // http://127.0.0.1:<port>/v1, for the model list

	private:
		std::mutex mutex;
		ChildProcess process;
		std::atomic<Status> status{ Status::Stopped };
		std::atomic<int> port{ 8080 };
		std::atomic<bool> stopRequested{ false };   // Stop while a Start still loads: Start gives up within a second
	};

	// The checks before starting, without starting: files there, hash right, AVX2 for the CPU profile.
	std::string LocalModelProblem(const LocalModelSettings& settings);
	// The performance cores of this machine (hybrid Intel and AMD parts), else half the threads.
	int RecommendedThreads();
	bool CpuHasAvx2();
	const char* LocalModelStatusName(LocalModelServer::Status status);
}
