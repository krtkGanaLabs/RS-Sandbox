#include "RedSquirrelActivityLog.h"

#include <fstream>
#include <system_error>

#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"

namespace redsquirrel
{
	namespace
	{
		std::string ReadFirstLine(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::string line;
			std::getline(stream, line);
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.pop_back();
			return line;
		}

		// A ref from packed-refs, written by git gc: "<sha> refs/heads/main".
		std::string PackedRef(const std::filesystem::path& gitFolder, const std::string& ref)
		{
			std::ifstream stream(gitFolder / "packed-refs", std::ios::binary);
			std::string line;
			while (std::getline(stream, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				const std::size_t space = line.find(' ');
				if (space != std::string::npos && line.compare(space + 1, std::string::npos, ref) == 0)
					return line.substr(0, space);
			}
			return {};
		}
	}

	ActivityLog::ActivityLog(std::filesystem::path folder) : folder(std::move(folder))
	{
	}

	void ActivityLog::Write(ActivityEntry entry)
	{
		if (entry.time.empty())
			entry.time = NowUtc();
		if (entry.user.empty())
			entry.user = CurrentUser();
		if (entry.machine.empty())
			entry.machine = CurrentMachine();
		const Json line = {
			{ "time", entry.time }, { "user", entry.user }, { "machine", entry.machine }, { "client", entry.client },
			{ "repository", entry.repositoryId }, { "commit", entry.commit }, { "conversation", entry.conversationId },
			{ "run", entry.runId }, { "action", entry.action }, { "tier", entry.tier }, { "arguments", entry.arguments },
			{ "outcome", entry.outcome }, { "durationMs", entry.durationMs },
			{ "tokens", { { "input", entry.tokens.input }, { "output", entry.tokens.output },
				{ "cacheRead", entry.tokens.cacheRead }, { "cacheWrite", entry.tokens.cacheWrite } } } };

		const std::string day = entry.time.substr(0, 10);   // NowUtc starts with YYYY-MM-DD
		const std::scoped_lock lock(mutex);
		std::error_code error;
		std::filesystem::create_directories(folder, error);
		std::ofstream stream(folder / ("activity-" + day + ".jsonl"), std::ios::binary | std::ios::app);
		if (!stream)
		{
			Log(LogLevel::Warning, "Could not write the activity log in " + ToUtf8(folder));
			return;
		}
		stream << line.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
	}

	std::string ReadGitHead(const std::filesystem::path& root)
	{
		std::filesystem::path gitFolder = root / ".git";
		std::error_code error;
		if (std::filesystem::is_regular_file(gitFolder, error))
		{
			// A worktree or submodule: ".git" is a file saying "gitdir: <path>".
			const std::string pointer = ReadFirstLine(gitFolder);
			if (pointer.rfind("gitdir: ", 0) != 0)
				return {};
			gitFolder = std::filesystem::path(pointer.substr(8));
			if (gitFolder.is_relative())
				gitFolder = root / gitFolder;
		}
		const std::string head = ReadFirstLine(gitFolder / "HEAD");
		if (head.rfind("ref: ", 0) != 0)
			return head;   // a detached HEAD holds the commit itself
		const std::string ref = head.substr(5);
		const std::string loose = ReadFirstLine(gitFolder / ref);
		return loose.empty() ? PackedRef(gitFolder, ref) : loose;
	}

	std::string CurrentUser()
	{
#ifdef _WIN32
		return ReadEnvironment("USERNAME");
#else
		return ReadEnvironment("USER");
#endif
	}

	std::string CurrentMachine()
	{
#ifdef _WIN32
		return ReadEnvironment("COMPUTERNAME");
#else
		return ReadEnvironment("HOSTNAME");
#endif
	}
}
