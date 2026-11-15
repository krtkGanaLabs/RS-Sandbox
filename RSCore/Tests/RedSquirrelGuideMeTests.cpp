// Guide me routes (docs/plans/guideme.md): the loader and its problem list, ticking from app events, skip, leave and resume,
// and progress kept per repository. The acceptance walk is tests/ui/guideme.rsui; these are the rules under it.
#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "RedSquirrelGuideMe.h"
#include "RedSquirrelUserData.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	std::string Tick() { return "2026-01-01T00:00:00Z"; }

	std::string ReadAll(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	std::filesystem::path TempFolder(const char* name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / (std::string("rs-guideme-") + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::ofstream(file, std::ios::binary) << text;
	}

	// A route of three steps: a branch, a page of Git (narrowed to "changes") and the checks.
	std::string RouteText(const std::string& id = "demo", int version = 1)
	{
		return R"({ "id": ")" + id + R"(", "version": )" + std::to_string(version) + R"(, "title": "Demo route", "goal": "Try it",
			"steps": [
				{ "id": "pick", "place": "git", "page": "branches", "highlight": "Focus on this branch", "title": "Pick the branch", "why": "Because.",
					"done_on": "branch.focused", "note": "Reviewing {branch}" },
				{ "id": "changes", "place": "git", "page": "changes", "title": "Read the changes", "why": "To see the size.",
					"done_on": "git.page.opened", "note": "Read {page}" },
				{ "id": "checks", "place": "pr", "title": "Run the checks", "why": "Cheap.", "done_on": "pr.checks.ran", "note": "{findings} findings" }
			] })";
	}

	GuideLoad OneRoute(const std::string& text = RouteText())
	{
		GuideLoad load;
		std::optional<GuideRoute> route = ParseGuideRoute(text, "demo.json", load.problems);
		EXPECT_TRUE(route.has_value());
		EXPECT_TRUE(load.problems.empty());
		if (route)
			load.routes.push_back(*route);
		return load;
	}

	GuideEvent Event(const std::string& name, std::map<std::string, std::string> data = {})
	{
		return { name, std::move(data) };
	}

	std::string AllProblems(const std::vector<GuideProblem>& problems)
	{
		std::string text;
		for (const GuideProblem& problem : problems)
			text += problem.Text() + "\n";
		return text;
	}
}

// ---- the loader -------------------------------------------------------------------------------------------------------

TEST(RedSquirrelGuideMeLoader, TheShippedRoutesLoadWithoutProblems)
{
	const GuideLoad load = LoadGuideRoutes(std::filesystem::path(REDSQUIRREL_GUIDEME_DATA) / "routes");
	EXPECT_TRUE(load.problems.empty()) << AllProblems(load.problems);
	EXPECT_EQ(load.badFiles, 0);
	std::vector<std::string> ids;
	for (const GuideRoute& route : load.routes)
		ids.push_back(route.id);
	EXPECT_EQ(ids, (std::vector<std::string>{ "understand-repo", "review-branch", "find-failing-test", "nightly-checks" }));
	const GuideRoute& review = load.routes[1];
	EXPECT_EQ(review.title, "Review a branch before merge");
	ASSERT_EQ(review.steps.size(), 5u);
	const char* const expected[][2] = { { "pick", "branch.focused" }, { "changes", "git.page.opened" }, { "checks", "pr.checks.ran" },
		{ "static", "tests.static.ran" }, { "review", "review.done" } };
	for (std::size_t index = 0; index < 5; ++index)
	{
		EXPECT_EQ(review.steps[index].id, expected[index][0]);
		EXPECT_EQ(review.steps[index].doneOn, expected[index][1]);
		EXPECT_FALSE(review.steps[index].why.empty()) << review.steps[index].id;
	}
	EXPECT_EQ(review.steps[1].page, "changes");
}

TEST(RedSquirrelGuideMeLoader, TheShippedSchemaAgreesWithTheCode)
{
	const Json schema = Json::parse(ReadAll(std::filesystem::path(REDSQUIRREL_GUIDEME_DATA) / "routes.schema.json"), nullptr, false);
	ASSERT_TRUE(schema.is_object());
	const Json& step = schema["$defs"]["step"];
	std::vector<std::string> events = step["properties"]["done_on"]["enum"].get<std::vector<std::string>>();
	EXPECT_EQ(events, GuideEvents());
	EXPECT_EQ(step["properties"]["place"]["enum"].get<std::vector<std::string>>(), GuidePlaces());
	for (const char* required : { "id", "place", "title", "why", "done_on" })
		EXPECT_NE(std::find(step["required"].begin(), step["required"].end(), required), step["required"].end()) << required;
	EXPECT_FALSE(step["additionalProperties"].get<bool>());
}

