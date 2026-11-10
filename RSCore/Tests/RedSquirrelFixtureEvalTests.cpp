#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>

#include "RSCore.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelAtlasTree.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelContextSeed.h"
#include "RedSquirrelEval.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSequence.h"
#include "RedSquirrelViewCommands.h"

using namespace redsquirrel;

// The machine fixture copies the shapes of a large process-automation code base (an axis base with virtual
// hooks, a worker thread woken by a condition variable, command variants with callbacks, macros, a resource
// registry) with generic names. Every question in machine.eval.json must keep its answer.
TEST(RedSquirrelFixtureEval, TheMachineFixtureAnswersEveryQuestion)
{
	const std::filesystem::path fixtures = REDSQUIRREL_FIXTURES;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_fixture_eval";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);   // copy makes the last folder, not its parents
	std::filesystem::copy(fixtures / "machine", folder / "repo", std::filesystem::copy_options::recursive);

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("machine", ToUtf8(folder / "repo"));
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);

	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	GraphQueries graph(core.GetDatabase(), core.Settings().retrieval.minEdgeConfidence);
	CommandRegistry registry({ repository.id, folder / "repo" }, nullptr);
	AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, folder / "repo", 4, 6000 });
	AddViewCommands(registry, { core.GetDatabase(), graph, repository.id, core.Settings().retrieval.minEdgeConfidence, folder / "repo" });
	const SeedSources seedSources{ search, graph, core.Files(), core.Symbols(), core.Settings().retrieval, nullptr };
	const auto seedFor = [&](const std::string& question)
	{
		return BuildContextSeed(seedSources, { repository.id, folder / "repo", question, {}, {} }).text;
	};

	std::string error;
	const std::vector<EvalCase> cases = ReadEvalCases(fixtures / "machine.eval.json", error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(cases.size(), 22u);
	std::vector<EvalOutcome> outcomes;
	for (const EvalCase& evalCase : cases)
	{
		outcomes.push_back(RunEvalCase(evalCase, registry, seedFor, ""));
		EXPECT_TRUE(!outcomes.back().command.ran || outcomes.back().command.Passed()) << "case " << evalCase.id;
		EXPECT_TRUE(!outcomes.back().seed.ran || outcomes.back().seed.Passed()) << "case " << evalCase.id;
	}
	if (::testing::Test::HasFailure())
		std::cout << EvalReport(cases, outcomes, "");
	core.Stop();
	std::filesystem::remove_all(folder);
}

