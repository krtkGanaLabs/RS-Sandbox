#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace redsquirrel
{
	class TaskHub;
}

// Plain text and regular-expression search over the real files of a folder. Next to the knowledge graph (which answers
// "what is this symbol"), this answers "where does this text occur": string literals, log texts, setting keys, comments,
// CMake, XML, JSON, scripts, code the index has not seen yet. Ask, local agent jobs, API jobs and MCP clients all use it
// (agent tool code.grep, flow node Code/Grep). The namespace is `grep` because redsquirrel::CodeSearch is the index search.
// See docs/plans/codesearch.md.
namespace redsquirrel::grep
{
	// "" when `pattern` is a regular expression the guarded engine accepts: not too long, no back references, no repeated group that repeats inside
	// (std::regex backtracks, so those shapes can take exponential time). Everything that runs a pattern of a caller's against text should ask this first.
	std::string RegexRefusal(const std::string& pattern);

	struct SearchQuery
	{
		std::string pattern;
		bool regex = false;
		bool caseSensitive = false;
		bool wholeWord = false;
		std::vector<std::string> includeGlobs;   // relative to the root, "/" separated; "*.cpp" matches the name anywhere, "src/**" the path
		std::vector<std::string> excludeGlobs;
		std::size_t maxHits = 200;
		std::size_t maxBytes = 256 * 1024;       // the text of the returned hits, context included
		std::size_t contextLines = 2;
		std::chrono::milliseconds timeout{ 5000 };
		// Not in the original contract:
		std::vector<std::string> focusSymbols;   // hits inside one of these symbols come first (needs an enclosing-symbol resolver)
		std::function<std::string(const std::string& path, int line)> resolveSymbol;   // this search only; else the CodeSearch's own
		bool parallel = true;                    // false: one job walks all files (same result, for tests and measuring)
		bool useTrigram = true;                  // literal patterns skip files the trigram filter rules out
	};

	struct SearchHit
	{
		std::string path;   // relative to the root, "/" separated
		int line = 0;       // 1-based
		int column = 0;     // 1-based byte column of the match
		std::string text;   // the line, cut to about 400 bytes around the match
		std::vector<std::string> before;
		std::vector<std::string> after;
		std::string enclosingSymbol;
		int rank = 0;       // 3 exact case and whole word ... 0 neither
		bool inFocus = false;
	};

	struct SearchResult
	{
		std::vector<SearchHit> hits;
		std::size_t filesSearched = 0;
		std::size_t filesSkipped = 0;   // binary, too large, unreadable, links
		bool truncated = false;
		bool timedOut = false;
		bool cancelled = false;
		std::string error;
		// Not in the original contract:
		std::size_t totalHits = 0;      // found before maxHits and maxBytes cut the list
		std::size_t omittedHits = 0;
		std::size_t omittedFiles = 0;   // files the omitted hits are in
		std::size_t trigramSkipped = 0; // files the trigram filter ruled out (counted in filesSearched too)
		long long elapsedMs = 0;
	};

	class TrigramIndex;
	struct SearchShared;

	// One per root. Search never blocks the caller: the file list, the scanning (chunks of files) and the ranking run on
	// the TaskHub pool. Cancel and the deadline are looked at between files and every few hundred lines.
	class CodeSearch
	{
	public:
		explicit CodeSearch(std::filesystem::path root, TaskHub* hub = nullptr);   // hub null: TaskHub::Instance()

		// cancel must stay alive until the future is ready.
		std::future<SearchResult> Search(SearchQuery query, const std::atomic<bool>* cancel = nullptr);
		// Search and wait. Not for the UI thread (AssertNotUiThread("file")). Safe on a pool worker (the wait is parked).
		SearchResult SearchAndWait(SearchQuery query, const std::atomic<bool>* cancel = nullptr);

		// Names the symbol that holds a line. Set by the caller that has the index; CodeSearch itself touches no database.
		// Called from pool threads, so it must be thread-safe.
		void SetEnclosingResolver(std::function<std::string(const std::string& path, int line)> resolver);
		void InvalidateFileList();
		TrigramIndex& Trigrams();
		const std::filesystem::path& Root() const;

	private:
		std::shared_ptr<SearchShared> shared;
	};

	// The one CodeSearch of a root (same folder, same object), so the file list cache and the trigram filter are shared.
	CodeSearch& CodeSearchFor(const std::filesystem::path& root);

	// "src/**/*.cpp" style match of a "/" separated relative path (see the plan for the rules). Exposed for tests.
	bool GlobMatch(const std::string& pattern, const std::string& path);

	// "path:line: text" per hit, grouped by file, "  in <symbol>" when known, context as "path-line- text". Ends with
	// "... N more hits in M files" when hits did not fit in maxBytes or were cut by maxHits.
	std::string RenderSearchResult(const SearchResult& result, std::size_t maxBytes, bool withContext);
}
