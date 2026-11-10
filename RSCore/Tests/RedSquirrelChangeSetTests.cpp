#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>

#include "RSCore.h"
#include "RedSquirrelChangeSet.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	void Git(const std::filesystem::path& root, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, root);
		ASSERT_TRUE(result.Succeeded()) << result.errors;
	}

	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	const ChangedSymbol* Find(const std::vector<ChangedSymbol>& symbols, const std::string& qualifiedName)
	{
		const auto found = std::find_if(symbols.begin(), symbols.end(), [&](const ChangedSymbol& symbol) { return symbol.qualifiedName == qualifiedName; });
		return (found == symbols.end() ? nullptr : &*found);
	}

	bool HasCheck(const ChangeSet& changeSet, const std::string& tone, const std::string& text)
	{
		return std::any_of(changeSet.checks.begin(), changeSet.checks.end(),
			[&](const ChangeSetCheck& check) { return check.tone == tone && check.text.find(text) != std::string::npos; });
	}
}

TEST(RedSquirrelChangeSet, ComparesSymbolsNotLines)
{
	const std::string base =
		"void Move(int target)\n{\n\tgo(target);\n}\n\n"
		"void Park(int where)\n{\n\tMove(where);\n}\n\n"
		"void Old()\n{\n}\n\n"
		"void Same()\n{\n\tquiet();\n}\n";
	const std::string head =
		"// a comment moves everything down\n\n"
		"void Same()\n{\n        quiet();\n}\n\n"   // moved and re-indented: no change
		"void Move(int target)\n{\n\tClamp(target);\n\tgo(target);\n}\n\n"
		"void Park(int where, int speed)\n{\n\tMove(where);\n}\n\n"
		"void Fresh()\n{\n}\n";

	const std::vector<ChangedSymbol> changes = CompareParsedFiles("motion/Axis.cpp", base, head);
	ASSERT_EQ(changes.size(), 4u);
	ASSERT_NE(Find(changes, "Move"), nullptr);
	EXPECT_EQ(Find(changes, "Move")->change, SymbolChange::BodyChanged);
	ASSERT_NE(Find(changes, "Park"), nullptr);
	EXPECT_EQ(Find(changes, "Park")->change, SymbolChange::SignatureChanged);
	EXPECT_NE(Find(changes, "Park")->headSignature.find("speed"), std::string::npos);
	EXPECT_EQ(Find(changes, "Old")->change, SymbolChange::Removed);
	EXPECT_EQ(Find(changes, "Fresh")->change, SymbolChange::Added);
	EXPECT_EQ(Find(changes, "Same"), nullptr);
}

TEST(RedSquirrelChangeSet, OverloadsStayApartAndBasesAreCompared)
{
	const std::string base =
		"class Axis : public Device\n{\npublic:\n\tint speed;\n};\n\n"
		"void Log(int value)\n{\n}\n\nvoid Log(const char* text)\n{\n}\n";
	const std::string head =
		"class Axis : public Device, public Observer\n{\npublic:\n\tdouble speed;\n};\n\n"
		"void Log(int value)\n{\n}\n\nvoid Log(const char* text)\n{\n\tflush();\n}\n\nvoid Log(double value)\n{\n}\n";

	const std::vector<ChangedSymbol> changes = CompareParsedFiles("Axis.h", base, head);
	const ChangedSymbol* axis = Find(changes, "Axis");
	ASSERT_NE(axis, nullptr);
	EXPECT_EQ(axis->change, SymbolChange::BasesChanged);
	EXPECT_EQ(axis->headBases.size(), 2u);

	int logChanges = 0;
	for (const ChangedSymbol& symbol : changes)
	{
		if (symbol.qualifiedName == "Log")
		{
			++logChanges;
			EXPECT_TRUE(symbol.change == SymbolChange::BodyChanged || symbol.change == SymbolChange::Added) << SymbolChangeName(symbol.change);
		}
	}
	EXPECT_EQ(logChanges, 2) << "the text overload changed, the double overload is new, the int one is untouched";

	EXPECT_EQ(Find(changes, "Axis::speed"), nullptr) << "a data member is not a change of its own";
}

