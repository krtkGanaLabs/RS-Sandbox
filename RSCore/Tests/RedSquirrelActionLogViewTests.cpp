#include <gtest/gtest.h>

#include "RedSquirrelActionLogView.h"

using namespace redsquirrel;

namespace
{
	constexpr std::int64_t kNoon = 1795003200000LL;   // 2026-11-18T12:00:00Z

	ActionEntry Entry(ActionKind kind, ActionSource source, const std::string& target, std::int64_t offsetMillis, ActionLevel level = ActionLevel::Normal)
	{
		ActionEntry entry;
		entry.utcMillis = kNoon + offsetMillis;
		entry.localOffsetMinutes = 60;
		entry.kind = kind;
		entry.source = source;
		entry.level = level;
		entry.target = target;
		entry.result = "ok";
		return entry;
	}

	std::vector<ActionEntry> Sample()
	{
		return {
			Entry(ActionKind::Git, ActionSource::Person, "git fetch origin", 0),
			Entry(ActionKind::Outbound, ActionSource::Person, "dev.azure.com/org/repo", 1000),
			Entry(ActionKind::File, ActionSource::Background, "C:/data/settings.json", 2000, ActionLevel::Detail),
			Entry(ActionKind::Job, ActionSource::Chain, "Chain nightly", 3000),
			Entry(ActionKind::Clipboard, ActionSource::Person, "clipboard", 4000),
		};
	}
}

TEST(ActionLogView, TheTimelineIsNewestFirstAndHidesDetailByDefault)
{
	const std::vector<ActionEntry> shown = ActionTimeline(Sample(), ActionFilter{});
	ASSERT_EQ(shown.size(), 4u);
	EXPECT_EQ(shown.front().target, "clipboard");
	EXPECT_EQ(shown.back().target, "git fetch origin");
	ActionFilter withDetail;
	withDetail.showDetail = true;
	EXPECT_EQ(ActionTimeline(Sample(), withDetail).size(), 5u);
	EXPECT_EQ(ActionTimeline(Sample(), withDetail, 2).size(), 2u);
}

TEST(ActionLogView, FiltersByKindSourceAndText)
{
	ActionFilter filter;
	ASSERT_TRUE(ActionFilterKindsFromText(filter, "git, outbound"));
	EXPECT_EQ(ActionTimeline(Sample(), filter).size(), 2u);
	ASSERT_TRUE(ActionFilterKindsFromText(filter, "all"));
	ASSERT_TRUE(ActionFilterSourcesFromText(filter, "chain"));
	const std::vector<ActionEntry> chain = ActionTimeline(Sample(), filter);
	ASSERT_EQ(chain.size(), 1u);
	EXPECT_EQ(chain[0].target, "Chain nightly");

	const ActionFilter before = filter;
	EXPECT_FALSE(ActionFilterKindsFromText(filter, "git,teleport"));
	EXPECT_EQ(filter.kinds, before.kinds);   // an unknown name changes nothing

	ActionFilter text;
	text.text = "AZURE";
	ASSERT_EQ(ActionTimeline(Sample(), text).size(), 1u);
	text.text = "person";   // the source name is searched too
	EXPECT_EQ(ActionTimeline(Sample(), text).size(), 3u);

	ActionFilter toggled;
	ActionFilterSetKind(toggled, ActionKind::Job, false);
	ActionFilterSetSource(toggled, ActionSource::Background, false);
	toggled.showDetail = true;
	EXPECT_EQ(ActionTimeline(Sample(), toggled).size(), 3u);   // no job, no background (the detail file entry was background)
}

TEST(ActionLogView, TimesAreShownLocalAndUtc)
{
	const ActionEntry entry = Entry(ActionKind::File, ActionSource::Person, "x", 0);
	EXPECT_EQ(ActionUtcTimeText(entry), "2026-11-18 12:00:00");
	EXPECT_EQ(ActionLocalTimeText(entry), "2026-11-18 13:00:00");
	EXPECT_EQ(ActionDurationText(12), "12 ms");
	EXPECT_EQ(ActionDurationText(3400), "3.4 s");
	EXPECT_EQ(ActionDurationText(125000), "2 min 5 s");
}

TEST(ActionLogView, CsvQuotesCellsAndBlocksSpreadsheetFormulas)
{
	ActionEntry entry = Entry(ActionKind::Process, ActionSource::Person, "tool --name \"a,b\"", 0);
	entry.result = "=HYPERLINK(\"http://evil\")";
	entry.note = "line one\nline two";
	entry.durationMillis = 42;
	const std::string csv = ActionLogCsv({ entry });
	EXPECT_EQ(csv.rfind("time_utc,time_local,source,kind,level,target,result,duration_ms,note\r\n", 0), 0u);
	EXPECT_NE(csv.find("2026-11-18 12:00:00,2026-11-18 13:00:00,person,process,normal,\"tool --name \"\"a,b\"\"\","), std::string::npos);
	EXPECT_NE(csv.find("'=HYPERLINK(\"\"http://evil\"\")"), std::string::npos);
	EXPECT_NE(csv.find(",42,\"line one\nline two\"\r\n"), std::string::npos);
}

TEST(ActionLogView, MarkdownIsATableWithEscapedCells)
{
	ActionEntry entry = Entry(ActionKind::Git, ActionSource::Chain, "git log --format=a|b", 0);
	entry.durationMillis = 2500;
	const std::string markdown = ActionLogMarkdown({ entry }, "RedSquirrel action log", "kind: git");
	EXPECT_EQ(markdown.rfind("# RedSquirrel action log\n\n1 entries, newest first (kind: git).", 0), 0u);
	EXPECT_NE(markdown.find("| Time | Source | Kind | Target | Result | Duration | Note |"), std::string::npos);
	EXPECT_NE(markdown.find("| 2026-11-18 13:00:00 | chain | git | git log --format=a\\|b | ok | 2.5 s |  |\n"), std::string::npos);
}

TEST(ActionLogView, RefusedAndFailedEntriesAreCounted)
{
	std::vector<ActionEntry> entries = Sample();
	entries[0].result = "refused: Scripts are off";
	entries[1].result = "failed: no network";
	entries[2].result = "not started: no such program";
	const ActionCounts counts = CountActions(entries);
	EXPECT_EQ(counts.total, 5u);
	EXPECT_EQ(counts.refused, 3u);
}
