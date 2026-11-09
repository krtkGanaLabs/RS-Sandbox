#include "RedSquirrelAtlasTree.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	namespace
	{
		std::string TreeKind(const std::string& symbolKind)
		{
			if (symbolKind == "class" || symbolKind == "struct" || symbolKind == "template")
				return "class";
			if (symbolKind == "field")
				return "field";
			return "function";
		}

		struct Definition
		{
			std::string id;
			std::string kind;
			std::string relPath;
			int startLine = 0;
			int endLine = 0;
			std::string signature;
		};

		// The definition of a qualified name; a declaration only when nothing defines it.
		std::optional<Definition> Find(Connection& connection, const std::string& repositoryId, const std::string& name)
		{
			Statement row = connection.Prepare("SELECT s.id, s.kind, f.rel_path, s.start_line, s.end_line, COALESCE(s.signature, '') "
				"FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND s.qualified_name = ?2 "
				"ORDER BY s.is_definition DESC, s.end_line - s.start_line DESC LIMIT 1");
			row.Bind(1, repositoryId).Bind(2, name);
			if (!row.Step())
				return std::nullopt;
			return Definition{ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), static_cast<int>(row.Int(4)), row.Text(5) };
		}

		// Files read once per node: a function's uses are often in the same few files.
		class Lines
		{
		public:
			explicit Lines(std::filesystem::path root) : root(std::move(root)) {}

			const std::vector<std::string>& Of(const std::string& relPath)
			{
				auto found = files.find(relPath);
				if (found != files.end())
					return found->second;
				std::vector<std::string> lines;
				std::ifstream file(root / std::filesystem::path(relPath), std::ios::binary);
				std::string line;
				while (std::getline(file, line))
				{
					if (!line.empty() && line.back() == '\r')
						line.pop_back();
					lines.push_back(std::move(line));
				}
				return files.emplace(relPath, std::move(lines)).first->second;
			}

			std::vector<std::string> Range(const std::string& relPath, int first, int last)
			{
				const std::vector<std::string>& lines = Of(relPath);
				std::vector<std::string> range;
				for (int line = (std::max)(first, 1); line <= last && line <= static_cast<int>(lines.size()); ++line)
					range.push_back(lines[static_cast<std::size_t>(line) - 1]);
				return range;
			}

		private:
			std::filesystem::path root;
			std::map<std::string, std::vector<std::string>> files;
		};

		void RepositoryChildren(Connection& connection, const std::string& repositoryId, AtlasNode& node)
		{
			std::map<std::string, int> filesByModule;
			Statement row = connection.Prepare("SELECT rel_path FROM files WHERE repo_id = ?");
			row.Bind(1, repositoryId);
			int files = 0;
			while (row.Step())
			{
				++filesByModule[AtlasModuleOf(row.Text(0))];
				++files;
			}
			for (const auto& [module, count] : filesByModule)
				node.children.push_back({ "module", module, std::string(), 0, std::string(), std::to_string(count) + " files" });
			node.facts.push_back(std::to_string(files) + " files in " + std::to_string(filesByModule.size()) + " modules");
		}

		void ModuleChildren(Connection& connection, const std::string& repositoryId, const std::string& module, const AtlasLimits& limits,
			AtlasNode& node)
		{
			// Classes, then free functions; methods and members open from their class.
			Statement row = connection.Prepare("SELECT s.kind, s.qualified_name, f.rel_path, s.start_line FROM symbols s "
				"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND s.is_definition = 1 AND s.parent_symbol_id IS NULL "
				"AND s.kind IN ('class', 'struct', 'template', 'function') AND (?2 = '.' OR f.rel_path LIKE ?2 || '/%') "
				"ORDER BY s.kind = 'function', s.qualified_name");
			row.Bind(1, repositoryId).Bind(2, module);
			std::map<std::string, bool> seenFiles;
			while (row.Step())
			{
				const std::string relPath = row.Text(2);
				if (AtlasModuleOf(relPath) != module)
					continue;   // a deeper module of its own
				seenFiles.emplace(relPath, true);
				if (static_cast<int>(node.children.size()) >= limits.children)
				{
					node.more = true;
					continue;
				}
				node.children.push_back({ TreeKind(row.Text(0)), row.Text(1), relPath, static_cast<int>(row.Int(3)), std::string(), row.Text(0) });
			}
			node.facts.push_back(std::to_string(seenFiles.size()) + " files with code");
		}

		void ClassChildren(Connection& connection, const std::string& repositoryId, const std::string& className, const Definition& definition,
			const AtlasLimits& limits, AtlasNode& node)
		{
			const auto names = [&](const char* sql)
			{
				std::vector<std::string> found;
				Statement row = connection.Prepare(sql);
				row.Bind(1, repositoryId).Bind(2, definition.id);
				while (row.Step())
					found.push_back(row.Text(0));
				return found;
			};
			const std::vector<std::string> bases = names("SELECT s.qualified_name FROM graph_edges e JOIN symbols s ON s.id = e.dst_id "
				"WHERE e.repo_id = ?1 AND e.type = 'INHERITS' AND e.src_id = ?2 ORDER BY s.qualified_name");
			const std::vector<std::string> derived = names("SELECT s.qualified_name FROM graph_edges e JOIN symbols s ON s.id = e.src_id "
				"WHERE e.repo_id = ?1 AND e.type = 'INHERITS' AND e.dst_id = ?2 ORDER BY s.qualified_name");
			for (const std::string& base : bases)
				node.children.push_back({ "class", base, std::string(), 0, "base", std::string() });
			for (const std::string& child : derived)
				node.children.push_back({ "class", child, std::string(), 0, "derived", std::string() });

			// Members by name, Class::x, in the order the class declares them (a range on the qualified-name index;
			// ';' follows ':'). Nested scopes, Class::Inner::x, open from Inner. Data members stay off the tree: they show
			// under the functions that use them.
			Statement row = connection.Prepare("SELECT m.kind, m.qualified_name, f.rel_path, m.start_line, COALESCE(m.signature, '') "
				"FROM symbols m JOIN files f ON f.id = m.file_id WHERE m.repo_id = ?1 AND m.qualified_name >= ?2 || '::' "
				"AND m.qualified_name < ?2 || ':;' AND m.kind <> 'field' ORDER BY m.is_definition, m.start_line");
			row.Bind(1, repositoryId).Bind(2, className);
			std::map<std::string, bool> seen;
			while (row.Step())
			{
				const std::string name = row.Text(1);
				if (name.find("::", className.size() + 2) != std::string::npos || !seen.emplace(name, true).second)
					continue;   // deeper scopes, and a definition after its declaration
				if (static_cast<int>(node.children.size()) >= limits.children)
				{
					node.more = true;
					break;
				}
				node.children.push_back({ TreeKind(row.Text(0)), name, row.Text(2), static_cast<int>(row.Int(3)), std::string(), row.Text(4) });
			}
			if (!bases.empty())
				node.facts.push_back("Derived from " + std::to_string(bases.size()) + (bases.size() == 1 ? " class" : " classes"));
			if (!derived.empty())
				node.facts.push_back(std::to_string(derived.size()) + (derived.size() == 1 ? " class derives" : " classes derive") + " from it");
		}

		void AddRows(const std::vector<GraphRow>& rows, const std::string& kind, const AtlasLimits& limits, AtlasNode& node)
		{
			for (const GraphRow& row : rows)
			{
				if (static_cast<int>(node.children.size()) >= limits.children)
				{
					node.more = true;
					return;
				}
				node.children.push_back({ kind, row.name, row.relPath, row.line, LinkLabel(row.detail), std::string() });
			}
		}

		void AddUses(const std::vector<GraphRow>& rows, Lines& lines, const AtlasLimits& limits, AtlasNode& node)
		{
			for (const GraphRow& row : rows)
			{
				if (static_cast<int>(node.usedBy.size()) >= limits.uses)
					break;
				AtlasUse use{ row.name, row.relPath, row.line, LinkLabel(row.detail), (std::max)(row.line - limits.contextLines, 1), {} };
				use.lines = lines.Range(row.relPath, use.firstLine, row.line + limits.contextLines);
				node.usedBy.push_back(std::move(use));
			}
		}
	}

	AtlasNode ReadAtlasNode(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& kind, const std::string& requested, double minConfidence, const AtlasLimits& limits)
	{
		AtlasNode node;
		node.item = { kind, requested, std::string(), 0, std::string(), std::string() };
		Connection& connection = database.ForThisThread();
		if (kind == "repository")
		{
			RepositoryChildren(connection, repositoryId, node);
			return node;
		}
		if (kind == "module")
		{
			ModuleChildren(connection, repositoryId, requested, limits, node);
			return node;
		}

		GraphQueries graph(database, minConfidence);
		std::string qualifiedName = requested;
		std::optional<Definition> definition = Find(connection, repositoryId, requested);
		if (!definition)
			if (const std::optional<GraphRow> located = graph.Locate(repositoryId, requested))   // a short name, typed or clicked
			{
				qualifiedName = located->name;
				definition = Find(connection, repositoryId, qualifiedName);
			}
		if (!definition)
		{
			node.error = "Not in the index: " + requested;
			return node;
		}
		const std::string& name = qualifiedName;
		node.item = { TreeKind(definition->kind), name, definition->relPath, definition->startLine, std::string(), definition->kind };
		node.facts.push_back(definition->relPath + ":" + std::to_string(definition->startLine) + "-" + std::to_string(definition->endLine) + ", "
			+ std::to_string(definition->endLine - definition->startLine + 1) + " lines");
		if (!definition->signature.empty())
			node.facts.insert(node.facts.begin(), definition->signature);

		Lines lines(root);
		const int last = (std::min)(definition->endLine, definition->startLine + limits.codeLines - 1);
		node.codeFirstLine = definition->startLine;
		node.code = lines.Range(definition->relPath, definition->startLine, last);
		node.codeCut = last < definition->endLine;

		if (node.item.kind == "class")
			ClassChildren(connection, repositoryId, name, *definition, limits, node);
		else if (node.item.kind == "field")
			AddUses(graph.UsersOf(repositoryId, name, limits.uses), lines, limits, node);
		else
		{
			AddRows(graph.CalleesOf(repositoryId, name, limits.children), "function", limits, node);
			AddRows(graph.MembersUsedBy(repositoryId, name, limits.children), "field", limits, node);
			AddUses(graph.CallersOf(repositoryId, name, limits.uses), lines, limits, node);
		}
		return node;
	}

	namespace
	{
		Json ItemToJson(const AtlasItem& item)
		{
			return { { "kind", item.kind }, { "name", item.name }, { "rel_path", item.relPath }, { "line", item.line }, { "how", item.how },
				{ "detail", item.detail } };
		}

		AtlasItem ItemFromJson(const Json& json)
		{
			return { json.value("kind", ""), json.value("name", ""), json.value("rel_path", ""), json.value("line", 0), json.value("how", ""),
				json.value("detail", "") };
		}
	}

	Json AtlasNodeToJson(const AtlasNode& node)
	{
		Json children = Json::array();
		for (const AtlasItem& child : node.children)
			children.push_back(ItemToJson(child));
		Json uses = Json::array();
		for (const AtlasUse& use : node.usedBy)
			uses.push_back({ { "user", use.user }, { "rel_path", use.relPath }, { "line", use.line }, { "how", use.how },
				{ "first_line", use.firstLine }, { "lines", use.lines } });
		return { { "item", ItemToJson(node.item) }, { "facts", node.facts }, { "children", children }, { "more", node.more },
			{ "code_first_line", node.codeFirstLine }, { "code", node.code }, { "code_cut", node.codeCut }, { "used_by", uses },
			{ "error", node.error } };
	}

	AtlasNode AtlasNodeFromJson(const Json& json)
	{
		AtlasNode node;
		node.item = ItemFromJson(json.value("item", Json::object()));
		node.facts = json.value("facts", std::vector<std::string>());
		for (const Json& child : json.value("children", Json::array()))
			node.children.push_back(ItemFromJson(child));
		node.more = json.value("more", false);
		node.codeFirstLine = json.value("code_first_line", 0);
		node.code = json.value("code", std::vector<std::string>());
		node.codeCut = json.value("code_cut", false);
		for (const Json& use : json.value("used_by", Json::array()))
			node.usedBy.push_back({ use.value("user", ""), use.value("rel_path", ""), use.value("line", 0), use.value("how", ""),
				use.value("first_line", 0), use.value("lines", std::vector<std::string>()) });
		node.error = json.value("error", "");
		return node;
	}
}