TEST(RedSquirrelChangeSet, ADeclarationThatChangesWithoutItsDefinitionIsReported)
{
	const std::string base =
		"class Axis\n{\npublic:\n"
		"\tvirtual void Move(int target);\n"
		"\tint Speed();\n"
		"\tvoid Park(int where = 0);\n"
		"\tstatic void Reset();\n"
		"\tint Ready() const;\n"
		"\tvoid Log(int value);\n"
		"\tvoid Log(const char* text);\n"
		"\tvoid Same(int value);\n"
		"};\n\n"
		"void Free(int value);\n"
		"void Free(int value)\n{\n}\n";
	const std::string head =
		"class Axis\n{\npublic:\n"
		"\tvoid Move(int target) override;\n"
		"\tint Speed() const;\n"
		"\tvoid Park(int where = 5);\n"
		"\tvoid Reset();\n"
		"\tlong Ready() const;\n"
		"\tvoid Log(int value) noexcept;\n"
		"\tvoid Log(const char* text);\n"
		"\tvoid   Same(int value);\n"   // spacing only: no change
		"};\n\n"
		"void Free(int value, int speed);\n"
		"void Free(int value, int speed)\n{\n}\n";

	const std::vector<ChangedSymbol> changes = CompareParsedFiles("Axis.h", base, head);
	const auto detailOf = [&](const std::string& qualifiedName) {
		const ChangedSymbol* symbol = Find(changes, qualifiedName);
		EXPECT_NE(symbol, nullptr) << qualifiedName;
		if (symbol == nullptr)
		{
			return std::string();
		}
		EXPECT_EQ(symbol->change, SymbolChange::DeclarationChanged) << qualifiedName;
		return symbol->detail;
	};
	EXPECT_NE(detailOf("Axis::Move").find("`override` added"), std::string::npos);
	EXPECT_NE(detailOf("Axis::Move").find("`virtual` removed"), std::string::npos);
	EXPECT_EQ(detailOf("Axis::Speed"), "`const` added");
	EXPECT_EQ(detailOf("Axis::Park"), "default argument changed");
	EXPECT_EQ(detailOf("Axis::Reset"), "`static` removed");
	EXPECT_EQ(detailOf("Axis::Ready"), "return type `int` to `long`");
	EXPECT_EQ(detailOf("Axis::Log"), "`noexcept` added") << "only the overload that changed";
	EXPECT_EQ(Find(changes, "Axis::Same"), nullptr);

	const ChangedSymbol* free = Find(changes, "Free");
	ASSERT_NE(free, nullptr);
	EXPECT_EQ(free->change, SymbolChange::SignatureChanged) << "the definition says it; the prototype is not reported twice";
	EXPECT_EQ(std::count_if(changes.begin(), changes.end(), [](const ChangedSymbol& symbol) { return symbol.qualifiedName == "Free"; }), 1);
}