TEST(RedSquirrelGuideMeLoader, TheBrokenFixtureIsOneFileWithTwoNamedProblems)
{
	const GuideLoad load = LoadGuideRoutes(REDSQUIRREL_GUIDEME_BROKEN);
	EXPECT_TRUE(load.routes.empty());   // never half a route
	EXPECT_EQ(load.badFiles, 1);
	const std::string text = AllProblems(load.problems);
	EXPECT_NE(text.find("broken.json: step 1 'one': unknown event 'no.such.event'"), std::string::npos) << text;
	EXPECT_NE(text.find("broken.json: step 2 'one': step id 'one' is used twice"), std::string::npos) << text;
}

TEST(RedSquirrelGuideMeLoader, EveryKindOfMistakeIsAReasonAndNeverARoute)
{
	const auto with = [](const std::string& from, const std::string& to)
	{
		std::string text = RouteText();
		const std::size_t at = text.find(from);
		EXPECT_NE(at, std::string::npos) << from;
		return text.replace(at, from.size(), to);
	};
	const struct { std::string text, reason; } cases[] = {
		{ "{ not json", "not valid JSON" },
		{ "[1, 2]", "a route is one JSON object" },
		{ with("\"id\": \"demo\"", "\"idd\": \"demo\""), "missing 'id'" },
		{ with("\"id\": \"demo\"", "\"id\": \"Demo Route\""), "may hold lower case letters" },
		{ with("\"version\": 1", "\"version\": 0"), "'version' must be a whole number from 1" },
		{ with("\"title\": \"Demo route\"", "\"title\": 4"), "'title' must be a non-empty text" },
		{ with("\"done_on\": \"pr.checks.ran\"", "\"done_on\": \"pr.chekcs.ran\""), "step 3 'checks': unknown event 'pr.chekcs.ran'" },
		{ with("\"done_on\": \"pr.checks.ran\"", "\"done_onn\": \"pr.checks.ran\""), "step 3 'checks': unknown field 'done_onn'" },
		{ with("\"place\": \"pr\"", "\"place\": \"prr\""), "step 3 'checks': unknown place 'prr'" },
		{ with("\"why\": \"Cheap.\", ", ""), "step 3 'checks': missing 'why'" },
		{ with("\"id\": \"changes\"", "\"id\": \"pick\""), "step id 'pick' is used twice (steps 1 and 2)" },
		{ with("{findings} findings", "{finding} findings"), "uses {finding}" },
		{ with("Reviewing {branch}", "Reviewing {branch"), "'note' has a { without a }" },
		{ with("\"title\": \"Pick the branch\"", "\"title\": \"Pick the branch\", \"required\": \"yes\""), "'required' must be true or false" },
		{ R"({ "id": "x", "version": 1, "title": "T", "steps": [] })", "'steps' must be a list with at least one step" },
		{ R"({ "id": "x", "version": 1, "title": "T", "steps": [ 7 ] })", "step 1: a step is a JSON object" },
	};
	for (const auto& item : cases)
	{
		std::vector<GuideProblem> problems;
		const std::optional<GuideRoute> route = ParseGuideRoute(item.text, "bad.json", problems);
		EXPECT_FALSE(route.has_value()) << item.reason;
		const std::string text = AllProblems(problems);
		EXPECT_NE(text.find("bad.json: "), std::string::npos) << text;
		EXPECT_NE(text.find(item.reason), std::string::npos) << "wanted: " << item.reason << "\ngot: " << text;
	}
}

TEST(RedSquirrelGuideMeLoader, AGoodRouteKeepsEverythingItSaid)
{
	std::vector<GuideProblem> problems;
	const std::optional<GuideRoute> route = ParseGuideRoute(RouteText("my-route", 3), "mine.json", problems);
	ASSERT_TRUE(route.has_value());
	EXPECT_TRUE(problems.empty());
	EXPECT_EQ(route->id, "my-route");
	EXPECT_EQ(route->version, 3);
	EXPECT_EQ(route->goal, "Try it");
	EXPECT_EQ(route->file, "mine.json");
	ASSERT_EQ(route->steps.size(), 3u);
	EXPECT_EQ(route->steps[0].highlight, "Focus on this branch");
	EXPECT_EQ(route->steps[0].note, "Reviewing {branch}");
	EXPECT_FALSE(route->steps[0].required);
}

