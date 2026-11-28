#pragma once

// What the Log tab shows of the action log (RedSquirrelActionLog.h), as plain functions so tests cover it: the filter (kind, source,
// the detail level, a text search), the newest-first list, and the two export texts (CSV and Markdown) the existing report export writes.

#include <cstdint>
#include <string>
#include <vector>

#include "RedSquirrelActionLog.h"

namespace redsquirrel
{
	struct ActionFilter
	{
		std::uint32_t kinds = 0xFFFFFFFFu;      // bit per ActionKind
		std::uint32_t sources = 0xFFFFFFFFu;    // bit per ActionSource
		bool showDetail = false;                // housekeeping entries (ActionLevel::Detail) are hidden unless this is on
		bool notOkOnly = false;                 // only entries whose result is not exactly "ok" (refusals, exit codes, HTTP answers)
		std::string text;                       // case-insensitive, in target, result, note, kind and source; empty: everything
	};

	inline std::uint32_t ActionKindBit(ActionKind kind) { return (1u << static_cast<unsigned>(kind)); }
	inline std::uint32_t ActionSourceBit(ActionSource source) { return (1u << static_cast<unsigned>(source)); }

	// A filter with one kind (or source) switched on or off.
	void ActionFilterSetKind(ActionFilter& filter, ActionKind kind, bool on);
	void ActionFilterSetSource(ActionFilter& filter, ActionSource source, bool on);
	// "outbound,process" -> kinds; an unknown name makes the result false and leaves the filter as it was. "all" or empty: every kind.
	bool ActionFilterKindsFromText(ActionFilter& filter, const std::string& names);
	bool ActionFilterSourcesFromText(ActionFilter& filter, const std::string& names);

	bool ActionMatches(const ActionEntry& entry, const ActionFilter& filter);
	// The entries that match, newest first (the input is oldest first, as ActionLogRecent gives it); at most maxCount.
	std::vector<ActionEntry> ActionTimeline(const std::vector<ActionEntry>& oldestFirst, const ActionFilter& filter, std::size_t maxCount = 5000);

	// "2026-11-18 14:59:20" in local time and the same moment in UTC; the strings the page and the exports show.
	std::string ActionLocalTimeText(const ActionEntry& entry);
	std::string ActionUtcTimeText(const ActionEntry& entry);
	std::string ActionDurationText(std::int64_t millis);   // "12 ms", "3.4 s", "2 min 5 s"

	// time_utc,time_local,source,kind,level,target,result,duration_ms,note. Cells that start with = + - @ get a leading ' (no spreadsheet formulas).
	std::string ActionLogCsv(const std::vector<ActionEntry>& entries);
	// A heading, a line of what was filtered, and a table (| separators and line ends in cells are escaped).
	std::string ActionLogMarkdown(const std::vector<ActionEntry>& entries, const std::string& title, const std::string& filterText);

	// Counts for the header chips.
	struct ActionCounts
	{
		std::size_t total = 0;
		std::size_t refused = 0;    // a result that starts with "refused" or "failed" or "not started"
	};
	ActionCounts CountActions(const std::vector<ActionEntry>& entries);
}
