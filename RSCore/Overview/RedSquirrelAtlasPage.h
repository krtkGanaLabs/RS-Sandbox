#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelAtlasTree.h"
#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// One line of a page that opens another page: a module, a file or a symbol.
	struct AtlasRow
	{
		std::string kind;     // module, file, symbol
		std::string name;     // what opens it: module name, path or qualified name
		std::string label;    // what is shown
		std::string detail;   // muted text after it: "3 calls · test"
		std::string tone;     // "" or "thread"
		std::string relPath;
		int line = 0;
		std::string meta{};     // a part's card: "595 files · library"
		std::string extra{};    // a part's card: its key classes, "A, B, C"
	};

	struct AtlasSection
	{
		std::string id;
		std::string title;
		std::string note;              // one muted sentence under the title
		std::vector<AtlasRow> rows;
		int hidden = 0;                // rows left out; the page says how many
		std::string hiddenNote;        // "8 small functions"
		int shown = -1;                // rows a screen shows before "Show all"; -1 all. The rows stay complete for
		                               // Copy for agent, exports and MCP: trimming is the view's business only.
	};

	struct AtlasBanner
	{
		std::string tone;     // thread, watch
		std::string label;
		std::string text;     // Markdown: `names` in code font
	};

	struct AtlasLayer
	{
		std::string label;
		std::vector<std::string> modules;
	};

	struct AtlasFamilyEntry
	{
		std::string name;
		int depth = 0;        // negative: a base; 0: the class; positive: derived
	};

	struct AtlasGrid
	{
		std::vector<std::string> columns;
		std::vector<std::vector<std::string>> rows;   // first cell is the row's name
		std::string note;
	};

	// A tile of the overview's module map (a module page has its own one): how big the part is and how often it changed
	// lately, so the map can size and tint it.
	struct AtlasModuleTile
	{
		std::string module;
		int files = 0;
		int classes = 0;
		int changes = 0;     // recent commits that touched it
		std::string role;    // library, program, tooling, tests
		std::vector<std::string> keyClasses;
	};
	struct AtlasCommit
	{
		std::string hash;
		std::string subject;
		std::string when;    // "2 h ago"
		std::vector<std::string> files;   // the first kAtlasCommitFiles
		int filesTotal = 0;               // all it changed (a first commit can change thousands)
	};
	// The history from git: the commits of the last eight weeks (at most kAtlasHistoryCommits; capped then, and the
	// counts read "at least"), and the newest few commits whatever their age. Empty when the folder is no clone.
	struct AtlasHistory
	{
		int commits = 0;                                     // commits read in the eight weeks
		bool capped = false;                                 // more commits than read: the counts are lower bounds
		int lastThirtyDays = 0;
		std::vector<int> weekly;                             // commits per week, the oldest of eight weeks first
		std::vector<std::pair<std::string, int>> hotFiles;   // churn x size: commits in the eight weeks weighed by log2(2 + lines), best first
		std::vector<int> hotLines;                           // lines of each hot file now, same order as hotFiles
		std::vector<AtlasCommit> recent;                     // newest first
	};
	inline constexpr int kAtlasHistoryCommits = 5000;
	inline constexpr int kAtlasCommitFiles = 20;

	// A page of the Atlas: an answer to one question about one thing, with the noise left out.
	struct AtlasPage
	{
		std::string kind;              // overview, module, file, class, function, field
		std::string name;
		std::string title;
		std::string subtitle;
		std::vector<AtlasRow> location;              // overview › module › file › class
		AtlasRow up;                                 // one step up the trail; kind empty when there is none
		AtlasRow previous;                           // the page before this one in reading order, same level
		AtlasRow next;                               // the page after it
		std::vector<std::string> sentences;          // Markdown
		std::vector<AtlasBanner> banners;
		std::vector<AtlasLayer> layers;              // overview: how the modules depend on each other
		std::string layersNote;
		std::vector<AtlasFamilyEntry> family;        // class
		AtlasGrid grid;                              // class: what each derived class overrides
		std::vector<AtlasSection> sections;
		std::string relPath;
		int line = 0;
		int codeFirstLine = 0;
		std::vector<std::string> code;               // function
		bool codeCut = false;
		std::vector<AtlasUse> uses;                  // function and field: each caller or user with its lines
		std::vector<AtlasModuleTile> moduleMap;      // overview: every part; module: its own tile
		AtlasHistory history;                        // overview: the repository's; module: its folder's
		int symbols = 0;                             // overview: every symbol the index holds (definitions)
		// overview: files per extension group (C++, headers, C, C#, Python, other), biggest first; zero groups left out
		std::vector<std::pair<std::string, int>> languageMix;
		// One-line notes of cards left out because they had nothing to show ("Nothing outside it calls into it.").
		std::vector<std::string> quiet;
		std::string error;
	};

	// What the repository is, in its overview page's own words: the title, the line under it and the first sentences.
	// For briefs read by someone, or some agent, who has never seen the code.
	std::string RepositoryAbout(Database& database, const std::string& repositoryId, const std::filesystem::path& root);

	// kind: overview, module (by name), file (by path) or symbol (a qualified or short name).
	// withHistory false skips git (the overview's and a module's history): for callers that must answer quickly.
	AtlasPage ReadAtlasPage(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& kind, const std::string& name, double minConfidence, bool withHistory = true);

	// The short name of a class among others: its last part, or its last two when another one shares it
	// (two input_decision classes in different models read "clef::input_decision" and "decision2::input_decision").
	std::string DistinctShortName(const std::string& name, const std::vector<std::string>& among);

	Json AtlasPageToJson(const AtlasPage& page);
	AtlasPage AtlasPageFromJson(const Json& json);
}
