#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelHash.h"
#include "RedSquirrelLocalModel.h"

using namespace redsquirrel;

TEST(RedSquirrelLocalModel, ChecksComeBeforeAnythingStarts)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_local_checks";
	std::filesystem::create_directories(folder);
	std::ofstream(folder / "server") << "x";
	std::ofstream(folder / "model.gguf") << "weights";
	LocalModelSettings settings;
	settings.program = folder / "missing";
	EXPECT_NE(LocalModelProblem(settings).find("No llama-server"), std::string::npos);
	settings.program = folder / "server";
	settings.model = folder / "missing.gguf";
	EXPECT_NE(LocalModelProblem(settings).find("No model file"), std::string::npos);
	settings.model = folder / "model.gguf";
	settings.sha256 = "00";
	EXPECT_NE(LocalModelProblem(settings).find("SHA-256"), std::string::npos);
	settings.sha256 = Sha256OfFile(settings.model);
	EXPECT_EQ(LocalModelProblem(settings), "");
	EXPECT_GE(RecommendedThreads(), 1);
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelLocalModel, AServerIsRunningOnceItListensAndStopsWithUs)
{
#ifdef _WIN32
	GTEST_SKIP() << "the fake server is a script; on Windows this is checked with the real llama-server";
#else
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_local_server";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	// Like llama-server: reports on stderr while it loads, then says it listens, and runs until stopped.
	std::ofstream(folder / "llama-server") << "#!/bin/sh\necho 'loading model' >&2\necho \"$@\" > arguments.txt\n"
		"echo 'main: server is listening on http://127.0.0.1:18080' >&2\nwhile read line; do :; done\n";
	std::filesystem::permissions(folder / "llama-server", std::filesystem::perms::owner_all);
	std::ofstream(folder / "model.gguf") << "weights";

	LocalModelServer server;
	LocalModelSettings settings{ folder / "llama-server", folder / "model.gguf", false, 4096, 3, 18080, {} };
	if (!CpuHasAvx2())
		GTEST_SKIP() << "no AVX2 here";
	std::string error;
	ASSERT_TRUE(server.Start(settings, error)) << error;
	EXPECT_EQ(server.State(), LocalModelServer::Status::Running);
	EXPECT_EQ(server.Address(), "http://127.0.0.1:18080/v1");
	std::ifstream arguments(folder / "arguments.txt");
	std::string line;
	std::getline(arguments, line);
	EXPECT_NE(line.find("-ngl 0 -t 3"), std::string::npos);   // the CPU profile with its threads
	EXPECT_NE(line.find("--host 127.0.0.1 --port 18080"), std::string::npos);
	server.Stop();
	EXPECT_EQ(server.State(), LocalModelServer::Status::Stopped);

	std::ofstream(folder / "llama-server") << "#!/bin/sh\necho 'error: out of memory' >&2\nexit 1\n";
	EXPECT_FALSE(server.Start(settings, error));
	EXPECT_NE(error.find("out of memory"), std::string::npos);   // the server's own last words
	EXPECT_EQ(server.State(), LocalModelServer::Status::Failed);
	std::filesystem::remove_all(folder);
#endif
}
