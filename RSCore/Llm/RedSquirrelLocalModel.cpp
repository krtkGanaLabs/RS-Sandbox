#include "RedSquirrelLocalModel.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>
#include <vector>

#include "RedSquirrelHash.h"
#include "RedSquirrelPaths.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	bool CpuHasAvx2()
	{
#ifdef _WIN32
		return IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
#elif defined(__x86_64__) || defined(__i386__)
		return __builtin_cpu_supports("avx2");
#else
		return false;   // not an x86 CPU: the AVX2 build cannot run here
#endif
	}

	int RecommendedThreads()
	{
		const int logical = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
#ifdef _WIN32
		// Only the cores of the highest efficiency class (the performance cores); hybrid parts mix two.
		DWORD length = 0;
		GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
		std::vector<unsigned char> buffer(length);
		if (length > 0 && GetLogicalProcessorInformationEx(RelationProcessorCore,
			reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &length))
		{
			int highest = -1;
			int cores = 0;
			for (DWORD offset = 0; offset < length;)
			{
				const auto* core = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
				const int efficiency = core->Processor.EfficiencyClass;
				if (efficiency > highest)
				{
					highest = efficiency;
					cores = 0;
				}
				if (efficiency == highest)
					++cores;
				offset += core->Size;
			}
			if (cores > 0)
				return cores;
		}
#endif
		return std::max(1, logical / 2);   // one per core when each core has two threads
	}

	const char* LocalModelStatusName(LocalModelServer::Status status)
	{
		switch (status)
		{
		case LocalModelServer::Status::Starting: return "starting";
		case LocalModelServer::Status::Running: return "running";
		case LocalModelServer::Status::Failed: return "failed";
		default: return "stopped";
		}
	}

	std::string LocalModelProblem(const LocalModelSettings& settings)
	{
		std::error_code error;
		if (settings.program.empty() || !std::filesystem::is_regular_file(settings.program, error))
			return "No llama-server at " + ToUtf8(settings.program) + "; build it with tools/local-models/Build-LlamaServer.ps1";
		if (settings.model.empty() || !std::filesystem::is_regular_file(settings.model, error))
			return "No model file at " + ToUtf8(settings.model);
		if (settings.port < 1024 || settings.port > 65535)
			return "The port must be between 1024 and 65535";
		if (!settings.useGpu && !CpuHasAvx2())
			return "This CPU has no AVX2, which the CPU build needs; use a cloud model here";
		if (!settings.sha256.empty())
		{
			std::string expected = settings.sha256;
			std::transform(expected.begin(), expected.end(), expected.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			if (Sha256OfFile(settings.model) != expected)
				return "The model file's SHA-256 is not the one in the settings; it was changed or is a different file";
		}
		return {};
	}

	LocalModelServer::~LocalModelServer()
	{
		Stop();
	}

	bool LocalModelServer::Start(const LocalModelSettings& settings, std::string& error)
	{
		std::scoped_lock lock(mutex);
		process.Stop();
		stopRequested = false;
		status = Status::Starting;
		if (error = LocalModelProblem(settings); !error.empty())
		{
			status = Status::Failed;
			return false;
		}
		port = settings.port;
		std::vector<std::string> arguments = { "-m", ToUtf8(settings.model), "--host", "127.0.0.1", "--port", std::to_string(settings.port),
			"-c", std::to_string(settings.contextTokens) };
		if (settings.useGpu)
			arguments.insert(arguments.end(), { "-ngl", "99" });
		else
			arguments.insert(arguments.end(), { "-ngl", "0", "-t", std::to_string(settings.threads > 0 ? settings.threads : RecommendedThreads()) });
		if (!process.Start(ToUtf8(settings.program), arguments, settings.program.parent_path(), error, true))
		{
			status = Status::Failed;
			return false;
		}
		// llama-server says when it listens; loading a large model can take a while.
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
		std::string last;
		while (std::chrono::steady_clock::now() < deadline)
		{
			if (stopRequested)
			{
				error = "Stopped while the model was loading";
				process.Stop();
				status = Status::Stopped;
				return false;
			}
			const std::optional<std::string> line = process.ReadLine(std::chrono::seconds(1));
			if (!line)
			{
				if (!process.Running())
					break;
				continue;
			}
			if (!line->empty())
				last = *line;
			if (line->find("listening") != std::string::npos)
			{
				status = Status::Running;
				return true;
			}
		}
		error = process.Running() ? "llama-server did not start listening in 3 minutes" : "llama-server stopped: " + last;
		process.Stop();
		status = Status::Failed;
		return false;
	}

	void LocalModelServer::Stop()
	{
		stopRequested = true;   // before the lock: a Start that holds it looks at this once a second
		std::scoped_lock lock(mutex);
		process.Stop();
		if (status != Status::Failed)
			status = Status::Stopped;
	}

	bool LocalModelServer::Alive() const
	{
		return process.Running();
	}

	void LocalModelServer::Crash()
	{
		process.Stop();
	}

	std::string LocalModelServer::Address() const
	{
		return ("http://127.0.0.1:" + std::to_string(port.load()) + "/v1");
	}
}
