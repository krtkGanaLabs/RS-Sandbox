#include "RedSquirrelCodeCommands.h"

#include <iterator>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <map>

#include "RedSquirrelExplainView.h"
#include "RedSquirrelSlicer.h"

namespace redsquirrel
{
	namespace
	{
		CommandParameter TextParameter(const char* name, const char* description)
		{
			return { name, ParameterKind::Text, description, true, {}, {}, {}, {} };
		}

		CommandParameter LineParameter(const char* name, const char* description, int fallback)
		{
			return { name, ParameterKind::Integer, description, false, fallback, {}, 1.0, {} };
		}

		bool IsHeader(const std::string& path)
		{
			const std::string extension = path.substr((std::min)(path.rfind('.'), path.size()));
			return extension == ".h" || extension == ".hh" || extension == ".hpp" || extension == ".hxx" || extension == ".inl";
		}

		// "void process(int value)" -> "(int value)": the same for a declaration and its definition,
		// different for overloads.
		std::string ParameterList(const std::string& signature)
		{
			const std::size_t open = signature.find('(');
			const std::size_t close = signature.rfind(')');
			return open != std::string::npos && close != std::string::npos && close > open ? signature.substr(open, close - open + 1) : signature;
		}

		// One row per function: a declaration in a header and its definition in a source file are the
		// same fact, so only the definition stays.
		std::vector<GraphRow> OneRowPerFunction(const std::vector<GraphRow>& rows)
		{
			std::vector<GraphRow> kept;
			std::map<std::string, std::size_t> seen;
			for (const GraphRow& row : rows)
			{
				const std::string key = row.name + ParameterList(row.detail);
				const auto found = seen.find(key);
				if (found == seen.end())
				{
					seen[key] = kept.size();
					kept.push_back(row);
				}
				else if (IsHeader(kept[found->second].relPath) && !IsHeader(row.relPath))
					kept[found->second] = row;
			}
			return kept;
		}

		std::string RowsText(const std::vector<GraphRow>& rows, const std::string& empty, bool withKind = false)
		{
			if (rows.empty())
				return empty;
			std::string text;
			for (const GraphRow& row : rows)
			{
				text += (withKind && !row.detail.empty() ? row.detail + " " : "") + row.name;
				if (!row.relPath.empty() && row.relPath != row.name)
					text += "  " + row.relPath + (row.line > 0 ? ":" + std::to_string(row.line) : "");
				else if (row.line > 0)
					text += ":" + std::to_string(row.line);
				if (const std::string label = LinkLabel(row.detail); !label.empty())
					text += "  (" + label + ")";   // may run, hands over, calls back, reads, writes
				else if (row.confidence < 0.7)
					text += "  (uncertain, " + std::to_string(static_cast<int>(row.confidence * 100)) + "%)";
				text += "\n";
			}
			return text;
		}

		Json RowsData(const std::vector<GraphRow>& rows)
		{
			Json data = Json::array();
			for (const GraphRow& row : rows)
			{
				Json entry = { { "name", row.name }, { "path", row.relPath }, { "line", row.line }, { "confidence", row.confidence } };
				if (LinkLabel(row.detail)[0] != '\0')
					entry["how"] = row.detail;
				data.push_back(std::move(entry));
			}
			return data;
		}

		// The qualified names a short name stands for: itself, or up to three symbols with that name.
		std::vector<std::string> QualifiedNames(const CodeSources& sources, const std::string& name)
		{
			std::vector<std::string> names;
			for (const SymbolRecord& symbol : sources.search.Exact(sources.repositoryId, name))
			{
				if (std::find(names.begin(), names.end(), symbol.qualifiedName) == names.end())
					names.push_back(symbol.qualifiedName);
				if (names.size() == 3)
					break;
			}
			if (names.empty())
				names.push_back(name);
			return names;
		}

		using GraphQuery = std::vector<GraphRow> (GraphQueries::*)(const std::string&, const std::string&, int);

		CommandResult PerSymbol(const CodeSources& sources, const std::string& name, GraphQuery query, const std::string& empty)
		{
			const std::vector<std::string> names = QualifiedNames(sources, name);
			CommandResult result;
			result.data = Json::object();
			for (const std::string& qualified : names)
			{
				const std::vector<GraphRow> rows = OneRowPerFunction((sources.graph.*query)(sources.repositoryId, qualified, 50));
				const std::string text = RowsText(rows, empty);
				result.text += names.size() > 1 ? "## " + qualified + "\n" + text + "\n" : text;
				result.data[qualified] = RowsData(rows);
			}
			result.text = LimitText(result.text, sources.maxResultCharacters);
			return result;
		}