TEST(RedSquirrelGuideMeLoader, OneBadFileLeavesTheOthersWorkingAndTwoFilesCannotShareAnId)
{
	const std::filesystem::path folder = TempFolder("loader");
	Write(folder / "a.json", RouteText("alpha"));
	Write(folder / "b.json", "{ \"id\": \"beta\" ");
	Write(folder / "c.json", RouteText("alpha"));   // the same id as a.json
	Write(folder / "d.json", RouteText("delta"));
	Write(folder / "notes.txt", "not a route");
	const GuideLoad load = LoadGuideRoutes(folder);
	ASSERT_EQ(load.routes.size(), 2u);
	EXPECT_EQ(load.routes[0].id, "alpha");
	EXPECT_EQ(load.routes[1].id, "delta");
	EXPECT_EQ(load.badFiles, 2);
	const std::string text = AllProblems(load.problems);
	EXPECT_NE(text.find("b.json: not valid JSON"), std::string::npos) << text;
	EXPECT_NE(text.find("c.json: route id 'alpha' is already used by a.json"), std::string::npos) << text;
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelGuideMeLoader, AMissingFolderIsAProblemNotACrash)
{
	const GuideLoad load = LoadGuideRoutes(std::filesystem::temp_directory_path() / "rs-guideme-nowhere");
	EXPECT_TRUE(load.routes.empty());
	EXPECT_EQ(load.badFiles, 1);
	ASSERT_EQ(load.problems.size(), 1u);
	EXPECT_NE(load.problems[0].reason.find("not there"), std::string::npos);
}

// ---- ticking, skip, leave and resume ----------------------------------------------------------------------------------------

TEST(RedSquirrelGuideMeTicking, AStepTicksOnItsEventAndTheNoteIsFilledFromTheEvent)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.ActiveRouteId(), "demo");
	EXPECT_EQ(guide.CurrentStepId(), "pick");
	EXPECT_EQ(guide.ProgressText("demo"), "0 of 3");
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Open);

	EXPECT_EQ(guide.Emit(Event("branch.focused", { { "branch", "bugfix/1174-empty" } })), 1);
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Done);
	EXPECT_EQ(guide.NoteOf("pick"), "Reviewing bugfix/1174-empty");
	EXPECT_EQ(guide.CurrentStepId(), "changes");
	EXPECT_EQ(guide.ProgressText("demo"), "1 of 3");
	EXPECT_FALSE(guide.Finished());
}

TEST(RedSquirrelGuideMeTicking, AnEventForAnotherStepOrAnotherPageDoesNothing)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.Emit(Event("tests.static.ran", { { "findings", "3" } })), 0);                    // no step waits for it
	EXPECT_EQ(guide.Emit(Event("git.page.opened", { { "page", "branches" } })), 0);                    // the step wants the changes page
	EXPECT_EQ(guide.Emit(Event("git.page.opened", { { "page", "Changes" } })), 1);                     // case does not matter
	EXPECT_EQ(guide.ProgressText("demo"), "1 of 3");
	EXPECT_EQ(guide.NoteOf("changes"), "Read Changes");
	EXPECT_EQ(guide.Emit(Event("git.page.opened", { { "page", "changes" } })), 0);                     // a step ticks once
	EXPECT_EQ(guide.CurrentStepId(), "pick");                                                          // the first still-open step
}

TEST(RedSquirrelGuideMeTicking, WithoutAnOpenRouteEventsAreIgnoredAndNothingIsRemembered)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	EXPECT_EQ(guide.Emit(Event("branch.focused", { { "branch", "x" } })), 0);
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Open);
	EXPECT_EQ(guide.ProgressText("demo"), "0 of 3");
}

TEST(RedSquirrelGuideMeTicking, AMissingFieldInTheEventShowsAsADashNotAHole)
{
	EXPECT_EQ(FillGuideNote("{findings} findings in {branch}", { { "branch", "main" } }), "- findings in main");
	EXPECT_EQ(FillGuideNote("no fields", {}), "no fields");
	EXPECT_EQ(FillGuideNote("{page}", { { "page", "" } }), "-");
}

