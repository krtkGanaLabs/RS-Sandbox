#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelGearWalk.h"

using namespace redsquirrel;

namespace
{
	std::filesystem::path FreshFolder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
		std::filesystem::remove_all(folder);
		return folder;
	}

	WalkEvent Event(long long ms, const std::string& kind, const std::string& place, const std::string& item, int step = 0)
	{
		WalkEvent event;
		event.ms = ms;
		event.kind = kind;
		event.place = place;
		event.item = item;
		event.step = step;
		return event;
	}

	// Ask a question, open PR, click Reviews, a request fails, the person marks it, the recording stops.
	std::filesystem::path RecordSample(const std::filesystem::path& root)
	{
		WalkWriter writer(root, "20261110-2300", { { "version", "0.9.8" }, { "client", "ui" } });
		EXPECT_TRUE(writer.Ok()) << writer.Problem();
		writer.Write(Event(0, "start", "", ""));
		WalkEvent ask = Event(400, "click", "Ask", "", 1);
		ask.raw = "##RedSquirrelInput";
		writer.Write(ask);
		WalkEvent typed = Event(1200, "type", "Ask", "", 2);
		typed.raw = "##RedSquirrelInput";
		typed.text = "12 characters";
		typed.outcome = "masked";
		writer.Write(typed);
		WalkEvent enter = Event(1500, "key", "Ask", "", 3);
		enter.text = "Enter";
		writer.Write(enter);
		writer.Write(Event(2600, "place", "PR", ""));
		WalkEvent reviews = Event(6000, "click", "PR", "Reviews", 4);
		reviews.x = 120.0f;
		reviews.y = 40.0f;
		reviews.shot = "shots/001.png";
		reviews.keywords = { "pr" };
		writer.Write(reviews);
		WalkEvent command = Event(6100, "command", "", "ado_pr", 0);
		command.outcome = "signed out: sign in to Azure DevOps";
		writer.Write(command);
		WalkEvent mark = Event(7000, "mark", "PR", "", 0);
		mark.text = "the list stays empty";
		mark.shot = "shots/002.png";
		writer.Write(mark);
		writer.Write(Event(7500, "stop", "", ""));
		return writer.Folder();
	}
}

TEST(RedSquirrelGearWalk, AWalkIsWrittenLineByLineAndReadBack)
{
	const std::filesystem::path root = FreshFolder("redsquirrel_gear_walk");
	const std::filesystem::path folder = RecordSample(root);
	EXPECT_TRUE(std::filesystem::is_directory(folder / "shots"));
	const std::vector<WalkEvent> events = ReadWalk(folder);
	ASSERT_EQ(events.size(), 9u);
	EXPECT_EQ(events[1].raw, "##RedSquirrelInput");
	EXPECT_EQ(events[5].keywords, std::vector<std::string>{ "pr" });
	EXPECT_FLOAT_EQ(events[5].x, 120.0f);

	const WalkSummary summary = SummarizeWalk(folder);
	EXPECT_EQ(summary.steps, 4);
	EXPECT_EQ(summary.shots, 2);
	EXPECT_EQ(summary.errors, 1) << "the failed command";
	EXPECT_EQ(summary.marks, 1);
	EXPECT_TRUE(summary.complete);
	EXPECT_FALSE(summary.started.empty());

	// A walk without its stop (the app crashed) is listed as cut off, with every line written before.
	std::ofstream(root / "20261110-2200" / "walk.jsonl") << "";
	WalkWriter crashed(root, "20261110-2201", {});
	crashed.Write(Event(10, "click", "Home", "Open a folder", 1));
	const std::vector<WalkSummary> walks = ListWalks(root);
	ASSERT_GE(walks.size(), 2u);
	EXPECT_EQ(walks[0].name, "20261110-2300") << "newest first";
	const auto cut = std::find_if(walks.begin(), walks.end(), [](const WalkSummary& walk) { return walk.name == "20261110-2201"; });
	ASSERT_NE(cut, walks.end());
	EXPECT_FALSE(cut->complete);
	EXPECT_EQ(cut->steps, 1);
}