TEST(RedSquirrelChangeSet, ABranchBecomesSymbolsWithWhatTheyReach)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_changeset";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	const std::string classes =
		"class AxisBase\n{\npublic:\n\tvirtual void Move(int target);\n};\n\n"
		"class LinearAxis : public AxisBase\n{\npublic:\n\tvoid Move(int target) override;\n};\n";
	Write(repo / "motion" / "Axis.h", classes);
	Write(repo / "motion" / "Axis.cpp",
		"#include \"Axis.h\"\n\nvoid AxisBase::Move(int target)\n{\n}\n\nvoid LinearAxis::Move(int target)\n{\n}\n\n"
		"void Home()\n{\n\tAxisBase axis;\n\taxis.Move(0);\n}\n\n"
		"void Park(int where)\n{\n\tHome();\n}\n\n"
		"void Shutdown()\n{\n\tPark(1);\n}\n\n"
		"void Old()\n{\n}\n");
	Write(repo / "tests" / "AxisTest.cpp", "void HomeTest()\n{\n\tHome();\n}\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Write(repo / "motion" / "Axis.cpp",
		"#include \"Axis.h\"\n\nvoid AxisBase::Move(int target)\n{\n\tClamp(target);\n}\n\nvoid LinearAxis::Move(int target)\n{\n}\n\n"
		"void Home()\n{\n\tAxisBase axis;\n\taxis.Move(0);\n}\n\n"
		"void Park(int where, int speed)\n{\n\tCREATE_THREAD(parker, Home);\n}\n\n"
		"void Shutdown()\n{\n\tPark(1);\n}\n");
	Git(repo, { "commit", "-q", "-am", "feat(motion): park with a speed" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);

		const ChangeSet changeSet = BuildChangeSet(core.GetDatabase(), repository.id, repo, "main", "feature");
		ASSERT_EQ(changeSet.error, "");
		EXPECT_EQ(changeSet.files, std::vector<std::string>{ "motion/Axis.cpp" });

		const ChangedSymbol* move = Find(changeSet.symbols, "AxisBase::Move");
		ASSERT_NE(move, nullptr);
		EXPECT_EQ(move->change, SymbolChange::BodyChanged);
		EXPECT_NE(std::find(move->overrides.begin(), move->overrides.end(), "LinearAxis::Move"), move->overrides.end());

		const ChangedSymbol* park = Find(changeSet.symbols, "Park");
		ASSERT_NE(park, nullptr);
		EXPECT_EQ(park->change, SymbolChange::SignatureChanged);
		ASSERT_FALSE(park->callers.empty());
		EXPECT_EQ(park->callers[0].name, "Shutdown");
		EXPECT_EQ(park->handsToThreads, std::vector<std::string>{ "Home" });

		ASSERT_NE(Find(changeSet.symbols, "Old"), nullptr);
		EXPECT_EQ(Find(changeSet.symbols, "Old")->change, SymbolChange::Removed);
		EXPECT_EQ(Find(changeSet.symbols, "Home"), nullptr) << "unchanged";

		EXPECT_TRUE(HasCheck(changeSet, "watch", "`Park` changed its signature; 1 callers are outside this change: `Shutdown`"));
		EXPECT_TRUE(HasCheck(changeSet, "info", "`AxisBase::Move` is overridden in `LinearAxis::Move`"));
		EXPECT_TRUE(HasCheck(changeSet, "thread", "`Park` hands `Home`"));

		const std::string markdown = ChangeSetToMarkdown(changeSet);
		EXPECT_NE(markdown.find("| signature changed | `Park` function |"), std::string::npos) << markdown;
		EXPECT_NE(markdown.find("+ void Park(int where, int speed)"), std::string::npos) << markdown;

		const Json json = ChangeSetToJson(changeSet);
		EXPECT_EQ(json["format"], "rs-changeset/1");
		EXPECT_EQ(json["symbols"].size(), changeSet.symbols.size());

		EXPECT_NE(BuildChangeSet(core.GetDatabase(), repository.id, repo, "--upload-pack=x").error, "");
		EXPECT_NE(BuildChangeSet(core.GetDatabase(), repository.id, repo, "no-such-branch").error, "");

		std::cout << markdown;
	}
	RSCore::Instance().Stop();
}