// The Atlas reader opens the tree one node at a time: modules, a class's family and members, a function's
// code with the call sites that use it.
TEST(RedSquirrelFixtureEval, TheAtlasReaderOpensEachLevel)
{
	const std::filesystem::path fixtures = REDSQUIRREL_FIXTURES;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_atlas_tree";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	std::filesystem::copy(fixtures / "machine", folder / "repo", std::filesystem::copy_options::recursive);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("machine", ToUtf8(folder / "repo"));
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);
	const auto read = [&](const std::string& kind, const std::string& name)
	{
		return ReadAtlasNode(core.GetDatabase(), repository.id, folder / "repo", kind, name, 0.4);
	};
	const auto has = [](const std::vector<AtlasItem>& items, const std::string& name)
	{
		return std::any_of(items.begin(), items.end(), [&](const AtlasItem& item) { return item.name == name; });
	};

	const AtlasNode root = read("repository", "");
	EXPECT_TRUE(has(root.children, "Axis"));
	const AtlasNode module = read("module", "Axis");
	EXPECT_TRUE(has(module.children, "machine::AxisBase"));
	const AtlasNode axis = read("class", "machine::AxisBase");
	EXPECT_TRUE(has(axis.children, "machine::LinearAxis"));
	EXPECT_FALSE(has(axis.children, "machine::AxisBase::cmdTargetPos")) << "data members show under the functions using them";
	const AtlasNode homing = read("function", "machine::AxisBase::SetHomingIsDone");
	ASSERT_FALSE(homing.code.empty());
	EXPECT_NE(homing.code.front().find("SetHomingIsDone"), std::string::npos);
	ASSERT_FALSE(homing.usedBy.empty());
	EXPECT_TRUE(std::any_of(homing.usedBy.begin(), homing.usedBy.end(), [](const AtlasUse& use)
		{ return use.user == "machine::AxisBase::Reset" && !use.lines.empty(); }));
	const AtlasNode target = read("field", "machine::AxisBase::cmdTargetPos");
	EXPECT_FALSE(target.usedBy.empty());

	// The sequence of Init: it hands the worker over to its own thread, and what the worker runs stays in thread lanes.
	const Sequence init = BuildSequence(core.GetDatabase(), repository.id, "AxisBase::Init", 3, 0.4);
	ASSERT_TRUE(init.error.empty()) << init.error;
	ASSERT_GE(init.messages.size(), 3u);
	EXPECT_EQ(init.messages[0].target, "machine::AxisBase::WorkerThread");
	EXPECT_EQ(init.messages[0].how, "hands over");
	const auto laneName = [&](int lane) { return init.lanes[static_cast<std::size_t>(lane)].name; };
	EXPECT_EQ(laneName(init.messages[0].to), "machine::AxisBase (thread)");
	EXPECT_TRUE(std::any_of(init.messages.begin(), init.messages.end(), [&](const SequenceMessage& message)
		{ return message.how == "may run" && laneName(message.to) == "machine::LinearAxis (thread)"; }));
	EXPECT_NE(SequenceToMermaid(init).find("WorkerThread (hands over)"), std::string::npos);

	// The Atlas pages: answers in sentences, the noise left out.
	const auto page = [&](const std::string& kind, const std::string& name)
	{
		return ReadAtlasPage(core.GetDatabase(), repository.id, folder / "repo", kind, name, 0.4);
	};
	const auto says = [](const AtlasPage& read, const std::string& words)
	{
		return std::any_of(read.sentences.begin(), read.sentences.end(), [&](const std::string& sentence) { return sentence.find(words) != std::string::npos; });
	};
	const AtlasPage axisClass = page("symbol", "AxisBase");
	ASSERT_TRUE(axisClass.error.empty()) << axisClass.error;
	EXPECT_EQ(axisClass.kind, "class");
	EXPECT_TRUE(says(axisClass, "`LinearAxis`")) << axisClass.sentences.front();
	ASSERT_FALSE(axisClass.banners.empty());
	EXPECT_NE(axisClass.banners.front().text.find("WorkerThread"), std::string::npos);
	EXPECT_FALSE(axisClass.grid.rows.empty());
	// The search lists every match by kind instead of opening the first one.
	const AtlasPage found = page("find", "axis");
	ASSERT_TRUE(found.error.empty()) << found.error;
	EXPECT_EQ(found.kind, "find");
	const auto listed = [&found](const std::string& name)
	{
		return std::any_of(found.sections.begin(), found.sections.end(), [&](const AtlasSection& section)
			{ return std::any_of(section.rows.begin(), section.rows.end(), [&](const AtlasRow& row) { return row.name == name; }); });
	};
	EXPECT_TRUE(listed("machine::AxisBase"));
	EXPECT_TRUE(listed("machine::LinearAxis"));
	ASSERT_FALSE(found.sections.empty());
	EXPECT_EQ(found.sections.front().id, "find-classes");
	const AtlasPage homingPage = page("symbol", "machine::AxisBase::SetHomingIsDone");
	EXPECT_EQ(homingPage.kind, "function");
	EXPECT_TRUE(says(homingPage, "`AxisBase::Reset`"));
	EXPECT_FALSE(homingPage.code.empty());
	EXPECT_FALSE(homingPage.uses.empty());
	ASSERT_GE(homingPage.location.size(), 4u);
	EXPECT_EQ(homingPage.location[1].name, "Axis");
	const AtlasPage axisFile = page("file", "Axis/AxisBase.cpp");
	EXPECT_TRUE(says(axisFile, "Implements `AxisBase`")) << (axisFile.sentences.empty() ? axisFile.error : axisFile.sentences.front());
	EXPECT_FALSE(page("overview", "").sections.empty());
	const AtlasPage roundTrip = AtlasPageFromJson(AtlasPageToJson(axisClass));
	EXPECT_EQ(roundTrip.grid.rows, axisClass.grid.rows);
	EXPECT_EQ(roundTrip.sentences, axisClass.sentences);
	core.Stop();
}