TEST(RedSquirrelGearWalk, AReportAWalkthroughAndADraftTest)
{
	const std::filesystem::path folder = RecordSample(FreshFolder("redsquirrel_gear_outputs"));
	const WalkSummary summary = SummarizeWalk(folder);
	const std::vector<WalkEvent> events = ReadWalk(folder);

	const std::string report = WalkToReport(summary, events);
	EXPECT_NE(report.find("## What went wrong"), std::string::npos);
	EXPECT_NE(report.find("RedSquirrel ran `ado_pr`: signed out"), std::string::npos) << report;
	EXPECT_NE(report.find("In PR, click **Reviews**"), std::string::npos) << "the steps before the error";
	EXPECT_NE(report.find("Marked: the list stays empty"), std::string::npos);
	EXPECT_NE(report.find("![00:07.000](shots/002.png)"), std::string::npos) << "the mark's own shot";

	const std::string walkthrough = WalkToWalkthrough(summary, events);
	EXPECT_NE(walkthrough.find("1. In Ask, click **##RedSquirrelInput**"), std::string::npos) << walkthrough;
	EXPECT_NE(walkthrough.find("4. Go to **PR**"), std::string::npos);
	EXPECT_NE(walkthrough.find("5. In PR, click **Reviews**\n\n   ![Step 5](shots/001.png)"), std::string::npos) << walkthrough;

	const std::string draft = WalkToRsui(summary, events);
	EXPECT_NE(draft.find("click \"##RedSquirrelInput\" in \"Ask\""), std::string::npos) << draft;
	EXPECT_NE(draft.find("# typed 12 characters here (masked): fill in"), std::string::npos) << "masked text is never guessed";
	EXPECT_NE(draft.find("press Enter"), std::string::npos);
	EXPECT_NE(draft.find("place pr"), std::string::npos);
	EXPECT_NE(draft.find("wait 2\nclick \"Reviews\" in \"PR\""), std::string::npos) << "a long pause before the click";
	EXPECT_NE(draft.find("screenshot 001"), std::string::npos);
}

TEST(RedSquirrelGearWalk, StepsAreListedInPlainWordsAndOnlyThePersonsStepsCount)
{
	const std::filesystem::path folder = RecordSample(FreshFolder("redsquirrel_gear_plain_steps"));
	const WalkSummary summary = SummarizeWalk(folder);
	const std::vector<WalkEvent> events = ReadWalk(folder);

	const std::vector<WalkEvent> steps = WalkPersonSteps(events);
	ASSERT_EQ(steps.size(), 4u) << "the place change, the failed command and the mark are not steps";
	EXPECT_EQ(WalkStepTitle(steps[0]), "Clicked ##RedSquirrelInput") << "an unlabelled item is named by its id";
	EXPECT_EQ(WalkStepTitle(steps[1]), "Typed 12 characters into ##RedSquirrelInput");
	EXPECT_EQ(WalkStepTitle(steps[2]), "Pressed Enter");
	EXPECT_EQ(WalkStepTitle(steps[3]), "Clicked Reviews");
	EXPECT_EQ(WalkStepTitle(events[4]), "") << "a place is not a step";
	EXPECT_EQ(WalkStepTitle(events[6]), "") << "nor is a command";

	// Steps only: the numbers are the step count, with no "Go to" lines between them.
	const std::string walkthrough = WalkToWalkthrough(summary, events, true);
	EXPECT_NE(walkthrough.find("1. Clicked ##RedSquirrelInput"), std::string::npos) << walkthrough;
	EXPECT_NE(walkthrough.find("4. Clicked Reviews\n\n   ![Step 4](shots/001.png)"), std::string::npos) << walkthrough;
	EXPECT_EQ(walkthrough.find("5."), std::string::npos) << walkthrough;
	EXPECT_EQ(walkthrough.find("Go to"), std::string::npos);

	// The report lists the steps and, when the app gives them, its version and the last log lines.
	WalkReportContext context;
	context.appVersion = "RedSquirrel 0.9.8";
	context.lastLogLines = std::vector<std::string>{ "10:00 INFO Closing" };
	const std::string report = WalkToReport(summary, events, context);
	EXPECT_NE(report.find("## Steps\n\n1. Clicked ##RedSquirrelInput"), std::string::npos) << report;
	EXPECT_NE(report.find("4. Clicked Reviews"), std::string::npos);
	EXPECT_NE(report.find("## App version\n\nRedSquirrel 0.9.8"), std::string::npos);
	EXPECT_NE(report.find("## Last log lines\n\n    10:00 INFO Closing"), std::string::npos);
	EXPECT_EQ(WalkToReport(summary, events).find("App version"), std::string::npos) << "without the app, no such sections";

	// The draft says it is a draft that a person reviews.
	const std::string draft = WalkToRsui(summary, events);
	EXPECT_NE(draft.find("Draft UI test"), std::string::npos);
	EXPECT_NE(draft.find("reviews it"), std::string::npos);
}

