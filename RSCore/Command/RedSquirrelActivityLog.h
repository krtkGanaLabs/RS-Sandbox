#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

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
		std::string result;           // the answer, kept only at the Full level
		TokenUsage tokens;
		int durationMs = 0;
	};

	// How much the log keeps. Summary (the default): who did what, arguments shortened, no answers.
	// Full: whole arguments and answers, which hold code; sealed with DPAPI on Windows so only the same
	// person on the same machine reads them back (rs log), owner-only files elsewhere.
	enum class ActivityDetail { Summary, Full };
	const char* ActivityDetailName(ActivityDetail detail);
	ActivityDetail ActivityDetailFrom(const std::string& name);   // Summary for anything unknown

	// The activity log: one JSON line per entry, one file per day (activity-YYYY-MM-DD.jsonl), so a
	// day can later be packed or handed on as a whole. Safe to write from any thread; agents never
	// write it, the command policy and the chat do.
	class ActivityLog
	{
	public:
		explicit ActivityLog(std::filesystem::path folder);

		void Write(ActivityEntry entry);
		const std::filesystem::path& Folder() const { return folder; }
		void SetDetail(ActivityDetail value) { detail.store(value, std::memory_order_relaxed); }
		ActivityDetail Detail() const { return detail.load(std::memory_order_relaxed); }

	private:
		std::filesystem::path folder;
		std::atomic<ActivityDetail> detail{ ActivityDetail::Summary };
		std::mutex mutex;
	};

	struct ActivityQuery
	{
		int days = 1;           // the newest this many days that have entries
		std::string words;      // all must appear in the line (case-insensitive); empty takes all
		int limit = 50;         // the newest this many
	};

	// Entries of the log, oldest first, with sealed parts opened when this person can open them.
	std::vector<Json> ReadActivity(const std::filesystem::path& folder, const ActivityQuery& query);
	// Merges the day files older than this many days into one file per month
	// (activity-YYYY-MM-00-packed.jsonl, which sorts before that month's remaining days), so a month can be
	// archived or handed on as one file. Lines are copied as they are; sealed parts stay sealed. Returns the
	// number of day files packed; error is set when one could not be.
	int PackActivity(const std::filesystem::path& folder, int keepDays, std::string& error);

	// One line per entry for people: time, client, action, outcome, arguments.
	std::string ActivityToText(const std::vector<Json>& entries);

	// The commit the repository is on, read from .git without running git; empty when there is none.
	std::string ReadGitHead(const std::filesystem::path& root);

	// The person and the machine, from the environment.
	std::string CurrentUser();
	std::string CurrentMachine();
}
