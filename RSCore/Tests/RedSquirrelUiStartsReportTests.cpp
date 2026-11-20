#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

// Report only: this becomes a failing check once the hits under ui/ are gone.
// Lists every place under ui/ that starts a process, touches the database or starts a thread, then passes.
TEST(UiStarts, ReportProcessDatabaseAndThreadStartsUnderUi)
{
	const std::filesystem::path tree = REDSQUIRREL_SOURCE_TREE;
	std::error_code problem;
	if (!std::filesystem::is_directory(tree / "ui", problem))
		GTEST_SKIP() << "the ui sources are not beside the tests";

	const std::vector<std::string> patterns = { "RunProcess(", "sqlite3_", "std::thread", ".detach(", "std::async(" };
	std::vector<std::size_t> hitCounts(patterns.size(), 0);
	std::vector<std::string> hitLines;
	for (std::filesystem::recursive_directory_iterator entry(tree / "ui", std::filesystem::directory_options::skip_permission_denied, problem), end; entry != end; entry.increment(problem))
	{
		if (problem)
			break;
		const std::string extension = entry->path().extension().string();
		if (!entry->is_regular_file(problem) || (extension != ".cpp" && extension != ".h" && extension != ".mm"))
			continue;
		std::ifstream input(entry->path());
		std::string line;
		for (std::size_t lineNumber = 1; std::getline(input, line); ++lineNumber)
		{
			const std::size_t firstText = line.find_first_not_of(" \t");
			if (firstText == std::string::npos || line.compare(firstText, 2, "//") == 0)
				continue;
			for (std::size_t index = 0; index < patterns.size(); ++index)
			{
				if (line.find(patterns[index]) != std::string::npos)
				{
					++hitCounts[index];
					hitLines.push_back(std::filesystem::relative(entry->path(), tree, problem).generic_string() + ":" + std::to_string(lineNumber) + "  " + patterns[index]);
				}
			}
		}
	}
	for (const std::string& hit : hitLines)
		std::cout << "[ui-start] " << hit << "\n";
	for (std::size_t index = 0; index < patterns.size(); ++index)
		std::cout << "[ui-start] hits for " << patterns[index] << " = " << hitCounts[index] << "\n";
	SUCCEED();
}
