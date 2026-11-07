#include "RedSquirrelActivityLog.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <sstream>
#include <system_error>

#include "RedSquirrelIds.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"
#include "RedSquirrelSeal.h"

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

	const char* ActivityDetailName(ActivityDetail detail)
	{
		return detail == ActivityDetail::Full ? "full" : "summary";
	}

	ActivityDetail ActivityDetailFrom(const std::string& name)
	{
		return name == "full" ? ActivityDetail::Full : ActivityDetail::Summary;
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
		Json line = {
			{ "time", entry.time }, { "user", entry.user }, { "machine", entry.machine }, { "client", entry.client },
			{ "repository", entry.repositoryId }, { "commit", entry.commit }, { "conversation", entry.conversationId },
			{ "run", entry.runId }, { "action", entry.action }, { "tier", entry.tier }, { "arguments", entry.arguments },
			{ "outcome", entry.outcome }, { "durationMs", entry.durationMs },
			{ "tokens", { { "input", entry.tokens.input }, { "output", entry.tokens.output },
				{ "cacheRead", entry.tokens.cacheRead }, { "cacheWrite", entry.tokens.cacheWrite } } } };
		if (Detail() == ActivityDetail::Full && CanSeal())
		{
			line["sealed"] = Seal(Json{ { "arguments", entry.arguments }, { "result", entry.result } }.dump(-1, ' ', false, Json::error_handler_t::replace));
			line["arguments"] = "";
		}
		else if (Detail() == ActivityDetail::Full)
			line["result"] = entry.result;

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
#ifndef _WIN32
		stream.close();   // personal: only the owner reads the log
		std::filesystem::permissions(folder / ("activity-" + day + ".jsonl"), std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
			std::filesystem::perm_options::replace, error);
#endif
	}

	std::vector<Json> ReadActivity(const std::filesystem::path& folder, const ActivityQuery& query)
	{
		std::vector<std::filesystem::path> files;
		std::error_code error;
		for (const auto& item : std::filesystem::directory_iterator(folder, error))
		{
			const std::string name = ToUtf8(item.path().filename());
			if (name.rfind("activity-", 0) == 0 && item.path().extension() == ".jsonl")
				files.push_back(item.path());
		}
		std::sort(files.begin(), files.end());   // the names sort by day
		if (files.size() > static_cast<size_t>(std::max(query.days, 1)))
			files.erase(files.begin(), files.end() - std::max(query.days, 1));

		std::string words = query.words;
		std::transform(words.begin(), words.end(), words.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
		std::vector<Json> entries;
		for (const std::filesystem::path& file : files)
		{
			std::ifstream stream(file, std::ios::binary);
			for (std::string text; std::getline(stream, text);)
			{
				Json entry = Json::parse(text, nullptr, false);
				if (!entry.is_object())
					continue;
				if (entry.contains("sealed"))
				{
					const std::optional<std::string> opened = Unseal(entry["sealed"].get<std::string>());
					const Json inner = opened ? Json::parse(*opened, nullptr, false) : Json();
					if (inner.is_object())
					{
						entry["arguments"] = inner.value("arguments", "");
						entry["result"] = inner.value("result", "");
					}
					else
						entry["arguments"] = "(sealed for another person or machine)";
					entry.erase("sealed");
				}
				std::string lower = entry.dump(-1, ' ', false, Json::error_handler_t::replace);
				std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
				std::istringstream split(words);
				bool matches = true;
				for (std::string word; matches && split >> word;)
					matches = lower.find(word) != std::string::npos;
				if (matches)
					entries.push_back(std::move(entry));
			}
		}
		if (entries.size() > static_cast<size_t>(std::max(query.limit, 1)))
			entries.erase(entries.begin(), entries.end() - std::max(query.limit, 1));
		return entries;
	}

	int PackActivity(const std::filesystem::path& folder, int keepDays, std::string& error)
	{
		const std::string cutoff = NowUtc().substr(0, 10);   // YYYY-MM-DD; days are compared as text
		const auto daysBefore = [](std::string day, int count)
		{
			std::tm date{};
			date.tm_year = std::stoi(day.substr(0, 4)) - 1900;
			date.tm_mon = std::stoi(day.substr(5, 2)) - 1;
			date.tm_mday = std::stoi(day.substr(8, 2)) - count;
			date.tm_hour = 12;
			std::mktime(&date);   // normalises the day into the right month and year
			char text[11] = {};
			std::strftime(text, sizeof(text), "%Y-%m-%d", &date);
			return std::string(text);
		};
		const std::string oldestKept = daysBefore(cutoff, std::max(keepDays, 1) - 1);

		std::vector<std::filesystem::path> days;
		std::error_code listError;
		for (const auto& item : std::filesystem::directory_iterator(folder, listError))
		{
			const std::string name = ToUtf8(item.path().filename());   // activity-YYYY-MM-DD.jsonl
			if (name.size() == 25 && name.rfind("activity-", 0) == 0 && name.substr(19) == ".jsonl" && name.substr(9, 10) < oldestKept)
				days.push_back(item.path());
		}
		std::sort(days.begin(), days.end());
		int packed = 0;
		for (const std::filesystem::path& day : days)
		{
			const std::string name = ToUtf8(day.filename());
			const std::filesystem::path month = folder / ("activity-" + name.substr(9, 7) + "-00-packed.jsonl");
			{
				std::ifstream source(day, std::ios::binary);
				std::ofstream target(month, std::ios::binary | std::ios::app);
				target << source.rdbuf();
				if (!target)
				{
					error = "Could not write " + ToUtf8(month);
					return packed;
				}
			}
			std::error_code removeError;
			if (!std::filesystem::remove(day, removeError))
			{
				error = "Packed " + name + " but could not remove it: " + removeError.message();
				return packed;
			}
			++packed;
		}
		return packed;
	}

	std::string ActivityToText(const std::vector<Json>& entries)
	{
		std::string text;
		for (const Json& entry : entries)
		{
			const std::string time = entry.value("time", "");
			text += time.substr(0, std::min<size_t>(time.size(), 19)) + "  " + entry.value("client", "") + "  " + entry.value("action", "") + "  " +
				entry.value("outcome", "") + "  " + entry.value("arguments", "") + "\n";
			if (const std::string result = entry.value("result", ""); !result.empty())
				text += "    " + result.substr(0, 400) + (result.size() > 400 ? "..." : "") + "\n";
		}
		return text.empty() ? std::string("No activity found\n") : text;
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