TEST(RedSquirrelGuideMeTicking, SkipShowsAsSkippedCountsAsPassedAndIsNeverTickedLater)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	guide.Emit(Event("git.page.opened", { { "page", "changes" } }));
	EXPECT_EQ(guide.CurrentStepId(), "checks");
	ASSERT_TRUE(guide.Skip());
	EXPECT_EQ(guide.StateOf("checks"), GuideStepState::Skipped);
	EXPECT_EQ(std::string(GuideStepStateName(guide.StateOf("checks"))), "skipped");
	EXPECT_EQ(guide.ProgressText("demo"), "3 of 3");
	EXPECT_TRUE(guide.Finished());
	EXPECT_EQ(guide.CurrentStepId(), "");
	EXPECT_EQ(guide.Emit(Event("pr.checks.ran", { { "findings", "2" } })), 0);   // skipped stays skipped
	EXPECT_EQ(guide.StateOf("checks"), GuideStepState::Skipped);
	EXPECT_EQ(guide.NoteOf("checks"), "");
	std::string why;
	EXPECT_FALSE(guide.Skip(&why));   // nothing left to skip
	EXPECT_FALSE(why.empty());
}

TEST(RedSquirrelGuideMeTicking, ARequiredStepCannotBeSkipped)
{
	std::string text = RouteText();
	const std::string from = "\"title\": \"Pick the branch\"";
	text.replace(text.find(from), from.size(), from + ", \"required\": true");
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute(text));
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	std::string why;
	EXPECT_FALSE(guide.Skip(&why));
	EXPECT_NE(why.find("required"), std::string::npos);
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Open);
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	EXPECT_TRUE(guide.Skip());   // the next step is not required
}

TEST(RedSquirrelGuideMeTicking, LeavingKeepsTheProgressAndResumingPicksItUp)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	ASSERT_TRUE(guide.Skip());   // changes skipped
	guide.Leave();
	EXPECT_FALSE(guide.Active());
	EXPECT_EQ(guide.ActiveRouteId(), "");
	EXPECT_EQ(guide.Emit(Event("pr.checks.ran", { { "findings", "1" } })), 0);   // a left route does not tick
	const GuideRouteProgress left = guide.ProgressOf("demo");
	EXPECT_TRUE(left.started);
	EXPECT_FALSE(left.finished);
	EXPECT_EQ(guide.ProgressText("demo"), "2 of 3");

	ASSERT_TRUE(guide.Start("demo"));   // Resume
	EXPECT_EQ(guide.CurrentStepId(), "checks");
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Done);
	EXPECT_EQ(guide.StateOf("changes"), GuideStepState::Skipped);
	EXPECT_EQ(guide.NoteOf("pick"), "Reviewing b");
	EXPECT_EQ(guide.RestartNote(), "");
	EXPECT_EQ(guide.Emit(Event("pr.checks.ran", { { "findings", "4" } })), 1);
	EXPECT_TRUE(guide.Finished());
	EXPECT_TRUE(guide.ProgressOf("demo").finished);
	guide.Close();
	EXPECT_FALSE(guide.Active());
	EXPECT_TRUE(guide.ProgressOf("demo").finished);   // the record stays
}

TEST(RedSquirrelGuideMeTicking, StartAgainForgetsTheProgressOfThatRouteOnly)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	GuideLoad load = OneRoute();
	std::vector<GuideProblem> problems;
	load.routes.push_back(*ParseGuideRoute(RouteText("other"), "other.json", problems));
	guide.SetRoutes(load);
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("other"));
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	ASSERT_TRUE(guide.Start("demo"));
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	guide.Restart("demo");
	EXPECT_EQ(guide.ProgressText("demo"), "0 of 3");
	EXPECT_EQ(guide.CurrentStepId(), "pick");
	EXPECT_EQ(guide.ProgressText("other"), "1 of 3");
	guide.ResetRepository();
	EXPECT_FALSE(guide.Active());
	EXPECT_FALSE(guide.ProgressOf("other").started);
}

// ---- per repository -----------------------------------------------------------------------------------------------------------

TEST(RedSquirrelGuideMeProgress, EachRepositoryKeepsItsOwnProgress)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	guide.Emit(Event("branch.focused", { { "branch", "a-branch" } }));
	EXPECT_EQ(guide.ProgressText("demo"), "1 of 3");

	guide.SetRepository("repo-b");
	EXPECT_FALSE(guide.Active());   // the route in front belonged to repo-a
	EXPECT_FALSE(guide.ProgressOf("demo").started);
	EXPECT_EQ(guide.ProgressText("demo"), "0 of 3");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Open);
	guide.Emit(Event("branch.focused", { { "branch", "b-branch" } }));
	EXPECT_EQ(guide.NoteOf("pick"), "Reviewing b-branch");

	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.NoteOf("pick"), "Reviewing a-branch");
	EXPECT_EQ(guide.ProgressText("demo"), "1 of 3");
}

