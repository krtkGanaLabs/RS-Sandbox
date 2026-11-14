#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

#include "RSCore.h"
#include "RedSquirrelAtlas.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSearch.h"

using namespace redsquirrel;

// The demo world's machine code base (tests/ui/fixtures/world_src) is indexed with the real indexer, and what the index
// says is compared with tests/golden/world_facts.json: facts a person read from the source by hand. A mismatch names the
// fact and shows the actual list, so it is either a wrong fact or a fault of the indexer.
namespace
{
	using Names = std::set<std::string>;

	std::string Join(const Names& names)
	{
		std::string text = "[";
		for (const std::string& name : names)
			text += (text.size() > 1 ? ", " : "") + name;
		return (text + "]");
	}

	Names ToSet(const nlohmann::json& list)
	{
		Names names;
		for (const nlohmann::json& item : list)
			names.insert(item.get<std::string>());
		return names;
	}

	class WorldFacts
	{
	public:
		int checked = 0;
		std::vector<std::string> mismatches;

		// One fact: the expected and the actual names must be the same set.
		void Compare(const std::string& fact, const Names& expected, const Names& actual)
		{
			++checked;
			if (expected == actual)
				return;
			Names missing;
			Names unexpected;
			std::set_difference(expected.begin(), expected.end(), actual.begin(), actual.end(), std::inserter(missing, missing.end()));
			std::set_difference(actual.begin(), actual.end(), expected.begin(), expected.end(), std::inserter(unexpected, unexpected.end()));
			mismatches.push_back(fact + "\n    expected " + Join(expected) + "\n    actual   " + Join(actual) +
				"\n    missing  " + Join(missing) + "\n    extra    " + Join(unexpected));
		}

		void CompareOneOf(const std::string& fact, const Names& acceptable, const std::string& actual)
		{
			++checked;
			if (acceptable.count(actual) == 0)
				mismatches.push_back(fact + "\n    expected one of " + Join(acceptable) + "\n    actual   " + (actual.empty() ? "(no hit)" : actual));
		}
	};

	Names RowNames(const std::vector<GraphRow>& rows)
	{
		Names names;
		for (const GraphRow& row : rows)
			names.insert(row.name);
		return names;
	}
}

TEST(RedSquirrelWorldFacts, TheIndexAgreesWithTheFactsReadFromTheSource)
{
	const std::filesystem::path factsFile = std::filesystem::path(REDSQUIRREL_WORLD_FACTS);
	std::ifstream factsStream(factsFile);
	ASSERT_TRUE(factsStream.good()) << factsFile.string();
	const nlohmann::json facts = nlohmann::json::parse(factsStream);

	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_world_facts";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);   // copy makes the last folder, not its parents
	std::filesystem::copy(REDSQUIRREL_WORLD_SRC, folder / "repo", std::filesystem::copy_options::recursive);

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("world", ToUtf8(folder / "repo"));
	const IndexRun run = IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, { true, 0 }, nullptr);
	ASSERT_EQ(run.status, IndexStatus::Completed);

	GraphQueries graph(core.GetDatabase(), core.Settings().retrieval.minEdgeConfidence);
	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	WorldFacts world;

	for (const nlohmann::json& fact : facts.at("calls"))
	{
		const std::string method = fact.at("method");
		world.Compare("callers of " + method, ToSet(fact.at("callers")), RowNames(graph.CallersOf(repository.id, method, 200)));
		world.Compare("callees of " + method, ToSet(fact.at("callees")), RowNames(graph.CalleesOf(repository.id, method, 200)));
	}

	for (const nlohmann::json& fact : facts.at("symbols"))
	{
		const std::string file = fact.at("file");
		Names classes;
		Names methods;
		Names fields;
		Names others;
		for (const GraphRow& row : graph.FileSymbols(repository.id, file, 500))
		{
			if (row.detail == "class" || row.detail == "struct")
				classes.insert(row.name);
			else if (row.detail == "method" || row.detail == "function")
				methods.insert(row.name);
			else if (row.detail == "field")
				fields.insert(row.name);
			else
				others.insert(row.detail + " " + row.name);
		}
		world.Compare("classes in " + file, ToSet(fact.at("classes")), classes);
		world.Compare("methods in " + file, ToSet(fact.at("methods")), methods);
		world.Compare("fields in " + file, ToSet(fact.at("fields")), fields);
		world.Compare("other symbols in " + file, {}, others);
	}

	for (const nlohmann::json& fact : facts.at("includes"))
	{
		const std::string file = fact.at("file");
		world.Compare("files included by " + file, ToSet(fact.at("includes")), RowNames(graph.IncludesOf(repository.id, file, 200)));
		if (fact.contains("includedBy"))
			world.Compare("files including " + file, ToSet(fact.at("includedBy")), RowNames(graph.IncludedBy(repository.id, file, 200)));
	}

	std::map<std::string, Names> modulesOfIndex;
	for (const FileRecord& file : core.Files().List(repository.id, "", 1000))
		modulesOfIndex[AtlasModuleOf(file.relPath)].insert(file.relPath);
	Names moduleNames;
	for (const auto& [name, files] : modulesOfIndex)
		moduleNames.insert(name);
	Names expectedModuleNames;
	for (const auto& [name, files] : facts.at("modules").items())
	{
		expectedModuleNames.insert(name);
		world.Compare("files of module " + name, ToSet(files), modulesOfIndex[name]);
	}
	world.Compare("module names", expectedModuleNames, moduleNames);

	for (const nlohmann::json& fact : facts.at("search"))
	{
		const std::string query = fact.at("query");
		const std::vector<SymbolHit> hits = search.Symbols(repository.id, query, 10);
		world.CompareOneOf("top file of the search \"" + query + "\"", ToSet(fact.at("topFileAnyOf")), hits.empty() ? "" : hits.front().relPath);
	}

	std::cout << "world facts: " << world.checked << " checked, " << world.mismatches.size() << " mismatched\n";
	for (const std::string& mismatch : world.mismatches)
		ADD_FAILURE() << mismatch;
	core.Stop();
	std::filesystem::remove_all(folder);
}
