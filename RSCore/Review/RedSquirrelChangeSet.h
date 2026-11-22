#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	class GitRunCache;

	// A change as symbols, not lines: both sides of every changed C++ file are parsed (no index writes),
	// matched symbol by symbol, and each change gets what it reaches in the index: callers, caller paths
	// up to the tests, the class family and thread hand-overs. One construct for the PR review and the
	// test side bar; built without a model.
	// DeclarationChanged: a prototype changed while its definition did not (a default argument, const, virtual,
	// override, noexcept, static, explicit, a return or parameter type in the header).
	enum class SymbolChange { Added, Removed, BodyChanged, SignatureChanged, BasesChanged, DeclarationChanged };
	const char* SymbolChangeName(SymbolChange change);   // "added", "removed", ...

	struct ImpactCaller
	{
		std::string name;
		std::string relPath;
		int line = 0;
		bool changedToo = false;   // the caller is part of the same change
	};

	struct ChangedSymbol
	{
		std::string qualifiedName;
		std::string name;
		std::string kind;          // function, method, class, struct, field
		SymbolChange change = SymbolChange::BodyChanged;
		std::string relPath;       // head side, or base side for a removed symbol
		int baseLine = 0;          // 0 when not on that side
		int headLine = 0;
		std::string baseSignature;
		std::string headSignature;
		std::vector<std::string> baseBases;   // classes: what it derives from, each side
		std::vector<std::string> headBases;
		std::string detail;        // declaration changed: what changed, "`const` added"

		// What it reaches, from the index of the checked-out tree.
		std::vector<ImpactCaller> callers;
		CallerPaths callerPaths;
		std::vector<std::string> testsReaching;   // tests at the top of a caller path
		std::vector<std::string> derived;         // classes built on it (for a method: on its class)
		std::vector<std::string> overrides;       // methods of the same name in derived classes
		std::vector<std::string> handsToThreads;  // functions its head body hands to another thread
	};

	struct ChangeSetCheck
	{
		std::string tone;    // watch, thread, info
		std::string text;    // Markdown, `names` in code font
		std::string qualifiedName;
	};

	struct ChangeSet
	{
		std::string base;        // as asked
		std::string mergeBase;   // short commit
		std::string head;        // short commit
		std::string checkedOut;  // short commit of the working tree, which the index describes
		bool headCheckedOut = true;   // false: callers of removed and renamed symbols are the checked-out tree's, not the head's
		std::vector<ChangedSymbol> symbols;
		std::vector<ChangeSetCheck> checks;
		std::vector<std::string> files;          // changed C++ files that were compared
		std::vector<std::string> unparsedFiles;  // could not be read at one side
		std::string error;
	};

	struct ChangeSetOptions
	{
		int callersPerSymbol = 12;
		std::size_t callerPaths = 5;
		std::size_t callerPathDepth = 6;
		double minConfidence = 0.4;
		GitRunCache* gitCache = nullptr;   // one run's answers: what the review already asked git is not asked again
	};

	// From the merge base with `base` to `head`; neither needs to be checked out. Callers and the class
	// family come from the index, which describes the checked-out tree. Blocks on git; call it off the UI thread.
	ChangeSet BuildChangeSet(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& base, const std::string& head = "HEAD", const ChangeSetOptions& options = {});

	// Matches the two parses of one file into changes. Exposed for tests; no git, no index.
	std::vector<ChangedSymbol> CompareParsedFiles(const std::string& relPath, const std::string& baseSource, const std::string& headSource);

	// The test side bar: each test with the changed symbols it reaches, tests reaching the most first.
	struct TestReach
	{
		std::string test;
		std::vector<std::string> symbols;
	};
	std::vector<TestReach> TestsForChange(const ChangeSet& changeSet);

	std::string ChangeSetToMarkdown(const ChangeSet& changeSet);
	Json ChangeSetToJson(const ChangeSet& changeSet);

	// The change set as sections for a bigger page (the review file, Copy for agent): headings one level down,
	// cut at a line before `limit` characters with a note saying so. Empty when the change set has nothing to say.
	std::string ChangeSetSection(const ChangeSet& changeSet, std::size_t limit);
}