TEST(RedSquirrelGuideMeProgress, WithoutARepositoryNothingStartsAndNothingIsWritten)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute());
	EXPECT_FALSE(guide.Start("demo"));
	guide.SetRepository("repo-a");
	EXPECT_FALSE(guide.Start("no-such-route"));
	EXPECT_TRUE(store.Get("guideme").is_null() || store.Get("guideme").empty());
}

TEST(RedSquirrelGuideMeProgress, ARouteWhoseVersionChangedStartsAgainWithALine)
{
	UserDataStore store;
	GuideMe guide(store, &Tick);
	guide.SetRoutes(OneRoute(RouteText("demo", 1)));
	guide.SetRepository("repo-a");
	ASSERT_TRUE(guide.Start("demo"));
	guide.Emit(Event("branch.focused", { { "branch", "b" } }));
	guide.Leave();
	ASSERT_EQ(guide.ProgressText("demo"), "1 of 3");

	guide.SetRoutes(OneRoute(RouteText("demo", 2)));   // the file changed its steps and says so
	EXPECT_FALSE(guide.ProgressOf("demo").started);
	EXPECT_EQ(guide.ProgressText("demo"), "0 of 3");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_NE(guide.RestartNote().find("version 1 to 2"), std::string::npos) << guide.RestartNote();
	EXPECT_EQ(guide.StateOf("pick"), GuideStepState::Open);
	EXPECT_EQ(guide.CurrentStepId(), "pick");
}

TEST(RedSquirrelGuideMeProgress, ProgressIsSavedInTheUserDataStoreAndComesBack)
{
	const std::filesystem::path folder = TempFolder("store");
	{
		UserDataStore store;
		store.Open(folder);
		GuideMe guide(store, &Tick);
		guide.SetRoutes(OneRoute());
		guide.SetRepository("repo-a");
		ASSERT_TRUE(guide.Start("demo"));
		guide.Emit(Event("branch.focused", { { "branch", "kept" } }));
		ASSERT_TRUE(guide.Skip());
		EXPECT_TRUE(store.SaveAll());
	}
	ASSERT_TRUE(std::filesystem::exists(folder / "guideme.json"));
	const Json saved = Json::parse(ReadAll(folder / "guideme.json"));
	EXPECT_EQ(saved.value("$schema", std::string()), "rs-schema/guideme.schema.json");
	EXPECT_EQ(saved["repositories"]["repo-a"]["routes"]["demo"]["steps"]["pick"]["note"], "Reviewing kept");
	EXPECT_EQ(saved["repositories"]["repo-a"]["routes"]["demo"]["steps"]["changes"]["state"], "skipped");

	UserDataStore reopened;
	reopened.Open(folder);
	GuideMe guide(reopened, &Tick);
	guide.SetRoutes(OneRoute());
	guide.SetRepository("repo-a");
	EXPECT_EQ(guide.ProgressText("demo"), "2 of 3");
	ASSERT_TRUE(guide.Start("demo"));
	EXPECT_EQ(guide.CurrentStepId(), "checks");
	EXPECT_EQ(guide.NoteOf("pick"), "Reviewing kept");
	std::filesystem::remove_all(folder);
}

// ---- the event bus -----------------------------------------------------------------------------------------------------------

TEST(RedSquirrelGuideMeEvents, EventsComeOutInOrderOnceAndTheListIsBounded)
{
	GuideEventBus& bus = GuideEventBus::Instance();
	bus.Take();
	bus.Emit("branch.focused", { { "branch", "x" } });
	bus.Emit("review.done");
	std::vector<GuideEvent> taken = bus.Take();
	ASSERT_EQ(taken.size(), 2u);
	EXPECT_EQ(taken[0].name, "branch.focused");
	EXPECT_EQ(taken[0].data["branch"], "x");
	EXPECT_EQ(taken[1].name, "review.done");
	EXPECT_TRUE(bus.Take().empty());
	for (int count = 0; count < 200; ++count)
		bus.Emit("pr.checks.ran", { { "findings", std::to_string(count) } });
	taken = bus.Take();
	EXPECT_EQ(taken.size(), 64u);
	EXPECT_EQ(taken.back().data["findings"], "199");   // the newest are kept
}

TEST(RedSquirrelGuideMeEvents, EveryKnownEventTicksAStepThatWaitsForIt)
{
	for (const std::string& name : GuideEvents())
	{
		GuideStep step;
		step.doneOn = name;
		EXPECT_TRUE(GuideStepMatches(step, Event(name))) << name;
		EXPECT_FALSE(GuideStepMatches(step, Event("nothing.like.it"))) << name;
	}
}
