#pragma once

#include <filesystem>
#include <mutex>
#include <string>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	// One thing that happened: who did what, on which code, with what result. Prompts and answers
	// stay in the database; an entry refers to them, so the log stays small.
	struct ActivityEntry
	{
		std::string time;             // UTC, filled in when written
		std::string user;             // the login, filled in when empty
		std::string machine;
		std::string client;           // "ui", "cli", "mcp:<client name>", "agent:<node>"
		std::string repositoryId;
		std::string commit;           // HEAD of the repository, empty when unknown
		std::string conversationId;
		std::string runId;
		std::string action;           // a command name, "approve", "run.finished", ...
		std::string tier;
		std::string arguments;        // shortened
		std::string outcome;          // "ok" or the error
		TokenUsage tokens;
		int durationMs = 0;
	};

	// The activity log: one JSON line per entry, one file per day (activity-YYYY-MM-DD.jsonl), so a
	// day can later be packed or handed on as a whole. Safe to write from any thread; agents never
	// write it, the command policy and the chat do.
	class ActivityLog
	{
	public:
		explicit ActivityLog(std::filesystem::path folder);

		void Write(ActivityEntry entry);
		const std::filesystem::path& Folder() const { return folder; }

	private:
		std::filesystem::path folder;
		std::mutex mutex;
	};

	// The commit the repository is on, read from .git without running git; empty when there is none.
	std::string ReadGitHead(const std::filesystem::path& root);

	// The person and the machine, from the environment.
	std::string CurrentUser();
	std::string CurrentMachine();
}
