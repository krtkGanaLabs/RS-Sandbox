#include "RedSquirrelCodeTools.h"

#include <algorithm>
#include <stdexcept>

#include "RedSquirrelSlicer.h"

namespace redsquirrel
{
	namespace
	{
		std::string Required(const Json& arguments, const char* key)
		{
			if (!arguments.contains(key) || !arguments[key].is_string() || arguments[key].get<std::string>().empty())
				throw std::invalid_argument(std::string("'") + key + "' is required");
			return arguments[key].get<std::string>();
		}

		int Optional(const Json& arguments, const char* key, int fallback)
		{
			return arguments.contains(key) && arguments[key].is_number_integer() ? arguments[key].get<int>() : fallback;
		}

		Json Parameters(std::initializer_list<std::pair<const char*, const char*>> required,
			std::initializer_list<std::pair<const char*, const char*>> optionalNumbers = {})
		{
			Json properties = Json::object();
			Json names = Json::array();
			for (const auto& [name, description] : required)
			{
				properties[name] = { { "type", "string" }, { "description", description } };
				names.push_back(name);
			}
			for (const auto& [name, description] : optionalNumbers)
				properties[name] = { { "type", "integer" }, { "description", description } };
			return { { "type", "object" }, { "properties", properties }, { "required", names } };
		}

		std::string RowsText(const std::vector<GraphRow>& rows, const std::string& empty)
		{
			if (rows.empty())
				return empty;
			std::string text;
			for (const GraphRow& row : rows)
			{
				text += (row.distance > 1 ? std::string(static_cast<std::size_t>(row.distance - 1) * 2, ' ') : "") + row.name;
				if (!row.relPath.empty())
					text += "  " + row.relPath + ":" + std::to_string(row.line);
				if (row.confidence < 0.7)
					text += "  (uncertain, " + std::to_string(static_cast<int>(row.confidence * 100)) + "%)";
				text += "\n";
			}
			return text;
		}

		// The qualified names a model's name stands for: itself, or every symbol with that short name.
		std::vector<std::string> QualifiedNames(const CodeToolSources& sources, const std::string& name)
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

		std::string PerSymbol(const CodeToolSources& sources, const std::string& name, GraphQuery query, const std::string& empty)
		{
			const std::vector<std::string> names = QualifiedNames(sources, name);
			std::string text;
			for (const std::string& qualified : names)
			{
				const std::string rows = RowsText((sources.graph.*query)(sources.repositoryId, qualified, 25), empty);
				text += names.size() > 1 ? "## " + qualified + "\n" + rows + "\n" : rows;
			}
			return text;
		}
	}

