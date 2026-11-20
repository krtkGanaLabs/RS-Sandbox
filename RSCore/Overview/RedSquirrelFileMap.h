#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// One function under "Inside": its name, what it is for in a few words, and how deep it sits under the one above.
	struct FileMapRow
	{
		std::string name;          // qualified
		int depth = 0;             // 1: run by the row above it (main work only)
		std::string detail;        // "called from llama_context and 5 more", or the author's comment
		bool thread = false;       // runs on another thread, or hands work to one
		int callers = 0;           // distinct calling functions, anywhere
		int calls = 0;             // distinct functions it calls
		std::string comment;       // the author's comment on it, when there is one
		std::vector<std::string> calledFrom;   // callers in other files, the busiest first (a few)
		std::vector<std::string> runs;         // what it calls inside this file (a few)
	};

	// The functions of one role: main work, setup and teardown, checks, threads, helpers, debug output, small ones.
	struct FileMapGroup
	{
		std::string id;            // main, setup, thread, check, helper, debug, small
		std::string title;
		std::string note;          // one muted line under the title
		std::vector<FileMapRow> rows;
		bool folded = false;       // shown as one "Show N small functions" row
	};

	// What a file is for, read from the index: who calls into it and its functions grouped by role, the main work first in
	// reading order (each function other files call, with what it runs under it).
	struct FileMap
	{
		int functions = 0;
		int callingFunctions = 0;   // functions in other files that call into this one
		int callingFiles = 0;
		std::string headline;       // the file's opening comment, when it has one
		std::vector<FileMapGroup> groups;
	};

	struct SymbolDescription;
	// `described` (from DescribeFile) gives each function the author's comment, when it has one.
	FileMap BuildFileMap(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& relPath,
		double minConfidence, const std::vector<SymbolDescription>& described);

	// The ways to reach a function: chains of callers from one that nothing calls (main, a test, a public API) down
	// to it, the most direct first and tests last.
	struct CallerPath
	{
		std::vector<std::string> names;   // the top first, the function last
		bool test = false;                // starts in a test
		bool cut = false;                 // longer than shown: the top is not where it starts
	};

	struct CallerPaths
	{
		std::vector<CallerPath> paths;
		int more = 0;                     // found but not shown
	};

	CallerPaths FindCallerPaths(Database& database, const std::string& repositoryId, const std::string& qualifiedName, double minConfidence,
		std::size_t most = 5, std::size_t deepest = 6);

	// The file explained in sentences, from its map: the opening comment, then each job with its functions, what
	// their comments say, who calls them and what they run here. Plain Markdown, written without a model, for the
	// summary page, Copy for agent and exports.
	std::string FileStoryMarkdown(const FileMap& map, const std::string& relPath);

	struct AtlasPage;

	// The top of a file's Summary, readable at a glance: one line on what the file is for and at most kFileDigestPoints short
	// points (main types, main functions, who uses it, risks). Only what the index and the file's own comments say; nothing
	// is made up. The full lists stay in the map and the page, for the view's "Show all" and for Copy to agent.
	inline constexpr std::size_t kFileDigestPoints = 5;
	struct FileDigest
	{
		std::string purpose;                // one line
		std::vector<std::string> points;    // Markdown, `names` in code font
	};
	FileDigest BuildFileDigest(const FileMap& map, const AtlasPage& page);

	Json FileMapToJson(const FileMap& map);
	FileMap FileMapFromJson(const Json& json);
	Json CallerPathsToJson(const CallerPaths& paths);
	CallerPaths CallerPathsFromJson(const Json& json);
}
