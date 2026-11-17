// Every test repository and every "not a repository" folder lives under TEMP. A git command run in a folder with no .git of its
// own walks up the parents and, when one holds a repository (a profile folder or a drive root that someone ran "git init" in, a CI
// checkout holding TEMP), runs there, over a tree of any size. GIT_CEILING_DIRECTORIES stops that walk at TEMP: a repository
// the test made below TEMP is still found, and nothing above it is ever looked at.
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>

namespace
{
	namespace fs = std::filesystem;

	// The same folder spelled the ways git may compare it: as given, forward slashes, and the resolved form (8.3 names, symlinks).
	std::string CeilingList()
	{
#ifdef _WIN32
		const char separator = ';';
#else
		const char separator = ':';
#endif
		const fs::path temp = fs::temp_directory_path();
		std::error_code error;
		std::set<std::string> spellings = { temp.string(), temp.generic_string() };
		const fs::path resolved = fs::weakly_canonical(temp, error);
		if (!error)
		{
			spellings.insert(resolved.string());
			spellings.insert(resolved.generic_string());
		}
		std::string list;
		for (std::string spelling : spellings)
		{
			while (spelling.size() > 1 && (spelling.back() == '/' || spelling.back() == '\\'))
				spelling.pop_back();
			list += (list.empty() ? "" : std::string(1, separator)) + spelling;
		}
		return list;
	}

	class GitCeilingEnvironment : public ::testing::Environment
	{
	public:
		void SetUp() override
		{
			if (std::getenv("GIT_CEILING_DIRECTORIES") != nullptr)
				return;   // somebody chose one already
			const std::string list = CeilingList();
#ifdef _WIN32
			_putenv_s("GIT_CEILING_DIRECTORIES", list.c_str());
#else
			setenv("GIT_CEILING_DIRECTORIES", list.c_str(), 0);
#endif
		}
	};

	const ::testing::Environment* const kGitCeiling = ::testing::AddGlobalTestEnvironment(new GitCeilingEnvironment);
}
