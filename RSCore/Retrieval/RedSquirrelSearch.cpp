#include "RedSquirrelSearch.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <fstream>
#include <regex>
#include <set>
#include <unordered_map>

#include "RedSquirrelCodeSearch.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kCandidateFloor = 200;
		constexpr std::uintmax_t kMaxGrepFileBytes = 2'000'000;
		constexpr std::size_t kGrepTestedLineBytes = 1500;    // std::regex recurses per character and is quadratic: a longer line is tested on its first 1500 bytes
		constexpr std::size_t kGrepShownLineBytes = 400;      // a matching line is shown cut at this many bytes
		constexpr double kGrepMostSeconds = 10.0;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}

		std::string FtsQuery(const std::vector<std::string>& terms, const char* joiner)
		{
			std::string query;
			for (const std::string& term : terms)
				query += (query.empty() ? "" : joiner) + ("\"" + term + "\"*");
			return query;
		}

		std::vector<std::string> NameParts(const std::string& qualifiedName)
		{
			std::vector<std::string> parts;
			std::string current;
			for (const char character : qualifiedName)
			{
				if (std::isalnum(static_cast<unsigned char>(character)) || character == '_')
					current.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
				else if (!current.empty())
					parts.push_back(std::move(current)), current.clear();
			}
			if (!current.empty())
				parts.push_back(std::move(current));
			return parts;
		}

		// FTS sees "IMGUI_API" as matching "ImGui" and ranks generic helpers above ImGui::Begin; the shape
		// of the qualified name puts the intended symbol first, with bm25 as the tie break.
		double Relevance(const SymbolRecord& symbol, const std::vector<std::string>& terms, double ftsScore)
		{
			const std::vector<std::string> parts = NameParts(symbol.qualifiedName);
			const std::set<std::string> unique(terms.begin(), terms.end());
			const auto inParts = [&](const std::string& term) { return std::find(parts.begin(), parts.end(), term) != parts.end(); };
			int exactParts = 0;
			int prefixParts = 0;
			for (const std::string& term : unique)
			{
				if (inParts(term))
					++exactParts;
				else if (std::any_of(parts.begin(), parts.end(), [&](const std::string& part) { return part.rfind(term, 0) == 0; }))
					++prefixParts;
			}
			std::string matchedPath;
			for (const std::string& term : terms)
				if (inParts(term))
					matchedPath += (matchedPath.empty() ? "" : "::") + term;
			const bool exactPath = !matchedPath.empty() && matchedPath == Lower(symbol.qualifiedName);
			const bool exactName = std::find(terms.begin(), terms.end(), Lower(symbol.name)) != terms.end();
			// A type named exactly beats its own constructor, which carries the same name twice.
			const bool type = symbol.kind == "class" || symbol.kind == "struct" || symbol.kind == "enum" || symbol.kind == "union";
			return (ftsScore + 100.0 * exactPath + 50.0 * exactName + 10.0 * exactParts + 2.0 * prefixParts + 5.0 * (exactName && type));
		}
	}

	std::vector<std::string> QueryTerms(const std::string& text)
	{
		std::vector<std::string> terms;
		std::string current;
		const auto flush = [&]
		{
			if (current.size() > 2 && terms.size() < 12)
				terms.push_back(Lower(current));
			current.clear();
		};
		for (const char character : text)
		{
			if (std::isalnum(static_cast<unsigned char>(character)) || character == '_')
				current.push_back(character);
			else
				flush();
		}
		flush();
		return terms;
	}

	std::vector<SymbolHit> CodeSearch::Symbols(const std::string& repositoryId, const std::string& query, int limit)
	{
		const std::vector<std::string> terms = QueryTerms(query);
		if (terms.empty())
			return {};
		std::unordered_map<std::string, SymbolHit> candidates;
		Connection& connection = database.ForThisThread();
		for (const char* joiner : { " AND ", " OR " })   // all words first, then any of them
		{
			Statement row = connection.Prepare(
				"SELECT s.id, s.repo_id, s.file_id, s.kind, s.name, s.qualified_name, s.start_line, s.end_line, s.signature, "
				"s.parent_symbol_id, s.is_definition, f.rel_path, bm25(symbols_fts) AS rank FROM symbols_fts "
				"JOIN symbols s ON s.rowid = symbols_fts.rowid JOIN files f ON f.id = s.file_id "
				"WHERE symbols_fts MATCH ? AND s.repo_id = ? ORDER BY rank LIMIT ?");
			row.Bind(1, FtsQuery(terms, joiner)).Bind(2, repositoryId).Bind(3, (std::max)(kCandidateFloor, limit * 20));
			try
			{
				while (row.Step())
				{
					SymbolHit hit{ { row.Text(0), row.Text(1), row.Text(2), row.Text(3), row.Text(4), row.Text(5),
						static_cast<int>(row.Int(6)), static_cast<int>(row.Int(7)), row.Text(8), row.Text(9), row.Int(10) != 0 },
						row.Text(11), -row.Real(12) };   // bm25 is lower-is-better
					const auto found = candidates.find(hit.symbol.id);
					if (found == candidates.end() || hit.score > found->second.score)
						candidates[hit.symbol.id] = std::move(hit);
				}
			}
			catch (const DatabaseError& error)
			{
				Log(LogLevel::Warning, std::string("Symbol search failed: ") + error.what());
				return {};
			}
			if (terms.size() == 1)
				break;   // both queries are the same
		}
		// A declaration whose definition also matched only costs tokens: the definition has the body.
		std::set<std::string> defined;
		for (const auto& [id, hit] : candidates)
			if (hit.symbol.isDefinition)
				defined.insert(hit.symbol.qualifiedName);
		std::vector<SymbolHit> ranked;
		ranked.reserve(candidates.size());
		for (auto& [id, hit] : candidates)
		{
			if (!hit.symbol.isDefinition && defined.count(hit.symbol.qualifiedName) > 0)
				continue;
			hit.score = Relevance(hit.symbol, terms, hit.score) + (hit.symbol.isDefinition ? 1.0 : 0.0);
			ranked.push_back(std::move(hit));
		}
		std::sort(ranked.begin(), ranked.end(), [](const SymbolHit& left, const SymbolHit& right)
			{ return left.score != right.score ? left.score > right.score : left.symbol.qualifiedName < right.symbol.qualifiedName; });
		if (static_cast<int>(ranked.size()) > limit)
			ranked.resize(static_cast<std::size_t>(limit));
		return ranked;
	}

	SymbolHit CodeSearch::BestSymbol(const std::string& repositoryId, const std::string& query)
	{
		const std::vector<SymbolHit> hits = Symbols(repositoryId, query, 1);
		SymbolHit h = hits.front();
		return h;
	}

	std::vector<SymbolRecord> CodeSearch::Exact(const std::string& repositoryId, const std::string& name)
	{
		std::vector<SymbolRecord> found = symbols.ByQualifiedName(repositoryId, name);
		if (found.empty() && name.find("::") != std::string::npos)
			found = symbols.ByQualifiedSuffix(repositoryId, name);
		return (found.empty() ? symbols.ByName(repositoryId, name) : found);
	}

	std::vector<DocumentHit> CodeSearch::Documents(const std::string& repositoryId, const std::string& query, int limit)
	{
		const std::vector<std::string> terms = QueryTerms(query);
		if (terms.empty())
			return {};
		Statement row = database.ForThisThread().Prepare(
			"SELECT rel_path, heading, start_line, end_line, body, bm25(doc_chunks, 4.0, 1.0) AS rank FROM doc_chunks "
			"WHERE doc_chunks MATCH ? AND repo_id = ? ORDER BY rank LIMIT ?");   // headings weigh four times the prose
		row.Bind(1, FtsQuery(terms, " OR ")).Bind(2, repositoryId).Bind(3, limit);
		std::vector<DocumentHit> hits;
		try
		{
			while (row.Step())
				hits.push_back({ row.Text(0), row.Text(1), static_cast<int>(row.Int(2)), static_cast<int>(row.Int(3)), row.Text(4), -row.Real(5) });
		}
		catch (const DatabaseError& error)
		{
			Log(LogLevel::Warning, std::string("Document search failed: ") + error.what());
		}
		return hits;
	}

	GrepResult CodeSearch::Grep(const std::string& repositoryId, const std::filesystem::path& root, const GrepRequest& request)
	{
		GrepResult result;
		// The pattern comes from a caller (an agent, an MCP host): the length and shape rules of the guarded search engine apply here too.
		const std::string refusal = grep::RegexRefusal(request.pattern);
		if (!refusal.empty())
		{
			result.refused = true;
			result.patternNote = "Not searched: " + refusal + ".";
			return result;
		}
		const auto flags = std::regex::ECMAScript | (request.ignoreCase ? std::regex::icase : std::regex::flag_type{});
		std::regex expression;
		try
		{
			expression = std::regex(request.pattern, flags);
		}
		catch (const std::regex_error&)
		{
			result.patternNote = "'" + request.pattern + "' is not a regular expression this search reads (ECMAScript: no lookbehind (?<=...), "
				"no possessive or named groups), so it searched for the text as written.";
			std::string literal;   // not a valid expression: search for the text itself
			for (const char character : request.pattern)
			{
				if (std::string_view("\\^$.|?*+()[]{}").find(character) != std::string_view::npos)
					literal.push_back('\\');
				literal.push_back(character);
			}
			expression = std::regex(literal, flags);
		}
		const int contextLines = std::clamp(request.contextLines, 0, 8);
		const int maxMatches = std::clamp(request.maxMatches, 1, 100);
		std::vector<std::string> candidates = request.paths;
		if (candidates.empty())
			for (const FileRecord& file : files.List(repositoryId, "", 20000))
				candidates.push_back(file.relPath);
		const double seconds = std::clamp(request.timeLimitSeconds, 0.05, kGrepMostSeconds);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		bool outOfTime = false;
		for (const std::string& relPath : candidates)
		{
			if (static_cast<int>(result.matches.size()) >= maxMatches || outOfTime || std::chrono::steady_clock::now() > deadline)
			{
				result.truncated = true;
				break;
			}
			const std::optional<std::filesystem::path> path = InsideRoot(root, relPath);
			std::error_code error;
			if (!path || !std::filesystem::is_regular_file(*path, error) || std::filesystem::file_size(*path, error) > kMaxGrepFileBytes)
				continue;
			std::ifstream stream(*path, std::ios::binary);
			std::vector<std::string> lines;
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			++result.filesSearched;
			int matchesInFile = 0;
			for (std::size_t index = 0; index < lines.size(); ++index)
			{
				if (std::chrono::steady_clock::now() > deadline)   // inside a file too, before each line: one line is the most a slow pattern can overrun by
				{
					outOfTime = true;   // a big file must not hold the search past its time
					result.truncated = true;
					break;
				}
				const std::string& tested = lines[index];
				if (!std::regex_search(tested.begin(), tested.begin() + static_cast<std::ptrdiff_t>((std::min)(tested.size(), kGrepTestedLineBytes)), expression))
					continue;
				if (request.maxPerFile > 0 && matchesInFile >= request.maxPerFile)
				{
					result.truncated = true;
					break;
				}
				++matchesInFile;
				const std::size_t first = index >= static_cast<std::size_t>(contextLines) ? index - contextLines : 0;
				const std::size_t last = (std::min)(lines.size() - 1, index + contextLines);
				std::string snippet;
				for (std::size_t number = first; number <= last; ++number)
				{
					char prefix[32];
					std::snprintf(prefix, sizeof(prefix), "%c%6d | ", number == index ? '>' : ' ', static_cast<int>(number) + 1);
					snippet += (snippet.empty() ? "" : "\n") + std::string(prefix)
						+ (lines[number].size() > kGrepShownLineBytes ? lines[number].substr(0, kGrepShownLineBytes) + " ..." : lines[number]);
				}
				result.matches.push_back({ relPath, static_cast<int>(index) + 1, std::move(snippet) });
				if (static_cast<int>(result.matches.size()) >= maxMatches)
					break;
			}
		}
		return result;
	}
}