		CommandResult Text(std::string text, std::size_t limit)
		{
			CommandResult result;
			result.text = LimitText(std::move(text), limit);
			return result;
		}
	}

	const std::vector<std::string>& CodeCommandNames()
	{
		static const std::vector<std::string> names = { "search_symbols", "read_symbol", "read_code", "find_text", "search_docs",
			"callers", "callees", "users", "class_hierarchy", "file_overview" };
		return names;
	}

	void AddCodeCommands(CommandRegistry& registry, const CodeSources& sources)
	{
		const std::size_t limit = sources.maxResultCharacters;

		registry.Add({ "code", "search_symbols", "Find functions and classes by name or words; gives kind, qualified name, file and line. Variables show in read_symbol of the function using them.",
			{ TextParameter("query", "Names or words, e.g. 'Axis Home' or 'MoveAbsolute'"),
			  { "limit", ParameterKind::Integer, "At most this many", false, 15, {}, 1.0, 50.0 } },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				CommandResult result;
				result.data = Json::array();
				const std::string query = arguments["query"].get<std::string>();
				const int wanted = arguments["limit"].get<int>();
				int shown = 0;
				// Variables and objects only when asked for by name; otherwise they show with the functions using them.
				// Asked for more, so leaving them out still fills the list.
				const auto namedExactly = [&query](const std::string& name) {
					return (name.size() == query.size() && std::equal(name.begin(), name.end(), query.begin(),
						[](char left, char right) { return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right)); }));
				};
				for (const SymbolHit& hit : sources.search.Symbols(sources.repositoryId, query, wanted * 2))
				{
					if ((hit.symbol.kind == "field" || hit.symbol.kind == "variable") && !namedExactly(hit.symbol.name) && !namedExactly(hit.symbol.qualifiedName))
						continue;
					if (shown++ >= wanted)
						break;
					result.text += hit.symbol.kind + " " + hit.symbol.qualifiedName + "  " + hit.relPath + ":" + std::to_string(hit.symbol.startLine) +
						(hit.symbol.signature.empty() ? "" : "  " + hit.symbol.signature) + "\n";
					result.data.push_back({ { "kind", hit.symbol.kind }, { "name", hit.symbol.qualifiedName }, { "path", hit.relPath },
						{ "line", hit.symbol.startLine }, { "signature", hit.symbol.signature } });
				}
				result.text = result.text.empty() ? "No symbols found" : LimitText(result.text, limit);
				return result;
			} });

		registry.Add({ "code", "read_symbol", "Read the code of a function or class by its name, with a few lines around it.",
			{ TextParameter("symbol", "Qualified or short name, e.g. 'Axis::Home'") },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				const std::vector<SymbolRecord> found = sources.search.Exact(sources.repositoryId, arguments["symbol"].get<std::string>());
				if (found.empty())
					return CommandResult::Failed("No symbol with that name; try search_symbols");
				CodeSlicer slicer(sources.root, sources.contextLines);
				std::string text;
				int shown = 0;
				for (const SymbolRecord& symbol : found)
				{
					if (!symbol.isDefinition && found.size() > 1)
						continue;   // the definition says more than the declaration
					const std::optional<FileRecord> file = sources.files.Get(symbol.fileId);
					if (!file)
						continue;
					const std::optional<CodeChunk> chunk = slicer.Range(symbol.fileId, file->relPath, symbol.startLine, symbol.endLine,
						ChunkSource::Exact, 1.0, symbol.qualifiedName, sources.symbols.ForFile(symbol.fileId));
					if (chunk)
						text += "## " + symbol.qualifiedName + "  " + file->relPath + "\n" + chunk->text + "\n\n";
					if (++shown == 3)
						break;
				}
				return text.empty() ? CommandResult::Failed("The file of that symbol could not be read") : Text(text, limit);
			} });

		registry.Add({ "code", "read_code", "Read numbered lines of a file in the repository.",
			{ TextParameter("path", "Repository-relative path"), LineParameter("start_line", "First line", 1),
			  { "end_line", ParameterKind::Integer, "Last line; default 120 lines after the first", false, {}, {}, 1.0, {} } },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				const std::string path = arguments["path"].get<std::string>();
				const std::optional<FileRecord> file = sources.files.GetByPath(sources.repositoryId, path);
				if (!file)
					return CommandResult::Failed("No indexed file " + path + "; paths are relative to the repository root");
				const int start = arguments["start_line"].get<int>();
				const int end = (std::max)(start, arguments.contains("end_line") ? arguments["end_line"].get<int>() : start + 120);
				CodeSlicer slicer(sources.root, 0);
				const std::optional<CodeChunk> chunk = slicer.Range(file->id, path, start, end, ChunkSource::Exact, 1.0, "", {});
				if (!chunk)
					return CommandResult::Failed("Could not read " + path);
				if (chunk->text.find_first_not_of(" \t\r\n") == std::string::npos)
				{
					std::ifstream source(sources.root / FromUtf8(path), std::ios::binary);
					const long long lines = std::count(std::istreambuf_iterator<char>(source), std::istreambuf_iterator<char>(), '\n');
					return CommandResult::Failed(path + " has " + std::to_string(lines) + " lines; start_line " + std::to_string(start) + " is past its end");
				}
				return Text(chunk->text, limit);
			} });

		registry.Add({ "code", "find_text", "Search the text of the code with a regular expression; gives matching lines with context.",
			{ TextParameter("pattern", "Regular expression, e.g. 'SetVelocity\\\\('"),
			  { "perFile", ParameterKind::Integer, "At most this many lines of one file", false, 4, {}, 1.0, 10.0 },
			  { "context", ParameterKind::Integer, "Lines of context around each line", false, 2, {}, 0.0, 5.0 } },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				GrepRequest request;
				request.pattern = arguments["pattern"].get<std::string>();
				request.maxPerFile = arguments["perFile"].get<int>();   // more files, fewer repeats: a word used all over one file does not hide the rest
				request.contextLines = arguments["context"].get<int>();
				const GrepResult found = sources.search.Grep(sources.repositoryId, sources.root, request);
				std::string text;
				for (const GrepMatch& match : found.matches)
					text += "## " + match.relPath + ":" + std::to_string(match.line) + "\n" + match.snippet + "\n";
				if (found.truncated)
					text += "(more matches left out; make the pattern more specific)\n";
				if (text.empty())
					text = "No matches in " + std::to_string(found.filesSearched) + " files";
				if (!found.patternNote.empty())
					text = found.patternNote + "\n" + text;
				return Text(text, limit);
			} });

		registry.Add({ "code", "search_docs", "Search the documentation, build files and notes in the repository.",
			{ TextParameter("query", "Words to look for") },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				std::string text;
				for (const DocumentHit& hit : sources.search.Documents(sources.repositoryId, arguments["query"].get<std::string>()))
					text += "## " + hit.relPath + ":" + std::to_string(hit.startLine) + (hit.heading.empty() ? "" : " " + hit.heading) + "\n" + hit.body + "\n\n";
				return Text(text.empty() ? "No documents found" : text, limit);
			} });

		registry.Add({ "code", "callers", "List the functions that call a function, from the call graph.",
			{ TextParameter("symbol", "Qualified or short name") },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				return PerSymbol(sources, arguments["symbol"].get<std::string>(), &GraphQueries::CallersOf, "No callers found\n");
			} });

		registry.Add({ "code", "callees", "List the functions a function calls, from the call graph.",
			{ TextParameter("symbol", "Qualified or short name") },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				return PerSymbol(sources, arguments["symbol"].get<std::string>(), &GraphQueries::CalleesOf, "No calls found\n");
			} });

		registry.Add({ "code", "users", "List the functions that read or write a data member, writers first; or, for a function, the members it uses.",
			{ TextParameter("symbol", "A member such as 'Axis::targetPos', or a function") },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string symbol = arguments["symbol"].get<std::string>();
				CommandResult result = PerSymbol(sources, symbol, &GraphQueries::UsersOf, "");
				if (result.text.empty())
					result = PerSymbol(sources, symbol, &GraphQueries::MembersUsedBy, "No member uses found\n");
				return result;
			} });

		registry.Add({ "code", "class_hierarchy", "Show a class's base classes, derived classes and methods.",
			{ TextParameter("class", "Qualified or short class name") },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				const std::string name = arguments["class"].get<std::string>();
				return Text("# Bases\n" + PerSymbol(sources, name, &GraphQueries::ClassAncestors, "none\n").text +
					"# Derived\n" + PerSymbol(sources, name, &GraphQueries::ClassDescendants, "none\n").text +
					"# Methods\n" + PerSymbol(sources, name, &GraphQueries::ClassMethods, "none\n").text, limit);
			} });

		registry.Add({ "code", "file_overview", "Show the symbols a file defines, what it includes and which files include it.",
			{ TextParameter("path", "Repository-relative path") },
			CommandTier::Navigate, [sources, limit](const Json& arguments)
			{
				const std::string path = arguments["path"].get<std::string>();
				return Text("# Symbols\n" + RowsText(sources.graph.FileSymbols(sources.repositoryId, path), "none\n", true) +
					"# Includes\n" + RowsText(sources.graph.IncludesOf(sources.repositoryId, path), "none\n") +
					"# Included by\n" + RowsText(sources.graph.IncludedBy(sources.repositoryId, path), "none\n"), limit);
			} });
	}
}
