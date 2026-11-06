// Stand-alone check: g++ -std=c++17 -pthread log/Logger.cpp log/LoggerTest.cpp
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "Logger.h"

int main()
{
	const auto folder = std::filesystem::temp_directory_path() / "rs_log_test";
	std::filesystem::remove_all(folder);

	LOG_INFO("before init ", 1);  // must reach the file once Init runs
	Logger::Init({ folder, "test.log", 4096, 2 });

	std::vector<std::thread> producers;
	for (int thread = 0; thread < 4; ++thread)
		producers.emplace_back([thread] {
			for (int index = 0; index < 500; ++index)
				LOG_WARN("thread ", thread, " message ", index);
		});
	for (auto& producer : producers)
		producer.join();
	Logger::Shutdown();

	const auto history = Logger::Snapshot();
	assert(history.size() == 2001);
	assert(history.front().text == "main(): before init 1");

	assert(std::filesystem::exists(folder / "test.log.1"));     // rotated
	assert(!std::filesystem::exists(folder / "test.log.3"));    // capped at 2 backups
	std::ifstream file(folder / "test.log");
	std::string line;
	std::getline(file, line);
	assert(line.find("[WARN]") != std::string::npos || line.find("[INFO]") != std::string::npos);

	std::cout << "logger ok, " << history.size() << " messages\n";
	return 0;
}