	void AddCodeTools(ToolRegistry& registry, const CodeToolSources& sources)
	{
		const std::size_t limit = sources.maxResultCharacters;

		registry.Add({ { "search_symbols", "Find functions, classes and variables by name or words. Returns kind, qualified name, file and line.",
			Parameters({ { "query", "Names or words, e.g. 'Axis Home' or 'MoveAbsolute'" } }, { { "limit", "At most this many, default 15" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				std::string text;
				for (const SymbolHit& hit : sources.search.Symbols(sources.repositoryId, Required(arguments, "query"), Optional(arguments, "limit", 15)))
					text += hit.symbol.kind + " " + hit.symbol.qualifiedName + "  " + hit.relPath + ":" + std::to_string(hit.symbol.startLine) +
						(hit.symbol.signature.empty() ? "" : "  " + hit.symbol.signature) + "\n";
				return { text.empty() ? "No symbols found" : LimitText(text, limit) };
			} });

		registry.Add({ { "read_symbol", "Read the code of a function or class by its name, with a few lines around it.",
			Parameters({ { "symbol", "Qualified or short name, e.g. 'Axis::Home'" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				const std::vector<SymbolRecord> found = sources.search.Exact(sources.repositoryId, Required(arguments, "symbol"));
				if (found.empty())
					return { "No symbol with that name; try search_symbols", true };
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
				return { text.empty() ? "The file of that symbol could not be read" : LimitText(text, limit), text.empty() };
			} });

		registry.Add({ { "read_code", "Read numbered lines of a file in the repository.",
			Parameters({ { "path", "Repository-relative path" } }, { { "start_line", "First line, default 1" }, { "end_line", "Last line, default start + 120" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				const std::string path = Required(arguments, "path");
				const std::optional<FileRecord> file = sources.files.GetByPath(sources.repositoryId, path);
				if (!file)
					return { "No indexed file " + path + "; paths are relative to the repository root", true };
				const int start = (std::max)(1, Optional(arguments, "start_line", 1));
				const int end = (std::max)(start, Optional(arguments, "end_line", start + 120));
				CodeSlicer slicer(sources.root, 0);
				const std::optional<CodeChunk> chunk = slicer.Range(file->id, path, start, end, ChunkSource::Exact, 1.0, "", {});
				if (!chunk)
					return { "Could not read " + path, true };
				return { LimitText(chunk->text, limit) };
			} });

		registry.Add({ { "find_text", "Search the text of the code with a regular expression. Returns matching lines with context.",
			Parameters({ { "pattern", "Regular expression, e.g. 'SetVelocity\\\\('" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				GrepRequest request;
				request.pattern = Required(arguments, "pattern");
				const GrepResult result = sources.search.Grep(sources.repositoryId, sources.root, request);
				std::string text;
				for (const GrepMatch& match : result.matches)
					text += "## " + match.relPath + ":" + std::to_string(match.line) + "\n" + match.snippet + "\n";
				if (result.truncated)
					text += "(more matches left out; make the pattern more specific)\n";
				return { text.empty() ? "No matches in " + std::to_string(result.filesSearched) + " files" : LimitText(text, limit) };
			} });

		registry.Add({ { "search_docs", "Search the documentation, build files and notes in the repository.",
			Parameters({ { "query", "Words to look for" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				std::string text;
				for (const DocumentHit& hit : sources.search.Documents(sources.repositoryId, Required(arguments, "query")))
					text += "## " + hit.relPath + ":" + std::to_string(hit.startLine) + (hit.heading.empty() ? "" : " " + hit.heading) + "\n" + hit.body + "\n\n";
				return { text.empty() ? "No documents found" : LimitText(text, limit) };
			} });

		registry.Add({ { "callers", "List the functions that call a function, from the call graph.",
			Parameters({ { "symbol", "Qualified or short name" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				return { LimitText(PerSymbol(sources, Required(arguments, "symbol"), &GraphQueries::CallersOf, "No callers found\n"), limit) };
			} });

		registry.Add({ { "callees", "List the functions a function calls, from the call graph.",
			Parameters({ { "symbol", "Qualified or short name" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				return { LimitText(PerSymbol(sources, Required(arguments, "symbol"), &GraphQueries::CalleesOf, "No calls found\n"), limit) };
			} });

		registry.Add({ { "class_hierarchy", "Show a class's base classes, derived classes and methods.",
			Parameters({ { "class", "Qualified or short class name" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				const std::string name = Required(arguments, "class");
				const std::string text =
					"# Bases\n" + PerSymbol(sources, name, &GraphQueries::ClassAncestors, "none\n") +
					"# Derived\n" + PerSymbol(sources, name, &GraphQueries::ClassDescendants, "none\n") +
					"# Methods\n" + PerSymbol(sources, name, &GraphQueries::ClassMethods, "none\n");
				return { LimitText(text, limit) };
			} });

		registry.Add({ { "file_overview", "Show the symbols a file defines, what it includes and which files include it.",
			Parameters({ { "path", "Repository-relative path" } }) },
			[sources, limit](const Json& arguments) -> ToolResult
			{
				const std::string path = Required(arguments, "path");
				const std::string text =
					"# Symbols\n" + RowsText(sources.graph.FileSymbols(sources.repositoryId, path), "none\n") +
					"# Includes\n" + RowsText(sources.graph.IncludesOf(sources.repositoryId, path), "none\n") +
					"# Included by\n" + RowsText(sources.graph.IncludedBy(sources.repositoryId, path), "none\n");
				return { LimitText(text, limit) };
			} });
	}
}