TEST(RedSquirrelChangeSet, AHeaderOnlyChangeOnABranchGetsItsCallersChecked)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_changeset_declaration";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "motion" / "Park.h", "void Park(int where);\nvoid Home();\n");
	Write(repo / "motion" / "Park.cpp", "#include \"Park.h\"\n\nvoid Park(int where)\n{\n}\n\nvoid Home()\n{\n}\n");
	Write(repo / "motion" / "Shutdown.cpp", "#include \"Park.h\"\n\nvoid Shutdown()\n{\n\tPark(1);\n}\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Write(repo / "motion" / "Park.h", "void Park(int where = 0);\nvoid Home(int speed);\n");
	Write(repo / "motion" / "Park.cpp", "#include \"Park.h\"\n\nvoid Park(int where)\n{\n}\n\nvoid Home(int speed)\n{\n}\n");
	Git(repo, { "commit", "-q", "-am", "feat(motion): park home by default" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("declaration", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);

		const ChangeSet changeSet = BuildChangeSet(core.GetDatabase(), repository.id, repo, "main", "feature");
		ASSERT_EQ(changeSet.error, "");
		const ChangedSymbol* park = Find(changeSet.symbols, "Park");
		ASSERT_NE(park, nullptr) << ChangeSetToMarkdown(changeSet);
		EXPECT_EQ(park->change, SymbolChange::DeclarationChanged);
		EXPECT_EQ(park->relPath, "motion/Park.h");
		EXPECT_EQ(park->detail, "default argument changed");
		EXPECT_TRUE(HasCheck(changeSet, "watch", "`Park` changed its declaration (default argument changed); 1 callers outside this change: `Shutdown`"))
			<< ChangeSetToMarkdown(changeSet);

		const auto homeChanges = std::count_if(changeSet.symbols.begin(), changeSet.symbols.end(),
			[](const ChangedSymbol& symbol) { return symbol.qualifiedName == "Home"; });
		EXPECT_EQ(homeChanges, 1) << "the definition's new parameters say it; the header's prototype is not repeated";
		EXPECT_EQ(Find(changeSet.symbols, "Home")->change, SymbolChange::SignatureChanged);

		const std::string markdown = ChangeSetToMarkdown(changeSet);
		EXPECT_NE(markdown.find("| declaration changed (default argument changed) | `Park` function |"), std::string::npos) << markdown;
		EXPECT_NE(markdown.find("+ void Park(int where = 0);"), std::string::npos) << markdown;
		bool jsonHasDetail = false;
		const Json json = ChangeSetToJson(changeSet);   // the range must outlive the loop
		for (const Json& symbol : json["symbols"])
		{
			jsonHasDetail = jsonHasDetail || (symbol["change"] == "declaration changed" && symbol["detail"] == "default argument changed");
		}
		EXPECT_TRUE(jsonHasDetail);
		EXPECT_TRUE(changeSet.headCheckedOut);
		EXPECT_EQ(markdown.find("is not checked out"), std::string::npos);

		// Reviewing the branch from main: said on the change set, and the renamed symbol's callers are marked.
		Git(repo, { "switch", "-q", "main" });
		const ChangeSet fromMain = BuildChangeSet(core.GetDatabase(), repository.id, repo, "main", "feature");
		EXPECT_FALSE(fromMain.headCheckedOut);
		const std::string fromMainMarkdown = ChangeSetToMarkdown(fromMain);
		EXPECT_NE(fromMainMarkdown.find("is not checked out"), std::string::npos) << fromMainMarkdown;
		EXPECT_NE(fromMainMarkdown.find("(from the checked-out tree)"), std::string::npos) << fromMainMarkdown;
		const Json fromMainJson = ChangeSetToJson(fromMain);
		EXPECT_EQ(fromMainJson["headCheckedOut"], false);
	}
	RSCore::Instance().Stop();
}

TEST(RedSquirrelChangeSet, TheSectionForABiggerPageMovesHeadingsDownAndIsCutWithANote)
{
	using namespace redsquirrel;
	ChangeSet changeSet;
	changeSet.base = "master";
	changeSet.mergeBase = "abc1234";
	changeSet.head = "def5678";
	EXPECT_EQ(ChangeSetSection(changeSet, 10000), "");   // nothing changed: nothing to add

	ChangedSymbol symbol;
	symbol.qualifiedName = "Axis::Home";
	symbol.name = "Home";
	symbol.kind = "method";
	symbol.relPath = "motion/Axis.cpp";
	symbol.headLine = 12;
	changeSet.symbols.push_back(symbol);
	const std::string section = ChangeSetSection(changeSet, 10000);
	EXPECT_EQ(section.rfind("## Change set: master", 0), 0u);
	EXPECT_NE(section.find("Axis::Home"), std::string::npos);

	const std::string cut = ChangeSetSection(changeSet, 40);
	EXPECT_LE(cut.size(), 40u + 80u);
	EXPECT_NE(cut.find("run `change_set`"), std::string::npos);
}
