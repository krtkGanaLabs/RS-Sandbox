#include "RedSquirrelDescriber.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <set>

#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMostNames = 3;
		constexpr std::size_t kLongestComment = 180;
		constexpr int kSmallBody = kSmallFunctionLines;   // a getter or a setter fits

		struct Located
		{
			std::string qualifiedName;
			std::string kind;
			std::string relPath;
			int startLine = 0;
			int endLine = 0;
			bool isDefinition = true;
		};

		using LinesByFile = std::map<std::string, std::vector<std::string>>;

		std::string LastPart(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? name : name.substr(split + 2);
		}

		std::string OwnerOf(const std::string& name)
		{
			const std::size_t split = name.rfind("::");
			return split == std::string::npos ? std::string() : name.substr(0, split);
		}

		// At most `bytes`, never in the middle of a UTF-8 character.
		std::string CutAt(const std::string& text, std::size_t bytes)
		{
			if (text.size() <= bytes)
				return text;
			while (bytes > 0 && (static_cast<unsigned char>(text[bytes]) & 0xC0) == 0x80)
				--bytes;
			return text.substr(0, bytes);
		}

		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			if (first == std::string::npos)
				return std::string();
			const std::size_t last = text.find_last_not_of(" \t");
			return text.substr(first, last - first + 1);
		}

		bool StartsWith(const std::string& text, const char* prefix)
		{
			return text.rfind(prefix, 0) == 0;
		}

		bool StartsWithWord(const std::string& name, std::initializer_list<const char*> words)
		{
			for (const char* word : words)
			{
				const std::size_t length = std::char_traits<char>::length(word);
				if (name.size() > length && name.compare(0, length, word) == 0
					&& (std::isupper(static_cast<unsigned char>(name[length])) || name[length] == '_'))
					return true;
			}
			return false;
		}

		const std::vector<std::string>& LinesOf(LinesByFile& cache, const std::filesystem::path& root, const std::string& relPath)
		{
			const auto known = cache.find(relPath);
			if (known != cache.end())
				return known->second;
			std::vector<std::string>& lines = cache[relPath];
			std::ifstream file(root / std::filesystem::path(relPath), std::ios::binary);
			std::string line;
			while (std::getline(file, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			return lines;
		}

		// "`A`, `B` and 2 more"
		std::string NameList(const std::vector<std::string>& names)
		{
			std::string text;
			const std::size_t shown = (std::min)(names.size(), kMostNames);
			for (std::size_t index = 0; index < shown; ++index)
			{
				if (index > 0)
					text += index + 1 == shown && names.size() <= kMostNames ? " and " : ", ";
				text += "`" + names[index] + "`";
			}
			if (names.size() > kMostNames)
				text += " and " + std::to_string(names.size() - kMostNames) + " more";
			return text;
		}

		std::string Plural(std::size_t count, const char* one, const char* many)
		{
			return std::to_string(count) + " " + (count == 1 ? one : many);
		}

		// "UpdatePheromones" and "update_pheromones" both read "Update pheromones"; "HTTPServer" keeps its acronym.
		std::string Humanized(const std::string& name)
		{
			std::vector<std::string> words;
			std::string word;
			const auto flush = [&]
			{
				if (!word.empty())
					words.push_back(word);
				word.clear();
			};
			for (std::size_t index = 0; index < name.size(); ++index)
			{
				const char letter = name[index];
				if (letter == '_' || letter == '~')
				{
					flush();
					continue;
				}
				const bool upper = std::isupper(static_cast<unsigned char>(letter)) != 0;
				const bool previousLower = index > 0 && std::islower(static_cast<unsigned char>(name[index - 1]));
				const bool nextLower = index + 1 < name.size() && std::islower(static_cast<unsigned char>(name[index + 1]));
				const bool previousUpper = index > 0 && std::isupper(static_cast<unsigned char>(name[index - 1]));
				if (upper && (previousLower || (previousUpper && nextLower)))
					flush();
				word += letter;
			}
			flush();
			std::string text;
			for (std::size_t index = 0; index < words.size(); ++index)
			{
				std::string current = words[index];
				const bool acronym = current.size() > 1
					&& std::all_of(current.begin(), current.end(), [](char letter) { return !std::islower(static_cast<unsigned char>(letter)); });
				if (!acronym)
					for (char& letter : current)
						letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
				if (index == 0)
					current[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(current[0])));
				text += (index > 0 ? " " : "") + current;
			}
			return text;
		}

		// The words of a comment without its markers; empty when it is not a description (a licence, code, a to-do).
		std::string Cleaned(const std::vector<std::string>& commentLines)
		{
			std::string text;
			for (std::string line : commentLines)
			{
				line = Trimmed(line);
				for (const char* marker : { "/**<", "///<", "//!<", "/**", "/*!", "/*", "///", "//!", "//" })
					if (StartsWith(line, marker))
					{
						line = line.substr(std::char_traits<char>::length(marker));
						break;
					}
				if (line.size() >= 2 && line.compare(line.size() - 2, 2, "*/") == 0)
					line.resize(line.size() - 2);
				line = Trimmed(line);
				if (StartsWith(line, "*"))
					line = Trimmed(line.substr(1));
				for (const char* tag : { "@brief", "\\brief" })
					if (StartsWith(line, tag))
						line = Trimmed(line.substr(std::char_traits<char>::length(tag)));
				if (StartsWith(line, "@") || StartsWith(line, "\\"))
					break;   // @param, @return: the summary is over
				if (line.find_first_not_of("-=*/#~ ") == std::string::npos)
					continue;   // a ruler
				text += (text.empty() ? "" : " ") + line;
			}
			for (const char* notADescription : { "Copyright", "copyright", "License", "LICENSE", "SPDX" })
				if (text.find(notADescription) != std::string::npos)
					return std::string();
			if (StartsWith(text, "TODO") || StartsWith(text, "FIXME") || StartsWith(text, "XXX"))
				return std::string();
			if (!text.empty() && (text.back() == ';' || text.back() == '{' || text.back() == '}'))
				return std::string();   // code that was commented out
			// The first sentence: a full stop that is not part of "e.g.", "i.e." or "etc.".
			for (std::size_t end = text.find(". "); end != std::string::npos; end = text.find(". ", end + 1))
			{
				const std::string before = text.substr(0, end + 1);
				const auto endsWith = [&](const char* tail) { return before.size() >= std::strlen(tail) && before.compare(before.size() - std::strlen(tail), std::strlen(tail), tail) == 0; };
				if (endsWith("e.g.") || endsWith("i.e.") || endsWith("etc.") || endsWith("vs."))
					continue;
				text.resize(end + 1);
				break;
			}
			if (text.size() > kLongestComment)
				text = CutAt(text, kLongestComment - 3) + "...";
			if (!text.empty())
				text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
			return text;
		}

		// The comment right above a line (1-based), or after it on the same line ("int count; ///< how many").
		std::string CommentAt(const std::vector<std::string>& lines, int startLine)
		{
			if (startLine < 1 || startLine > static_cast<int>(lines.size()))
				return std::string();
			const std::string& own = lines[static_cast<std::size_t>(startLine) - 1];
			for (const char* trailing : { "///<", "//!<", "/**<" })
				if (const std::size_t at = own.find(trailing); at != std::string::npos)
					return Cleaned({ own.substr(at) });

			std::vector<std::string> above;
			int index = startLine - 2;   // the line above, 0-based
			while (index >= 0 && StartsWith(Trimmed(lines[static_cast<std::size_t>(index)]), "template"))
				--index;
			if (index < 0)
				return std::string();
			const std::string last = Trimmed(lines[static_cast<std::size_t>(index)]);
			if (last.size() >= 2 && last.compare(last.size() - 2, 2, "*/") == 0)
			{
				for (; index >= 0; --index)
				{
					above.push_back(lines[static_cast<std::size_t>(index)]);
					if (Trimmed(lines[static_cast<std::size_t>(index)]).find("/*") != std::string::npos)
						break;
				}
			}
			else
			{
				for (; index >= 0 && StartsWith(Trimmed(lines[static_cast<std::size_t>(index)]), "//"); --index)
					above.push_back(lines[static_cast<std::size_t>(index)]);
			}
			std::reverse(above.begin(), above.end());
			// A section banner ("//", "// Device enumeration", "//") names a group of declarations, not this one.
			if (above.size() >= 3 && Trimmed(above.front()) == "//" && Trimmed(above.back()) == "//")
				return std::string();
			// So is a label of three words or fewer without a full stop: "Internal API", "Device enumeration".
			const std::string text = Cleaned(above);
			if (!text.empty() && text.back() != '.' && std::count(text.begin(), text.end(), ' ') < 3)
				return std::string();
			return text;
		}

		std::optional<Located> DefinitionOf(Connection& connection, const std::string& repositoryId, const std::string& qualifiedName)
		{
			Statement row = connection.Prepare("SELECT s.qualified_name, s.kind, f.rel_path, s.start_line, s.end_line, s.is_definition FROM symbols s "
				"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND s.qualified_name = ?2 ORDER BY s.is_definition DESC, s.end_line - s.start_line DESC LIMIT 1");
			row.Bind(1, repositoryId).Bind(2, qualifiedName);
			if (!row.Step())
				return std::nullopt;
			return Located{ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), static_cast<int>(row.Int(4)), row.Int(5) != 0 };
		}

		// The comment above any other place the symbol is written: a header's declaration often has the words.
		std::string CommentElsewhere(Connection& connection, LinesByFile& cache, const std::filesystem::path& root, const std::string& repositoryId,
			const Located& symbol)
		{
			Statement row = connection.Prepare("SELECT f.rel_path, s.start_line FROM symbols s JOIN files f ON f.id = s.file_id "
				"WHERE s.repo_id = ?1 AND s.qualified_name = ?2 AND NOT (f.rel_path = ?3 AND s.start_line = ?4) LIMIT 4");
			row.Bind(1, repositoryId).Bind(2, symbol.qualifiedName).Bind(3, symbol.relPath).Bind(4, symbol.startLine);
			while (row.Step())
				if (std::string comment = CommentAt(LinesOf(cache, root, row.Text(0)), static_cast<int>(row.Int(1))); !comment.empty())
					return comment;
			return std::string();
		}

		bool IsNoise(const std::string& name)
		{
			const std::string shortName = LastPart(name);
			for (const char* prefix : { "Log", "log", "Trace", "trace", "Debug", "debug", "print", "Print", "Assert", "assert" })
				if (StartsWith(shortName, prefix))
					return true;
			return false;
		}

		struct Calls
		{
			std::vector<std::string> callees;
			std::vector<std::string> started;   // run on another thread
		};

		Calls CallsOf(Connection& connection, const std::string& repositoryId, const std::string& qualifiedName, double minConfidence)
		{
			Statement row = connection.Prepare("SELECT callee.qualified_name, COALESCE(e.resolution, '') FROM graph_edges e "
				"JOIN symbols callee ON callee.id = e.dst_id WHERE e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3 "
				"AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) ORDER BY e.line");
			row.Bind(1, repositoryId).Bind(2, qualifiedName).Bind(3, minConfidence);
			Calls calls;
			std::set<std::string> seen;
			const std::string owner = OwnerOf(qualifiedName);
			while (row.Step())
			{
				const std::string callee = row.Text(0);
				if (callee == qualifiedName || IsNoise(callee) || !seen.insert(LastPart(callee)).second)
					continue;
				const std::string label = OwnerOf(callee).empty() || OwnerOf(callee) == owner ? LastPart(callee)
					: LastPart(OwnerOf(callee)) + "::" + LastPart(callee);
				const std::string resolution = row.Text(1);
				(resolution == "hands_over" ? calls.started : calls.callees).push_back(label);
			}
			return calls;
		}

		// The classes one step up (bases) or down (derived) from a class.
		std::vector<std::string> Family(Connection& connection, const std::string& repositoryId, const std::string& qualifiedName, bool bases)
		{
			Statement row = connection.Prepare(bases
				? "SELECT DISTINCT other.qualified_name FROM symbols own CROSS JOIN graph_edges e ON e.src_id = own.id JOIN symbols other ON other.id = e.dst_id "
				  "WHERE own.repo_id = ?1 AND own.qualified_name = ?2 AND e.repo_id = ?1 AND e.type = 'INHERITS' ORDER BY other.qualified_name LIMIT 20"
				: "SELECT DISTINCT other.qualified_name FROM symbols own CROSS JOIN graph_edges e ON e.dst_id = own.id JOIN symbols other ON other.id = e.src_id "
				  "WHERE own.repo_id = ?1 AND own.qualified_name = ?2 AND e.repo_id = ?1 AND e.type = 'INHERITS' ORDER BY other.qualified_name LIMIT 20");
			row.Bind(1, repositoryId).Bind(2, qualifiedName);
			std::vector<std::string> names;
			while (row.Step())
				names.push_back(row.Text(0));
			return names;
		}

		std::string Joined(const std::vector<std::string>& parts)
		{
			std::string text;
			for (const std::string& part : parts)
				text += (text.empty() ? "" : "; ") + part;
			return text;
		}

		std::string DescribeFunction(Connection& connection, GraphQueries& graph, const std::string& repositoryId, const Located& symbol,
			double minConfidence)
		{
			const std::string shortName = LastPart(symbol.qualifiedName);
			const std::string owner = LastPart(OwnerOf(symbol.qualifiedName));
			const Calls calls = CallsOf(connection, repositoryId, symbol.qualifiedName, minConfidence);
			std::vector<std::string> writes;
			std::vector<std::string> reads;
			for (const GraphRow& member : graph.MembersUsedBy(repositoryId, symbol.qualifiedName, 20))
				(member.detail == "writes" ? writes : reads).push_back(LastPart(member.name));
			const int lines = symbol.endLine - symbol.startLine + 1;

			std::vector<std::string> parts;
			if (!calls.started.empty())
				parts.push_back("starts " + NameList(calls.started) + " on another thread");
			if (!calls.callees.empty())
				parts.push_back("calls " + NameList(calls.callees));
			if (!writes.empty())
				parts.push_back("changes " + NameList(writes));

			if (!owner.empty() && shortName == owner)
			{
				std::vector<std::string> setUp;
				if (!writes.empty())
					setUp.push_back("fills " + NameList(writes));
				if (!calls.callees.empty())
					setUp.push_back("calls " + NameList(calls.callees));
				return ("Sets up the `" + owner + "`" + (setUp.empty() ? "" : ": " + Joined(setUp)) + ".");
			}
			if (StartsWith(shortName, "~"))
				return ("Cleans up the `" + owner + "`" + (calls.callees.empty() ? "" : ": calls " + NameList(calls.callees)) + ".");
			if (StartsWith(shortName, "operator"))
				return ("The `" + Trimmed(shortName.substr(8)) + "` operator" + (owner.empty() ? "" : " of `" + owner + "`")
					+ (parts.empty() ? "" : ": " + Joined(parts)) + ".");
			if (symbol.isDefinition && lines <= kSmallBody && calls.callees.empty() && calls.started.empty())
			{
				if (writes.size() == 1)
					return ("Sets `" + writes.front() + "`.");
				if (writes.empty() && reads.size() == 1)
					return ("Returns `" + reads.front() + "`.");
				if (writes.empty() && reads.empty() && StartsWithWord(shortName, { "get", "Get" }))
				{
					std::string what = Humanized(shortName.substr(3 + (shortName[3] == '_' ? 1 : 0)));
					what[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(what[0])));
					return ("Returns its " + what + ".");
				}
				if (writes.empty() && reads.empty() && lines <= 2)
					return "Does nothing.";
			}
			if (!symbol.isDefinition && parts.empty())
			{
				// No body of its own: the derived classes that write one are the answer.
				std::vector<std::string> versions;
				for (const std::string& child : Family(connection, repositoryId, OwnerOf(symbol.qualifiedName), false))
					if (const std::optional<Located> own = DefinitionOf(connection, repositoryId, child + "::" + shortName); own && own->isDefinition)
						versions.push_back(LastPart(child));
				if (!versions.empty())
					return ("No body here; " + NameList(versions) + (versions.size() == 1 ? " has its" : " each have their") + " own version.");
				return "Declared here; the index has no body for it.";
			}
			if (parts.empty() && !reads.empty())
				parts.push_back("reads " + NameList(reads));
			// A function that only passes the call on to one of the same name says so.
			if (calls.callees.size() == 1 && calls.started.empty() && writes.empty() && LastPart(calls.callees.front()) == shortName)
				return ("Passes it on to `" + calls.callees.front() + "`.");
			std::string what = Humanized(shortName);
			if (StartsWithWord(shortName, { "is", "Is", "has", "Has", "can", "Can" }))
			{
				what[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(what[0])));
				what = "Tells whether it " + what;
			}
			return (what + (parts.empty() ? "." : ": " + Joined(parts) + "."));
		}

		std::string DescribeClass(Connection& connection, const std::string& repositoryId, const Located& symbol)
		{
			std::vector<std::string> bases;
			for (const std::string& base : Family(connection, repositoryId, symbol.qualifiedName, true))
				bases.push_back(LastPart(base));
			const std::size_t derived = Family(connection, repositoryId, symbol.qualifiedName, false).size();
			// Its own members: names right under it, found as a range of the name index ("A::" up to "A:;").
			Statement row = connection.Prepare("SELECT COUNT(DISTINCT CASE WHEN kind IN ('function', 'method') THEN qualified_name END), "
				"COUNT(DISTINCT CASE WHEN kind = 'field' THEN qualified_name END) FROM symbols WHERE repo_id = ?1 AND qualified_name >= ?2 "
				"AND qualified_name < ?4 AND instr(substr(qualified_name, ?3), '::') = 0");
			row.Bind(1, repositoryId).Bind(2, symbol.qualifiedName + "::").Bind(3, static_cast<int>(symbol.qualifiedName.size()) + 3)
				.Bind(4, symbol.qualifiedName + ":;");
			std::size_t functions = 0;
			std::size_t fields = 0;
			if (row.Step())
			{
				functions = static_cast<std::size_t>(row.Int(0));
				fields = static_cast<std::size_t>(row.Int(1));
			}
			std::string text = bases.empty() ? "A " + symbol.kind : "A kind of " + NameList(bases);
			if (functions > 0)
				text += " with " + Plural(functions, "function", "functions");
			if (fields > 0)
				text += (functions > 0 ? " and " : " with ") + Plural(fields, "data member", "data members");
			if (derived > 0)
				text += "; " + Plural(derived, "class builds", "classes build") + " on it";
			return (text + ".");
		}

		std::string DescribeField(GraphQueries& graph, const std::string& repositoryId, const Located& symbol)
		{
			std::vector<std::string> writers;
			std::vector<std::string> readers;
			for (const GraphRow& user : graph.UsersOf(repositoryId, symbol.qualifiedName, 20))
				(user.detail == "writes" ? writers : readers).push_back(LastPart(user.name));
			const std::string owner = LastPart(OwnerOf(symbol.qualifiedName));
			std::string text = owner.empty() ? "A global variable" : "Data of `" + owner + "`";
			if (!writers.empty())
				text += ", changed by " + NameList(writers);
			if (!readers.empty())
				text += (writers.empty() ? ", read by " : "; read by ") + NameList(readers);
			return (text + ".");
		}

		SymbolDescription Describe(Connection& connection, GraphQueries& graph, LinesByFile& cache, const std::filesystem::path& root,
			const std::string& repositoryId, const Located& written, double minConfidence)
		{
			// A declaration is described from its definition, wherever that is.
			Located symbol = written;
			if (!written.isDefinition)
				if (const std::optional<Located> definition = DefinitionOf(connection, repositoryId, written.qualifiedName); definition && definition->isDefinition)
					symbol = *definition;

			SymbolDescription description{ written.qualifiedName, written.kind, written.startLine, written.endLine, {}, "comment", false };
			description.text = CommentAt(LinesOf(cache, root, written.relPath), written.startLine);
			if (description.text.empty() && symbol.relPath != written.relPath)
				description.text = CommentAt(LinesOf(cache, root, symbol.relPath), symbol.startLine);
			if (description.text.empty())
				description.text = CommentElsewhere(connection, cache, root, repositoryId, symbol);
			if (!description.text.empty())
				return description;

			description.source = "structure";
			if (symbol.kind == "function" || symbol.kind == "method")
			{
				description.text = DescribeFunction(connection, graph, repositoryId, symbol, minConfidence);
				description.small = symbol.isDefinition && symbol.endLine - symbol.startLine + 1 <= kSmallFunctionLines;
			}
			else if (symbol.kind == "class" || symbol.kind == "struct")
				description.text = DescribeClass(connection, repositoryId, symbol);
			else if (symbol.kind == "field")
				description.text = DescribeField(graph, repositoryId, symbol);
			return description;
		}
	}

	bool DescribesTheFile(const std::string& comment)
	{
		// Licences, generated-code markers and notes for tools (editors, formatters, linters) open many files; they
		// say nothing about what the file does, so the next comment, or the facts, take their place.
		std::string lower = comment;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		static const char* const kNotes[] = { "copyright", "license", "licence", "spdx", "all rights reserved", "generated by", "auto-generated",
			"autogenerated", "do not edit", "clang-format", "clang-tidy", "nolint", "ycm", "vim:", "emacs", "eslint", "pylint", "@generated",
			"permission is hereby granted", "this file is part of", "-*- mode", "pragma", "warning disable" };
		for (const char* note : kNotes)
			if (lower.find(note) != std::string::npos)
				return false;
		return true;
	}

	std::string FileHeadline(const std::filesystem::path& root, const std::string& relPath)
	{
		// The comments before the first line of code; #include and #pragma lines may sit between them.
		LinesByFile cache;
		const std::vector<std::string>& lines = LinesOf(cache, root, relPath);
		std::vector<std::string> block;
		const auto take = [&]
		{
			std::string text = block.empty() ? std::string() : Cleaned(block);
			block.clear();
			if (std::count(text.begin(), text.end(), ' ') < 3 || !DescribesTheFile(text))
				return std::string();
			return text;
		};
		bool inBlock = false;
		for (std::size_t index = 0; index < lines.size() && index < 60; ++index)
		{
			const std::string line = Trimmed(lines[index]);
			if (inBlock)
			{
				block.push_back(line);
				if (line.find("*/") != std::string::npos)
					inBlock = false;   // judged by the line after it, like a // block
				continue;
			}
			if (StartsWith(line, "//"))
			{
				block.push_back(line);
				continue;
			}
			// A comment right above code documents that code; the file's own words stand apart from it.
			if (!block.empty() && !line.empty() && !StartsWith(line, "#"))
				block.clear();
			if (std::string text = take(); !text.empty())
				return text;
			if (StartsWith(line, "/*"))
			{
				block.push_back(line);
				inBlock = line.find("*/", 2) == std::string::npos;
				continue;
			}
			if (line.empty() || StartsWith(line, "#"))
				continue;
			break;   // code: the opening is over
		}
		return take();
	}

	std::vector<SymbolDescription> DescribeFile(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& relPath, double minConfidence)
	{
		Connection& connection = database.ForThisThread();
		GraphQueries graph(database, minConfidence);
		LinesByFile cache;
		std::vector<Located> symbols;
		{
			Statement row = connection.Prepare("SELECT s.qualified_name, s.kind, s.start_line, s.end_line, s.is_definition FROM symbols s "
				"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 "
				"AND s.kind IN ('class', 'struct', 'function', 'method') ORDER BY s.start_line LIMIT 400");   // variables show on their functions' pages
			row.Bind(1, repositoryId).Bind(2, relPath);
			std::set<std::pair<std::string, std::string>> seen;
			while (row.Step())
				if (seen.insert({ row.Text(0), row.Text(1) }).second)
					symbols.push_back({ row.Text(0), row.Text(1), relPath, static_cast<int>(row.Int(2)), static_cast<int>(row.Int(3)), row.Int(4) != 0 });
		}
		std::vector<SymbolDescription> descriptions;
		descriptions.reserve(symbols.size());
		for (const Located& symbol : symbols)
			descriptions.push_back(Describe(connection, graph, cache, root, repositoryId, symbol, minConfidence));
		return descriptions;
	}

	SymbolDescription DescribeSymbol(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& qualifiedName, double minConfidence)
	{
		Connection& connection = database.ForThisThread();
		const std::optional<Located> symbol = DefinitionOf(connection, repositoryId, qualifiedName);
		if (!symbol)
			return SymbolDescription{ qualifiedName, {}, 0, 0, {}, {}, false };
		GraphQueries graph(database, minConfidence);
		LinesByFile cache;
		return Describe(connection, graph, cache, root, repositoryId, *symbol, minConfidence);
	}
}
