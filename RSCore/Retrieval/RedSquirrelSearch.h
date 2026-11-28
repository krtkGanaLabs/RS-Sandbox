#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelFileStore.h"
#include "RedSquirrelSymbolStore.h"

namespace redsquirrel
{
	struct SymbolHit
	{
		SymbolRecord symbol;
		std::string relPath;
		double score = 0.0;
	};

	struct DocumentHit
	{
		std::string relPath;
		std::string heading;
		int startLine = 0;
		int endLine = 0;
		std::string body;
		double score = 0.0;
	};

	struct GrepMatch
	{
		std::string relPath;
		int line = 0;
		std::string snippet;   // numbered lines around the match, the match marked with ">"
	};

	struct GrepResult
	{
		std::vector<GrepMatch> matches;
		int filesSearched = 0;
		bool truncated = false;   // stopped at the match limit or the time limit
		bool refused = false;     // the pattern was not run at all (too long, or a shape that can take exponential time): patternNote says why
		std::string patternNote;  // the pattern was not an expression this search reads; it searched for the text as written
	};

	struct GrepRequest
	{
		std::string pattern;              // a regular expression; taken literally when it is not a valid one
		std::vector<std::string> paths;   // repository-relative; empty means every indexed file
		int contextLines = 2;
		int maxMatches = 30;
		int maxPerFile = 0;            // 0: no limit; later matches in a busy file are left out so more files are shown
		bool ignoreCase = true;
		double timeLimitSeconds = 3.0;
	};

	// The words of a question as search terms: letters, digits and underscores, longer than two
	// characters, lower case, at most twelve.
	std::vector<std::string> QueryTerms(const std::string& text);

	// Search over the index. No embeddings: symbol names plus the call graph answer most questions an
	// engineer asks about their own code, with one less model and one less index to keep in sync.
	class CodeSearch
	{
	public:
		CodeSearch(Database& database, FileStore& files, SymbolStore& symbols) : database(database), files(files), symbols(symbols) {}

		// Names and signatures, ranked so the symbol the question names beats generic prefix matches.
		std::vector<SymbolHit> Symbols(const std::string& repositoryId, const std::string& query, int limit = 25);
		// The one symbol a question names best, for callers that need a single answer.
		SymbolHit BestSymbol(const std::string& repositoryId, const std::string& query);
		std::vector<SymbolRecord> Exact(const std::string& repositoryId, const std::string& name);
		std::vector<DocumentHit> Documents(const std::string& repositoryId, const std::string& query, int limit = 6);
		// Reads files from disk inside the repository root only; snippets, not whole files.
		GrepResult Grep(const std::string& repositoryId, const std::filesystem::path& root, const GrepRequest& request);

	private:
		Database& database;
		FileStore& files;
		SymbolStore& symbols;
	};
}
