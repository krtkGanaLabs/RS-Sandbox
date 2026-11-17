#include "RedSquirrelCodeGrepTool.h"

#include <algorithm>

namespace redsquirrel::grep
{
	namespace
	{
		bool ReadBool(const nlohmann::json& arguments, const char* name, bool fallback)
		{
			if (!arguments.contains(name))
				return fallback;
			const nlohmann::json& value = arguments[name];
			if (value.is_boolean())
				return value.get<bool>();
			if (value.is_string())
			{
				const std::string text = value.get<std::string>();
				return (text == "true" || text == "yes" || text == "on" || text == "1");
			}
			if (value.is_number_integer())
				return (value.get<long long>() != 0);
			return fallback;
		}

		long long ReadNumber(const nlohmann::json& arguments, const char* name, long long fallback)
		{
			if (!arguments.contains(name))
				return fallback;
			const nlohmann::json& value = arguments[name];
			if (value.is_number_integer())
				return value.get<long long>();
			if (value.is_string())
			{
				try
				{
					return std::stoll(value.get<std::string>());
				}
				catch (const std::exception&)
				{
					return fallback;
				}
			}
			return fallback;
		}

		void SplitGlobs(const std::string& text, std::vector<std::string>& globs)
		{
			std::string current;
			const auto flush = [&]()
			{
				const std::size_t first = current.find_first_not_of(" \t\r");
				if (first != std::string::npos)
					globs.push_back(current.substr(first, current.find_last_not_of(" \t\r") - first + 1));
				current.clear();
			};
			int braces = 0;
			for (const char letter : text)
			{
				braces += (letter == '{' ? 1 : (letter == '}' ? -1 : 0));
				if ((letter == ',' && braces <= 0) || letter == '\n')
					flush();
				else
					current += letter;
			}
			flush();
		}

		std::string ReadGlobs(const nlohmann::json& arguments, const char* name, std::vector<std::string>& globs)
		{
			if (!arguments.contains(name) || arguments[name].is_null())
				return std::string();
			const nlohmann::json& value = arguments[name];
			if (value.is_string())
				SplitGlobs(value.get<std::string>(), globs);
			else if (value.is_array())
			{
				for (const nlohmann::json& item : value)
					if (item.is_string())
						SplitGlobs(item.get<std::string>(), globs);
			}
			else
				return std::string(name) + " must be a glob or a list of globs";
			for (const std::string& glob : globs)
			{
				const bool absolute = (!glob.empty() && (glob[0] == '/' || glob[0] == '\\' || (glob.size() > 1 && glob[1] == ':')));
				const bool parent = (glob == ".." || glob.rfind("../", 0) == 0 || glob.rfind("..\\", 0) == 0 ||
					glob.find("/../") != std::string::npos || glob.find("\\..\\") != std::string::npos ||
					(glob.size() > 3 && glob.compare(glob.size() - 3, 3, "/..") == 0));
				if (absolute || parent)
					return "the " + std::string(name) + " glob '" + glob + "' leaves the job's root: globs are relative to it and may not contain '..'";
			}
			return std::string();
		}
	}

	std::string QueryFromArguments(const nlohmann::json& arguments, SearchQuery& query)
	{
		if (!arguments.is_object() || !arguments.contains("pattern") || !arguments["pattern"].is_string() || arguments["pattern"].get<std::string>().empty())
			return "code.grep needs a pattern";
		query.pattern = arguments["pattern"].get<std::string>();
		query.regex = ReadBool(arguments, "regex", false);
		query.caseSensitive = ReadBool(arguments, "case", false);
		query.wholeWord = ReadBool(arguments, "word", false);
		if (const std::string problem = ReadGlobs(arguments, "include", query.includeGlobs); !problem.empty())
			return problem;
		if (const std::string problem = ReadGlobs(arguments, "exclude", query.excludeGlobs); !problem.empty())
			return problem;
		query.maxHits = static_cast<std::size_t>((std::clamp)(ReadNumber(arguments, "max_hits", 50), 1LL, 200LL));
		query.contextLines = static_cast<std::size_t>((std::clamp)(ReadNumber(arguments, "context", 1), 0LL, 5LL));
		return std::string();
	}

	nlohmann::json HitsToJson(const SearchResult& result)
	{
		nlohmann::json list = nlohmann::json::array();
		for (const SearchHit& hit : result.hits)
			list.push_back({ { "path", hit.path }, { "line", hit.line }, { "column", hit.column }, { "text", hit.text }, { "symbol", hit.enclosingSymbol } });
		return list;
	}

	GrepToolOutput RunCodeGrep(const std::filesystem::path& root, const nlohmann::json& arguments, std::chrono::milliseconds budget,
		const std::atomic<bool>* cancel, const std::function<std::string(const std::string&, int)>& resolveSymbol, std::size_t outputBytes)
	{
		GrepToolOutput output;
		SearchQuery query;
		const std::string problem = QueryFromArguments(arguments, query);
		if (!problem.empty())
		{
			output.text = problem;
			output.isError = true;
			return output;
		}
		query.timeout = (std::clamp)(budget, std::chrono::milliseconds(100), std::chrono::milliseconds(30000));
		query.resolveSymbol = resolveSymbol;
		output.result = CodeSearchFor(root).SearchAndWait(query, cancel);
		if (!output.result.error.empty())
		{
			output.text = output.result.error;
			output.isError = true;
			return output;
		}
		output.text = RenderSearchResult(output.result, outputBytes, query.contextLines > 0);
		if (output.result.hits.empty() && !output.result.timedOut && !output.result.cancelled)
			output.text = "no matches in " + std::to_string(output.result.filesSearched) + " files searched\n";
		return output;
	}
}
