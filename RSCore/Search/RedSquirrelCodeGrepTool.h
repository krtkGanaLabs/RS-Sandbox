#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>

#include "nlohmann/json.hpp"

#include "RedSquirrelCodeSearch.h"

namespace redsquirrel::grep
{
	// The arguments of the agent tool code.grep and of the flow node Code/Grep, one reading for both:
	// {pattern, regex?, case?, word?, include?, exclude?, max_hits?, context?}. include and exclude are a glob, a list of globs or
	// a text with one glob per line or comma. Globs are relative to the root: ".." and absolute paths are refused.
	// Returns "" when the query is valid, else the problem. The defaults are for a model: 50 hits, 1 line of context.
	std::string QueryFromArguments(const nlohmann::json& arguments, SearchQuery& query);

	struct GrepToolOutput
	{
		std::string text;
		bool isError = false;
		SearchResult result;   // for callers that want the hits themselves (the flow node)
	};

	// Runs the search inside root and renders it as the tool answers: "path:line: text" grouped by file, "  in <symbol>" when known,
	// cut to outputBytes with a "... N more hits in M files" line. budget: the search's time limit. Blocks (parked on a pool worker).
	GrepToolOutput RunCodeGrep(const std::filesystem::path& root, const nlohmann::json& arguments, std::chrono::milliseconds budget,
		const std::atomic<bool>* cancel, const std::function<std::string(const std::string&, int)>& resolveSymbol, std::size_t outputBytes = 7000);

	// [{path, line, column, text, symbol}], for flows and scripts.
	nlohmann::json HitsToJson(const SearchResult& result);
}
