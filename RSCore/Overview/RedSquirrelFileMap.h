#pragma once

#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// One box of a job's row: a function of the file, or where the row leaves the file.
	struct FileMapBox
	{
		std::string name;        // qualified name; empty for a box outside the file
		std::string label;       // short: "load_backend", "ggml-backend.cpp · ggml_backend_dev_init"
		bool entry = false;      // called from other files
		bool shownBefore = false;// drawn in an earlier row; shown again only as a pointer
		bool outside = false;    // leaves the file
	};

	// One job: functions of the file that call each other, from the ones other files call to what they end up running.
	struct FileMapJob
	{
		std::string name;                              // the word their names share: "load", "dev"
		int functions = 0;
		std::vector<std::string> callersIn;            // who calls in from other files, the busiest first
		int moreCallers = 0;
		std::vector<std::vector<FileMapBox>> columns;  // left to right; one column may stack several boxes
		bool shared = false;                           // the helpers most jobs use
	};

	struct FileMapFunction
	{
		std::string name;
		std::string job;
		int callers = 0;          // distinct calling functions, anywhere
		int callersOutside = 0;   // of them, in other files
		int calls = 0;            // distinct functions it calls
	};

	// The file as a picture: its jobs, who calls into each, and where each goes out. From the index alone.
	struct FileMap
	{
		int functions = 0;
		int callingFunctions = 0;   // functions in other files that call into this one
		int callingFiles = 0;
		std::vector<FileMapJob> jobs;
		std::vector<FileMapFunction> byFunction;   // in the order of the jobs
	};

	FileMap BuildFileMap(Database& database, const std::string& repositoryId, const std::string& relPath, double minConfidence);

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

	Json FileMapToJson(const FileMap& map);
	FileMap FileMapFromJson(const Json& json);
	Json CallerPathsToJson(const CallerPaths& paths);
	CallerPaths CallerPathsFromJson(const Json& json);
}