TEST(RedSquirrelGearWalk, CommandsReadWalksAndRecordingNeedsTheApp)
{
	const std::filesystem::path root = FreshFolder("redsquirrel_gear_commands");
	RecordSample(root);
	CommandRegistry registry({ "repo", root }, std::make_shared<ActivityLog>(root / "activity"));
	AddGearCommands(registry, root);
	const CommandCaller mcp{ "mcp:claude", DefaultMaxTier("mcp:claude"), "chat-1", {} };

	const CommandResult listed = registry.Run("gear_recordings", Json::object(), mcp);
	ASSERT_EQ(listed.error, "");
	ASSERT_EQ(listed.data.size(), 1u);
	EXPECT_EQ(listed.data[0]["errors"], 1);
	EXPECT_NE(registry.Run("gear_report", Json::object(), mcp).text.find("What went wrong"), std::string::npos) << "empty name: the newest";
	EXPECT_NE(registry.Run("gear_draft_test", { { "name", "20261110-2300" } }, mcp).text.find("click \"Reviews\""), std::string::npos);
	EXPECT_EQ(registry.Run("gear_recording", { { "name", "20261110-2300" }, { "limit", 2 } }, mcp).data["events"].size(), 2u);
	EXPECT_NE(registry.Run("gear_walkthrough", { { "name", "../escape" } }, mcp).error.find("no recording"), std::string::npos);
	EXPECT_NE(registry.Run("gear_record_start", Json::object(), mcp).error.find("needs the RedSquirrel app"), std::string::npos);

	// With the app's control lent: an MCP caller may start and stop (Change tier); the person sees REC.
	CommandRegistry withApp({ "repo", root }, std::make_shared<ActivityLog>(root / "activity2"));
	bool recording = false;
	std::string startedBy;
	GearControl control;
	control.start = [&](const std::string& client) { recording = true; startedBy = client; return std::string("20261111-0000"); };
	control.stop = [&] { recording = false; return std::string("20261111-0000"); };
	control.mark = [&](const std::string& note) { return "marked: " + note; };
	control.recording = [&] { return recording; };
	AddGearCommands(withApp, root, control);
	EXPECT_NE(withApp.Run("gear_mark", { { "note", "x" } }, mcp).error.find("nothing is being recorded"), std::string::npos);
	EXPECT_NE(withApp.Run("gear_record_start", Json::object(), mcp).text.find("REC"), std::string::npos);
	EXPECT_TRUE(recording);
	EXPECT_EQ(withApp.Run("gear_mark", { { "note", "empty list" } }, mcp).text, "marked: empty list");
	EXPECT_EQ(withApp.Run("gear_record_stop", Json::object(), mcp).error, "");
	EXPECT_FALSE(recording);
}
