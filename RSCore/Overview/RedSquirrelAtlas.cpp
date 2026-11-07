#include "RedSquirrelAtlas.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kModuleDepth = 2;
		constexpr int kTop = 12;

		std::vector<AtlasSymbol> Read(Statement& row)
		{
			std::vector<AtlasSymbol> symbols;
			while (row.Step())
				symbols.push_back({ row.Text(0), row.Text(1), static_cast<int>(row.Int(2)), static_cast<int>(row.Int(3)) });
			return symbols;
		}

		std::vector<AtlasSymbol> Ranked(Connection& connection, const std::string& repositoryId, double minConfidence, bool byCallee)
		{
			const std::string ranked = byCallee ? "dst_id" : "src_id";
			const std::string other = byCallee ? "src_id" : "dst_id";
			Statement row = connection.Prepare(
				"SELECT s.qualified_name, f.rel_path, s.start_line, COUNT(DISTINCT e." + other + ") AS hits FROM graph_edges e "
				"JOIN symbols s ON s.id = e." + ranked + " JOIN files f ON f.id = s.file_id "
				"WHERE e.repo_id = ? AND e.type = 'CALLS' AND e.confidence >= ? "
				"GROUP BY e." + ranked + " ORDER BY hits DESC, s.qualified_name LIMIT ?");
			row.Bind(1, repositoryId).Bind(2, minConfidence).Bind(3, kTop);
			return Read(row);
		}
	}

	std::string AtlasModuleOf(const std::string& relPath)
	{
		std::string module;
		std::size_t start = 0;
		for (int depth = 0; depth < kModuleDepth; ++depth)
		{
			const std::size_t slash = relPath.find('/', start);
			if (slash == std::string::npos)
				break;
			module = relPath.substr(0, slash);
			start = slash + 1;
		}
		return module.empty() ? "." : module;
	}

	Atlas BuildAtlas(Connection& connection, const std::string& repositoryId, double minConfidence)
	{
		Atlas atlas;
		std::map<std::string, AtlasModule> modules;
		Statement files = connection.Prepare(
			"SELECT f.rel_path, COUNT(s.id), SUM(CASE WHEN s.kind IN ('class', 'struct') THEN 1 ELSE 0 END) "
			"FROM files f LEFT JOIN symbols s ON s.file_id = f.id WHERE f.repo_id = ? GROUP BY f.id");
		files.Bind(1, repositoryId);
		while (files.Step())
		{
			AtlasModule& module = modules[AtlasModuleOf(files.Text(0))];
			module.files += 1;
			module.symbols += static_cast<int>(files.Int(1));
			module.classes += static_cast<int>(files.Int(2));
		}
		Statement includes = connection.Prepare(
			"SELECT source.rel_path, target.rel_path FROM graph_edges e JOIN files source ON source.id = e.src_id "
			"JOIN files target ON target.id = e.dst_id WHERE e.repo_id = ? AND e.type = 'INCLUDES'");
		includes.Bind(1, repositoryId);
		while (includes.Step())
		{
			const std::string from = AtlasModuleOf(includes.Text(0));
			const std::string to = AtlasModuleOf(includes.Text(1));
			if (from != to && modules.count(from) > 0)
				++modules[from].includes[to];
		}
		for (auto& [name, module] : modules)
		{
			module.name = name;
			atlas.modules.push_back(std::move(module));
		}
		atlas.mostCalled = Ranked(connection, repositoryId, minConfidence, true);
		atlas.mostCalling = Ranked(connection, repositoryId, minConfidence, false);
		Statement hierarchies = connection.Prepare(
			"SELECT s.qualified_name, f.rel_path, s.start_line, COUNT(*) AS derived FROM graph_edges e "
			"JOIN symbols s ON s.id = e.dst_id JOIN files f ON f.id = s.file_id WHERE e.repo_id = ? AND e.type = 'INHERITS' "
			"GROUP BY e.dst_id ORDER BY derived DESC, s.qualified_name LIMIT ?");
		hierarchies.Bind(1, repositoryId).Bind(2, kTop);
		atlas.hierarchies = Read(hierarchies);
		Statement entries = connection.Prepare(
			"SELECT s.qualified_name, f.rel_path, s.start_line, 0 FROM symbols s JOIN files f ON f.id = s.file_id "
			"WHERE s.repo_id = ? AND s.is_definition = 1 AND s.name IN ('main', 'wmain', 'WinMain', 'wWinMain', 'DllMain') "
			"ORDER BY f.rel_path");
		entries.Bind(1, repositoryId);
		atlas.entryPoints = Read(entries);
		return atlas;
	}
}
