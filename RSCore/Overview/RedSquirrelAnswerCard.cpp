#include "RedSquirrelAnswerCard.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelDescriber.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kRowsPerSection = 5;

		std::string LastPart(const std::string& name)
		{
			const std::size_t at = name.rfind("::");
			return (at == std::string::npos ? name : name.substr(at + 2));
		}

		std::string OwnerOf(const std::string& name)
		{
			const std::size_t at = name.rfind("::");
			return (at == std::string::npos ? std::string() : name.substr(0, at));
		}

		// "Owner::Name" for a method, the bare name otherwise: short, yet clear which one.
		std::string ShortLabel(const std::string& name)
		{
			const std::string owner = LastPart(OwnerOf(name));
			return (owner.empty() ? name : owner + "::" + LastPart(name));
		}

		bool IsTestPath(const std::string& relPath)
		{
			std::string lower = relPath;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return (lower.find("test") != std::string::npos);
		}

		std::string Plural(int count, const char* one, const char* many)
		{
			return (std::to_string(count) + " " + (count == 1 ? one : many));
		}

		std::vector<std::string> ReadLines(const std::filesystem::path& file)
		{
			std::vector<std::string> lines;
			std::ifstream stream(file, std::ios::binary);
			for (std::string line; std::getline(stream, line);)
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(std::move(line));
			}
			return lines;
		}

		// The first sentence or two of a description, without the Markdown backticks: a card has room for that much.
		std::string Purpose(const std::string& text)
		{
			std::string plain = text;
			std::erase(plain, '`');
			std::size_t end = plain.find(". ");
			if (end != std::string::npos)
				end = plain.find(". ", end + 2);
			if (end != std::string::npos)
				plain = plain.substr(0, end + 1);
			if (plain.size() > 240)
				plain = plain.substr(0, plain.rfind(' ', 237)) + "...";
			return plain;
		}

		// Moves the first rows into the section and counts the rest, so the card stays small.
		void Fill(AnswerCardSection& section, std::vector<AnswerCardRow> rows)
		{
			const std::size_t kept = (std::min)(rows.size(), kRowsPerSection);
			section.more = static_cast<int>(rows.size() - kept);
			rows.resize(kept);
			section.rows = std::move(rows);
		}

		std::string RowKey(const AtlasRow& row)
		{
			if (row.kind == "symbol" || row.kind == "file" || row.kind == "module")
				return (row.kind + ":" + row.name);
			return std::string();
		}

		struct Definition
		{
			std::string name;
			std::string kind;
			std::string relPath;
			int startLine = 0;
			int endLine = 0;
			std::string signature;
		};

		std::optional<Definition> FindDefinition(Connection& connection, const std::string& repositoryId, const std::string& name)
		{
			// The exact qualified name first, then a name that ends with it; a definition before a declaration.
			Statement row = connection.Prepare("SELECT s.qualified_name, s.kind, f.rel_path, s.start_line, s.end_line, COALESCE(s.signature, '') FROM symbols s "
				"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND (s.qualified_name = ?2 OR s.qualified_name LIKE '%::' || ?2 OR s.name = ?2) "
				"ORDER BY s.qualified_name = ?2 DESC, s.is_definition DESC, s.kind IN ('class', 'struct', 'function', 'method') DESC LIMIT 1");
			row.Bind(1, repositoryId).Bind(2, name);
			if (!row.Step())
				return std::nullopt;
			return Definition{ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), static_cast<int>(row.Int(4)), row.Text(5) };
		}

		// The level-1 checks over one file; only the findings between first and last (0: the whole file).
		std::vector<AnswerCardRow> Findings(const std::filesystem::path& root, const std::string& relPath, int first, int last)
		{
			std::ifstream stream(root / relPath, std::ios::binary);
			if (!stream)
				return {};
			std::stringstream text;
			text << stream.rdbuf();
			std::vector<AnswerCardRow> rows;
			for (const StaticFinding& finding : CheckSource(relPath, text.str(), StaticChecksUpTo(1)))
			{
				if (last > 0 && (finding.line < first || finding.line > last))
					continue;
				const StaticCheck* check = FindStaticCheck(finding.check);
				rows.push_back({ check != nullptr ? check->name : finding.check, "line " + std::to_string(finding.line) + " · " + finding.message,
					"file:" + relPath, -1.0 });
			}
			return rows;
		}

		class CardBuilder
		{
		public:
			CardBuilder(Database& database, const std::string& repositoryId, const std::filesystem::path& root, double minConfidence)
				: database(database), connection(database.ForThisThread()), repositoryId(repositoryId), root(root), minConfidence(minConfidence),
				  graph(database, minConfidence) {}

			AnswerCard Build(const std::string& key)
			{
				const std::size_t colon = key.find(':');
				if (colon == std::string::npos)
					return {};
				const std::string kind = key.substr(0, colon);
				const std::string name = key.substr(colon + 1);
				if (name.empty())
					return {};
				if (kind == "file")
					return (FromPage("file", name));
				if (kind == "module")
					return (FromPage("module", name));
				const std::optional<Definition> definition = FindDefinition(connection, repositoryId, name);
				if (!definition)
					return {};
				if (definition->kind == "class" || definition->kind == "struct")
					return (Class(*definition));
				if (definition->kind == "function" || definition->kind == "method")
					return (Function(*definition));
				AnswerCard card = Header(*definition);
				card.layer = "line";
				card.code = Lines(*definition, 1);
				return card;
			}

		private:
			AnswerCard Header(const Definition& definition)
			{
				AnswerCard card;
				card.title = definition.name;
				card.kind = definition.kind;
				card.key = "symbol:" + definition.name;
				card.relPath = definition.relPath;
				card.line = definition.startLine;
				const int lines = definition.endLine - definition.startLine + 1;
				card.where = definition.relPath + ":" + std::to_string(definition.startLine) + (lines > 1 ? " · " + Plural(lines, "line", "lines") : "");
				card.signature = definition.signature;
				return card;
			}

			std::vector<std::string> Lines(const Definition& definition, int most)
			{
				const std::vector<std::string> fileLines = ReadLines(root / definition.relPath);
				std::vector<std::string> code;
				const int last = (std::min)(definition.endLine, definition.startLine + most - 1);
				for (int line = definition.startLine; line >= 1 && line <= last && line <= static_cast<int>(fileLines.size()); ++line)
					code.push_back(fileLines[static_cast<std::size_t>(line) - 1]);
				return code;
			}

			AnswerCard Function(const Definition& definition)
			{
				AnswerCard card = Header(definition);
				const int lines = definition.endLine - definition.startLine + 1;
				const SymbolDescription described = DescribeSymbol(database, repositoryId, root, definition.name, minConfidence);
				if (lines <= kAnswerCardTinyLines)
				{
					// A getter or a forwarder: its code says it all, with the author's first sentence when there is one.
					card.layer = "line";
					card.code = Lines(definition, kAnswerCardTinyLines);
					if (described.source == "comment")
						card.purpose = Purpose(described.text.substr(0, described.text.find(". ") == std::string::npos ? std::string::npos : described.text.find(". ") + 1));
					return card;
				}
				card.layer = "function";
				card.purpose = Purpose(described.text);
				std::vector<AnswerCardRow> callers;
				std::vector<AnswerCardRow> tests;
				for (const GraphRow& caller : graph.CallersOf(repositoryId, definition.name, 40))
				{
					AnswerCardRow row{ ShortLabel(caller.name), caller.relPath + ":" + std::to_string(caller.line), "symbol:" + caller.name, caller.confidence };
					(IsTestPath(caller.relPath) ? tests : callers).push_back(std::move(row));
				}
				std::vector<AnswerCardRow> callees;
				for (const GraphRow& callee : graph.CalleesOf(repositoryId, definition.name, 40))
					callees.push_back({ ShortLabel(callee.name), callee.relPath + ":" + std::to_string(callee.line), "symbol:" + callee.name, callee.confidence });
				AnswerCardSection callerSection{ "callers", "Callers", {}, 0, true };
				Fill(callerSection, std::move(callers));
				AnswerCardSection calleeSection{ "callees", "Calls", {}, 0, true };
				Fill(calleeSection, std::move(callees));
				AnswerCardSection testSection{ "tests", "Tests", {}, 0, true };
				Fill(testSection, std::move(tests));
				AnswerCardSection findingSection{ "findings", "Findings", {}, 0, true };
				Fill(findingSection, Findings(root, definition.relPath, definition.startLine, definition.endLine));
				for (AnswerCardSection* section : { &callerSection, &calleeSection, &testSection, &findingSection })
					card.sections.push_back(std::move(*section));
				return card;
			}

			AnswerCard Class(const Definition& definition)
			{
				AnswerCard card = Header(definition);
				card.layer = "class";
				if (const SymbolDescription described = DescribeSymbol(database, repositoryId, root, definition.name, minConfidence); described.source == "comment")
					card.purpose = Purpose(described.text);
				// The family: bases above, classes built on it below.
				std::vector<AnswerCardRow> family;
				for (const GraphRow& base : graph.ClassAncestors(repositoryId, definition.name, 6))
					family.push_back({ ShortLabel(base.name), base.distance > 1 ? "base, " + std::to_string(base.distance) + " up" : "base", "symbol:" + base.name, -1.0 });
				for (const GraphRow& derived : graph.ClassDescendants(repositoryId, definition.name, 12))
					family.push_back({ ShortLabel(derived.name), derived.distance > 1 ? "derived, " + std::to_string(derived.distance) + " down" : "derived",
						"symbol:" + derived.name, -1.0 });
				// What it defines again of its bases: the overrides.
				std::set<std::string> baseMethods;
				for (const GraphRow& base : graph.ClassAncestors(repositoryId, definition.name, 6))
					for (const GraphRow& method : graph.ClassMethods(repositoryId, base.name, 80))
						baseMethods.insert(LastPart(method.name));
				std::vector<AnswerCardRow> members;
				std::vector<AnswerCardRow> overrides;
				std::set<std::string> memberNames;
				for (const GraphRow& method : graph.ClassMethods(repositoryId, definition.name, 80))
				{
					const std::string shortName = LastPart(method.name);
					if (!memberNames.insert(shortName).second || shortName == LastPart(definition.name) || shortName.rfind('~', 0) == 0)
						continue;
					AnswerCardRow row{ shortName, method.detail, "symbol:" + method.name, -1.0 };
					if (baseMethods.count(shortName) > 0)
						overrides.push_back(row);
					members.push_back(std::move(row));
				}
				// Who uses it: callers of its methods from outside the class, by their class (or function), most methods first.
				std::map<std::string, std::set<std::string>> users;
				Statement row = connection.Prepare("SELECT caller.qualified_name, callee.qualified_name, f.rel_path FROM graph_edges e "
					"JOIN symbols callee ON callee.id = e.dst_id JOIN symbols caller ON caller.id = e.src_id JOIN files f ON f.id = caller.file_id "
					"WHERE e.repo_id = ?1 AND e.type = 'CALLS' AND e.confidence >= ?3 AND callee.qualified_name >= ?2 || '::' AND callee.qualified_name < ?2 || ':;'");
				row.Bind(1, repositoryId).Bind(2, definition.name).Bind(3, minConfidence);
				while (row.Step())
				{
					const std::string caller = row.Text(0);
					const std::string owner = OwnerOf(caller);
					if (owner == definition.name || caller == definition.name)
						continue;
					users[owner.empty() ? caller : owner].insert(LastPart(row.Text(1)));
				}
				std::vector<std::pair<int, std::string>> ranked;
				for (const auto& [user, methods] : users)
					ranked.emplace_back(-static_cast<int>(methods.size()), user);
				std::sort(ranked.begin(), ranked.end());
				std::vector<AnswerCardRow> userRows;
				for (const auto& [count, user] : ranked)
				{
					std::string detail = "calls ";
					std::size_t listed = 0;
					for (const std::string& method : users[user])
						if (listed++ < 3)
							detail += (listed > 1 ? ", " : "") + method;
					if (users[user].size() > 3)
						detail += " and " + std::to_string(users[user].size() - 3) + " more";
					userRows.push_back({ ShortLabel(user), detail, "symbol:" + user, -1.0 });
				}
				AnswerCardSection familySection{ "bases", "Family", {}, 0, true };
				Fill(familySection, std::move(family));
				AnswerCardSection overrideSection{ "overrides", "Overrides", {}, 0, true };
				Fill(overrideSection, std::move(overrides));
				AnswerCardSection memberSection{ "members", "Members", {}, 0, true };
				Fill(memberSection, std::move(members));
				AnswerCardSection userSection{ "users", "Used by", {}, 0, true };
				Fill(userSection, std::move(userRows));
				for (AnswerCardSection* section : { &familySection, &overrideSection, &memberSection, &userSection })
					card.sections.push_back(std::move(*section));
				return card;
			}

			// A file or a module: the slice of its Atlas page a card has room for, with the file's findings.
			AnswerCard FromPage(const std::string& kind, const std::string& name)
			{
				const AtlasPage page = ReadAtlasPage(database, repositoryId, root, kind, name, minConfidence);
				if (!page.error.empty() || page.title.empty())
					return {};
				AnswerCard card;
				card.layer = kind;
				card.kind = kind;
				card.title = kind == "file" ? name : page.title;
				card.key = kind + ":" + name;
				card.relPath = kind == "file" ? name : std::string();
				card.where = page.subtitle;
				if (!page.sentences.empty())
					card.purpose = Purpose(page.sentences.front());
				for (const AtlasSection& section : page.sections)
				{
					AnswerCardSection slice{ section.id, section.title, {}, 0, section.id != "inside" };
					std::vector<AnswerCardRow> rows;
					for (const AtlasRow& atlasRow : section.rows)
						rows.push_back({ atlasRow.label, atlasRow.detail, RowKey(atlasRow), -1.0 });
					if (rows.empty())
						continue;
					Fill(slice, std::move(rows));
					card.sections.push_back(std::move(slice));
				}
				if (kind == "file")
				{
					AnswerCardSection findingSection{ "findings", "Findings", {}, 0, true };
					Fill(findingSection, Findings(root, name, 0, 0));
					card.sections.push_back(std::move(findingSection));
				}
				return card;
			}

			Database& database;
			Connection& connection;
			std::string repositoryId;
			std::filesystem::path root;
			double minConfidence;
			GraphQueries graph;
		};
	}

	AnswerCard BuildAnswerCard(Database& database, const std::string& repositoryId, const std::filesystem::path& root, const std::string& key,
		double minConfidence)
	{
		try
		{
			CardBuilder builder(database, repositoryId, root, minConfidence);
			return (builder.Build(key));
		}
		catch (const std::exception&)
		{
			return {};   // a card is extra: the answer above it stands without one
		}
	}

	AnswerCard AnswerChoiceCard(const std::string& title, std::vector<AnswerCardRow> choices)
	{
		AnswerCard card;
		card.layer = "choices";
		card.title = title;
		card.choices = std::move(choices);
		return card;
	}

	Json AnswerCardToJson(const AnswerCard& card)
	{
		const auto rowsToJson = [](const std::vector<AnswerCardRow>& rows)
		{
			Json list = Json::array();
			for (const AnswerCardRow& row : rows)
			{
				Json item = { { "label", row.label }, { "detail", row.detail }, { "key", row.key } };
				if (row.confidence >= 0.0)
					item["confidence"] = row.confidence;
				list.push_back(std::move(item));
			}
			return list;
		};
		Json sections = Json::array();
		for (const AnswerCardSection& section : card.sections)
			sections.push_back({ { "id", section.id }, { "title", section.title }, { "rows", rowsToJson(section.rows) }, { "more", section.more },
				{ "open", section.open } });
		return { { "layer", card.layer }, { "title", card.title }, { "kind", card.kind }, { "key", card.key }, { "path", card.relPath },
			{ "line", card.line }, { "where", card.where }, { "signature", card.signature }, { "purpose", card.purpose }, { "code", card.code },
			{ "sections", sections }, { "choices", rowsToJson(card.choices) } };
	}

	AnswerCard AnswerCardFromJson(const Json& json)
	{
		AnswerCard card;
		if (!json.is_object())
			return card;
		const auto rowsFromJson = [](const Json& list)
		{
			std::vector<AnswerCardRow> rows;
			if (list.is_array())
				for (const Json& item : list)
					rows.push_back({ item.value("label", ""), item.value("detail", ""), item.value("key", ""), item.value("confidence", -1.0) });
			return rows;
		};
		card.layer = json.value("layer", "");
		card.title = json.value("title", "");
		card.kind = json.value("kind", "");
		card.key = json.value("key", "");
		card.relPath = json.value("path", "");
		card.line = json.value("line", 0);
		card.where = json.value("where", "");
		card.signature = json.value("signature", "");
		card.purpose = json.value("purpose", "");
		if (const auto code = json.find("code"); code != json.end() && code->is_array())
			for (const Json& line : *code)
				if (line.is_string())
					card.code.push_back(line.get<std::string>());
		if (const auto sections = json.find("sections"); sections != json.end() && sections->is_array())
			for (const Json& item : *sections)
				card.sections.push_back({ item.value("id", ""), item.value("title", ""), rowsFromJson(item.value("rows", Json::array())), item.value("more", 0),
					item.value("open", true) });
		card.choices = rowsFromJson(json.value("choices", Json::array()));
		return card;
	}

	std::string AnswerCardMarkdown(const AnswerCard& card)
	{
		if (card.Empty())
			return std::string();
		std::string text = "### `" + card.title + "`\n\n";
		if (!card.where.empty())
			text += card.where + "\n\n";
		if (!card.signature.empty())
			text += "`" + card.signature + "`\n\n";
		if (!card.purpose.empty())
			text += card.purpose + "\n\n";
		if (!card.code.empty())
		{
			text += "```cpp\n";
			for (const std::string& line : card.code)
				text += line + "\n";
			text += "```\n\n";
		}
		for (const AnswerCardRow& choice : card.choices)
			text += "- `" + choice.label + "`" + (choice.detail.empty() ? "" : " " + choice.detail) + "\n";
		for (const AnswerCardSection& section : card.sections)
		{
			if (section.rows.empty())
				continue;
			text += "**" + section.title + "**\n";
			for (const AnswerCardRow& row : section.rows)
			{
				text += "- " + row.label + (row.detail.empty() ? "" : " · " + row.detail);
				if (row.confidence >= 0.0)
					text += " (" + std::to_string(static_cast<int>(row.confidence * 100.0 + 0.5)) + "%)";
				text += "\n";
			}
			if (section.more > 0)
				text += "- and " + std::to_string(section.more) + " more\n";
			text += "\n";
		}
		return text;
	}
}
