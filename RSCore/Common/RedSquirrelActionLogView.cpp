#include "RedSquirrelActionLogView.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace redsquirrel
{
	namespace
	{
		std::string Lowered(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::vector<std::string> SplitNames(const std::string& names)
		{
			std::vector<std::string> parts;
			std::string current;
			for (const char letter : names + ",")
			{
				if (letter == ',' || letter == ' ' || letter == ';')
				{
					if (!current.empty())
						parts.push_back(Lowered(current));
					current.clear();
				}
				else
					current += letter;
			}
			return parts;
		}

		std::string CsvCell(const std::string& text)
		{
			std::string cell = text;
			if (!cell.empty() && (cell.front() == '=' || cell.front() == '+' || cell.front() == '-' || cell.front() == '@'))
				cell.insert(cell.begin(), '\'');
			if (cell.find_first_of(",\"\r\n") == std::string::npos)
				return cell;
			std::string quoted = "\"";
			for (const char letter : cell)
			{
				if (letter == '"')
					quoted += '"';
				quoted += letter;
			}
			return quoted + "\"";
		}

		std::string MarkdownCell(const std::string& text)
		{
			std::string cell;
			for (const char letter : text)
			{
				if (letter == '|')
					cell += "\\|";
				else if (letter == '\n' || letter == '\r')
					cell += ' ';
				else
					cell += letter;
			}
			return cell;
		}
	}

	void ActionFilterSetKind(ActionFilter& filter, ActionKind kind, bool on)
	{
		filter.kinds = (on ? (filter.kinds | ActionKindBit(kind)) : (filter.kinds & ~ActionKindBit(kind)));
	}

	void ActionFilterSetSource(ActionFilter& filter, ActionSource source, bool on)
	{
		filter.sources = (on ? (filter.sources | ActionSourceBit(source)) : (filter.sources & ~ActionSourceBit(source)));
	}

	bool ActionFilterKindsFromText(ActionFilter& filter, const std::string& names)
	{
		std::uint32_t kinds = 0;
		const std::vector<std::string> parts = SplitNames(names);
		if (parts.empty() || (parts.size() == 1 && parts[0] == "all"))
		{
			filter.kinds = 0xFFFFFFFFu;
			return true;
		}
		for (const std::string& part : parts)
		{
			ActionKind kind = ActionKind::Process;
			if (!ActionKindFromName(part, kind))
				return false;
			kinds |= ActionKindBit(kind);
		}
		filter.kinds = kinds;
		return true;
	}

	bool ActionFilterSourcesFromText(ActionFilter& filter, const std::string& names)
	{
		std::uint32_t sources = 0;
		const std::vector<std::string> parts = SplitNames(names);
		if (parts.empty() || (parts.size() == 1 && parts[0] == "all"))
		{
			filter.sources = 0xFFFFFFFFu;
			return true;
		}
		for (const std::string& part : parts)
		{
			ActionSource source = ActionSource::Person;
			if (!ActionSourceFromName(part, source))
				return false;
			sources |= ActionSourceBit(source);
		}
		filter.sources = sources;
		return true;
	}

	bool ActionMatches(const ActionEntry& entry, const ActionFilter& filter)
	{
		if ((filter.kinds & ActionKindBit(entry.kind)) == 0 || (filter.sources & ActionSourceBit(entry.source)) == 0)
			return false;
		if (entry.level == ActionLevel::Detail && !filter.showDetail)
			return false;
		if (filter.notOkOnly && entry.result == "ok")
			return false;
		if (filter.text.empty())
			return true;
		const std::string wanted = Lowered(filter.text);
		for (const std::string& field : { entry.target, entry.result, entry.note, std::string(ActionKindName(entry.kind)), std::string(ActionSourceName(entry.source)) })
			if (Lowered(field).find(wanted) != std::string::npos)
				return true;
		return false;
	}

	std::vector<ActionEntry> ActionTimeline(const std::vector<ActionEntry>& oldestFirst, const ActionFilter& filter, std::size_t maxCount)
	{
		std::vector<ActionEntry> shown;
		for (auto entry = oldestFirst.rbegin(); entry != oldestFirst.rend() && shown.size() < maxCount; ++entry)
			if (ActionMatches(*entry, filter))
				shown.push_back(*entry);
		return shown;
	}

	std::string ActionLocalTimeText(const ActionEntry& entry)
	{
		std::string local = ActionEntryToJson(entry).value("local", std::string());
		return (local.size() >= 19 ? (local.substr(0, 10) + " " + local.substr(11, 8)) : local);
	}

	std::string ActionUtcTimeText(const ActionEntry& entry)
	{
		const std::string utc = ActionEntryToJson(entry).value("t", std::string());
		return (utc.size() >= 19 ? (utc.substr(0, 10) + " " + utc.substr(11, 8)) : utc);
	}

	std::string ActionDurationText(std::int64_t millis)
	{
		char text[32];
		if (millis < 1000)
			std::snprintf(text, sizeof(text), "%lld ms", static_cast<long long>(millis));
		else if (millis < 60000)
			std::snprintf(text, sizeof(text), "%.1f s", static_cast<double>(millis) / 1000.0);
		else
			std::snprintf(text, sizeof(text), "%lld min %lld s", static_cast<long long>(millis / 60000), static_cast<long long>((millis / 1000) % 60));
		return text;
	}

	std::string ActionLogCsv(const std::vector<ActionEntry>& entries)
	{
		std::string csv = "time_utc,time_local,source,kind,level,target,result,duration_ms,note\r\n";
		for (const ActionEntry& entry : entries)
			csv += ActionUtcTimeText(entry) + "," + ActionLocalTimeText(entry) + "," + ActionSourceName(entry.source) + "," + ActionKindName(entry.kind) + ","
				+ ActionLevelName(entry.level) + "," + CsvCell(entry.target) + "," + CsvCell(entry.result) + "," + std::to_string(entry.durationMillis) + ","
				+ CsvCell(entry.note) + "\r\n";
		return csv;
	}

	std::string ActionLogMarkdown(const std::vector<ActionEntry>& entries, const std::string& title, const std::string& filterText)
	{
		std::string markdown = "# " + title + "\n\n";
		markdown += std::to_string(entries.size()) + " entries, newest first" + (filterText.empty() ? std::string() : " (" + filterText + ")")
			+ ". Times are local, with UTC in the CSV. Nothing here leaves this PC unless you send this file.\n\n";
		markdown += "| Time | Source | Kind | Target | Result | Duration | Note |\n| --- | --- | --- | --- | --- | --- | --- |\n";
		for (const ActionEntry& entry : entries)
			markdown += "| " + ActionLocalTimeText(entry) + " | " + ActionSourceName(entry.source) + " | " + ActionKindName(entry.kind) + " | " + MarkdownCell(entry.target)
				+ " | " + MarkdownCell(entry.result) + " | " + ActionDurationText(entry.durationMillis) + " | " + MarkdownCell(entry.note) + " |\n";
		return markdown;
	}

	ActionCounts CountActions(const std::vector<ActionEntry>& entries)
	{
		ActionCounts counts;
		counts.total = entries.size();
		for (const ActionEntry& entry : entries)
			if (entry.result.rfind("refused", 0) == 0 || entry.result.rfind("failed", 0) == 0 || entry.result.rfind("not started", 0) == 0)
				++counts.refused;
		return counts;
	}
}
