#include "RedSquirrelGraphQueries.h"

#include <cstdio>
#include <set>
#include <tuple>

namespace redsquirrel
{
	// Parameters: ?1 repository, ?2 qualified name or path, ?3 minimum confidence, ?4 limit.
	namespace
	{
		std::string Depth(int depth)
		{
			return std::to_string(depth);
		}

		// Transitive calls in one direction; a cycle reaches a symbol at several depths, so each is
		// reported once at its shortest distance. The confidence floor applies at every hop.
		std::string HierarchySql(bool callers)
		{
			const char* from = callers ? "e.src_id" : "e.dst_id";
			const char* join = callers ? "e.dst_id" : "e.src_id";
			return std::string("WITH RECURSIVE walk(id, distance) AS (SELECT s.id, 0 FROM symbols s WHERE s.repo_id = ?1 AND s.qualified_name = ?2 "
				"UNION SELECT ") + from + ", walk.distance + 1 FROM graph_edges e JOIN walk ON " + join + " = walk.id "
				"WHERE e.type = 'CALLS' AND e.repo_id = ?1 AND e.confidence >= ?3 AND walk.distance < " + Depth(GraphQueries::kMaxCallDepth) + ") "
				"SELECT s.qualified_name, f.rel_path, s.start_line, 1.0, 'CALLS', 0, MIN(walk.distance), '' FROM walk "
				"JOIN symbols s ON s.id = walk.id JOIN files f ON f.id = s.file_id WHERE walk.distance > 0 GROUP BY s.id "
				"ORDER BY MIN(walk.distance), s.qualified_name LIMIT ?4";
		}

		std::string InheritanceSql(bool ancestors)
		{
			const char* from = ancestors ? "e.dst_id" : "e.src_id";
			const char* join = ancestors ? "e.src_id" : "e.dst_id";
			return std::string("WITH RECURSIVE walk(id, distance) AS (SELECT s.id, 0 FROM symbols s WHERE s.repo_id = ?1 AND s.qualified_name = ?2 "
				"UNION SELECT ") + from + ", walk.distance + 1 FROM graph_edges e JOIN walk ON " + join + " = walk.id "
				"WHERE e.type = 'INHERITS' AND walk.distance < " + Depth(GraphQueries::kMaxInheritDepth) + ") "
				"SELECT s.qualified_name, f.rel_path, s.start_line, 1.0, 'INHERITS', 0, walk.distance, '' FROM walk "
				"JOIN symbols s ON s.id = walk.id JOIN files f ON f.id = s.file_id WHERE walk.distance > 0 ORDER BY walk.distance LIMIT ?4";
		}
	}

	std::string GraphFact::Render() const
	{
		std::string text = subject + " " + relation + " " + object;
		if (confidence < 0.99)
		{
			char suffix[32];
			std::snprintf(suffix, sizeof(suffix), " (confidence %.2f)", confidence);
			text += suffix;
		}
		return text;
	}

	std::vector<GraphRow> GraphQueries::Rows(const std::string& sql, const std::string& repositoryId, const std::string& subject,
		int limit, int columns)
	{
		Statement row = database.ForThisThread().Prepare(sql);
		const int parameters = row.ParameterCount();   // a query names only what it uses
		row.Bind(1, repositoryId).Bind(2, subject);
		if (parameters >= 3)
			row.Bind(3, minConfidence);
		if (parameters >= 4)
			row.Bind(4, limit);
		std::vector<GraphRow> rows;
		while (row.Step())
		{
			GraphRow result;
			result.name = row.Text(0);
			result.relPath = columns > 1 ? row.Text(1) : std::string();
			result.line = columns > 2 ? static_cast<int>(row.Int(2)) : 0;
			result.confidence = columns > 3 ? row.Real(3) : 1.0;
			result.relation = columns > 4 ? row.Text(4) : std::string();
			result.outgoing = columns > 5 && row.Int(5) != 0;
			result.distance = columns > 6 ? static_cast<int>(row.Int(6)) : 0;
			result.detail = columns > 7 ? row.Text(7) : std::string();
			rows.push_back(std::move(result));
		}
		return rows;
	}

	// The symbol's ids come first in every query below (IN on the qualified-name index), then its links through
	// idx_edges_in/out. Written as a join, SQLite scanned every link of the type and checked names: 20 ms a step.
	// Who points at a symbol: start from the symbol and walk idx_edges_in. Written as "dst_id IN (...)", SQLite scanned every
	// edge of the type through the primary key (type, src_id, ...): 15 ms a field on llama.cpp instead of under 1.
	std::vector<GraphRow> GraphQueries::CallersOf(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		// One row per calling function, so a function that calls fifty times cannot push every other caller out of the limit;
		// line and resolution come from its strongest call (SQLite takes them from the MAX row).
		return Rows("SELECT caller.qualified_name, f.rel_path, e.line, MAX(e.confidence), 'CALLS', 0, 1, e.resolution FROM symbols callee "
			"CROSS JOIN graph_edges e ON e.dst_id = callee.id JOIN symbols caller ON caller.id = e.src_id JOIN files f ON f.id = caller.file_id "
			"WHERE callee.repo_id = ?1 AND callee.qualified_name = ?2 AND e.type = 'CALLS' AND e.repo_id = ?1 AND e.confidence >= ?3 "
			"GROUP BY caller.id ORDER BY MAX(e.confidence) DESC, caller.qualified_name LIMIT ?4", repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::CalleesOf(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows("SELECT callee.qualified_name, f.rel_path, callee.start_line, MAX(e.confidence), 'CALLS', 1, 1, e.resolution FROM graph_edges e "
			"JOIN symbols caller ON caller.id = e.src_id JOIN symbols callee ON callee.id = e.dst_id JOIN files f ON f.id = callee.file_id "
			"WHERE e.type = 'CALLS' AND e.repo_id = ?1 AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) AND e.confidence >= ?3 "
			"GROUP BY callee.id ORDER BY MAX(e.confidence) DESC, callee.qualified_name LIMIT ?4", repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::UsersOf(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows("SELECT user.qualified_name, f.rel_path, MIN(e.line), MAX(e.confidence), 'USES', 0, 1, "
			"CASE WHEN MAX(e.resolution = 'writes') THEN 'writes' ELSE 'reads' END FROM symbols member "
			"CROSS JOIN graph_edges e ON e.dst_id = member.id JOIN symbols user ON user.id = e.src_id JOIN files f ON f.id = user.file_id "
			"WHERE member.repo_id = ?1 AND member.qualified_name = ?2 AND e.type = 'USES' AND e.repo_id = ?1 AND e.confidence >= ?3 "
			"GROUP BY user.id ORDER BY MAX(e.resolution = 'writes') DESC, user.qualified_name LIMIT ?4", repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::MembersUsedBy(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows("SELECT member.qualified_name, f.rel_path, member.start_line, MAX(e.confidence), 'USES', 1, 1, "
			"CASE WHEN MAX(e.resolution = 'writes') THEN 'writes' ELSE 'reads' END FROM graph_edges e "
			"JOIN symbols user ON user.id = e.src_id JOIN symbols member ON member.id = e.dst_id JOIN files f ON f.id = member.file_id "
			"WHERE e.type = 'USES' AND e.repo_id = ?1 AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) AND e.confidence >= ?3 "
			"GROUP BY member.id ORDER BY member.qualified_name LIMIT ?4", repositoryId, qualifiedName, limit, 8);
	}

	std::optional<GraphRow> GraphQueries::Locate(const std::string& repositoryId, const std::string& name)
	{
		std::vector<GraphRow> found = Rows("SELECT s.qualified_name, f.rel_path, s.start_line, 1.0, '', 0, 0, s.kind FROM symbols s "
			"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND (s.qualified_name = ?2 OR s.name = ?2 OR s.qualified_name LIKE '%::' || ?2) "
			"ORDER BY s.qualified_name = ?2 DESC, s.qualified_name LIKE '%::' || ?2 DESC, s.is_definition DESC, "
			"s.kind IN ('class', 'struct', 'function', 'method') DESC LIMIT ?4",
			repositoryId, name, 1, 8);
		if (found.empty())
			return std::nullopt;
		return found.front();
	}

	std::vector<GraphRow> GraphQueries::CallHierarchy(const std::string& repositoryId, const std::string& qualifiedName, bool callers, int limit)
	{
		return Rows(HierarchySql(callers), repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::ClassAncestors(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows(InheritanceSql(true), repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::ClassDescendants(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows(InheritanceSql(false), repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::ClassMethods(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows("SELECT m.qualified_name, f.rel_path, m.start_line, 1.0, 'CONTAINS', 1, 1, COALESCE(m.signature, '') FROM graph_edges e "
			"JOIN symbols c ON c.id = e.src_id JOIN symbols m ON m.id = e.dst_id JOIN files f ON f.id = m.file_id "
			"WHERE e.type = 'CONTAINS' AND e.repo_id = ?1 AND e.src_id IN (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) AND m.kind IN ('function', 'method') "
			"ORDER BY m.start_line LIMIT ?4", repositoryId, qualifiedName, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::FileSymbols(const std::string& repositoryId, const std::string& relPath, int limit)
	{
		return Rows("SELECT s.qualified_name, f.rel_path, s.start_line, 1.0, '', 0, s.end_line, s.kind FROM symbols s JOIN files f ON f.id = s.file_id "
			"WHERE f.repo_id = ?1 AND lower(f.rel_path) = lower(?2) ORDER BY s.start_line LIMIT ?4", repositoryId, relPath, limit, 8);
	}

	std::vector<GraphRow> GraphQueries::IncludedBy(const std::string& repositoryId, const std::string& relPath, int limit)
	{
		return Rows("SELECT source.rel_path, source.rel_path, e.line, 1.0, 'INCLUDES', 0 FROM graph_edges e JOIN files source ON source.id = e.src_id "
			"JOIN files target ON target.id = e.dst_id WHERE e.type = 'INCLUDES' AND e.repo_id = ?1 AND lower(target.rel_path) = lower(?2) "
			"ORDER BY source.rel_path LIMIT ?4", repositoryId, relPath, limit, 6);
	}

	std::vector<GraphRow> GraphQueries::IncludesOf(const std::string& repositoryId, const std::string& relPath, int limit)
	{
		return Rows("SELECT target.rel_path, target.rel_path, e.line, 1.0, 'INCLUDES', 1 FROM graph_edges e JOIN files source ON source.id = e.src_id "
			"JOIN files target ON target.id = e.dst_id WHERE e.type = 'INCLUDES' AND e.repo_id = ?1 AND lower(source.rel_path) = lower(?2) "
			"ORDER BY target.rel_path LIMIT ?4", repositoryId, relPath, limit, 6);
	}

	std::vector<GraphRow> GraphQueries::Neighbourhood(const std::string& repositoryId, const std::string& qualifiedName, int limit)
	{
		return Rows("WITH me AS (SELECT id FROM symbols WHERE repo_id = ?1 AND qualified_name = ?2) "
			"SELECT other.qualified_name, f.rel_path, e.line, e.confidence, e.type, 1 FROM graph_edges e JOIN me ON e.src_id = me.id "
			"JOIN symbols other ON other.id = e.dst_id JOIN files f ON f.id = other.file_id "
			"WHERE e.type IN ('CALLS', 'INHERITS', 'CONTAINS') AND e.confidence >= ?3 "
			"UNION ALL SELECT other.qualified_name, f.rel_path, e.line, e.confidence, e.type, 0 FROM graph_edges e JOIN me ON e.dst_id = me.id "
			"JOIN symbols other ON other.id = e.src_id JOIN files f ON f.id = other.file_id "
			"WHERE e.type IN ('CALLS', 'INHERITS', 'CONTAINS') AND e.confidence >= ?3 LIMIT ?4", repositoryId, qualifiedName, limit, 6);
	}

	namespace
	{
		// A LIKE pattern that means the text itself: % and _ and the escape character are escaped (the query says ESCAPE '\').
		std::string LikeText(const std::string& text)
		{
			std::string escaped;
			for (const char letter : text)
			{
				if (letter == '%' || letter == '_' || letter == '\\')
					escaped.push_back('\\');
				escaped.push_back(letter);
			}
			return escaped;
		}
	}

	std::vector<std::string> GraphQueries::FilesWithStem(const std::string& repositoryId, const std::string& stem)
	{
		std::vector<std::string> paths;
		if (stem.empty())
			return paths;
		// The path ends in "<stem>.<extension>": LIKE finds the candidates (it also finds "xstem.cpp" and "stem.test.cpp"), the compare below keeps the exact ones.
		for (const GraphRow& row : Rows("SELECT f.rel_path FROM files f WHERE f.repo_id = ?1 AND f.rel_path LIKE ?2 ESCAPE '\\' ORDER BY f.rel_path LIMIT ?4",
			repositoryId, "%" + LikeText(stem) + ".%", -1, 1))
		{
			const std::size_t slash = row.name.find_last_of('/');
			const std::string name = (slash == std::string::npos ? row.name : row.name.substr(slash + 1));
			const std::size_t dot = name.find_last_of('.');
			if ((dot == std::string::npos ? name : name.substr(0, dot)) == stem)
				paths.push_back(row.name);
		}
		return paths;
	}

	std::vector<std::string> GraphQueries::TestFiles(const std::string& repositoryId)
	{
		std::vector<std::string> paths;
		for (const GraphRow& row : Rows("SELECT f.rel_path FROM files f WHERE f.repo_id = ?1 AND lower(f.rel_path) LIKE ?2 ORDER BY f.rel_path LIMIT ?4",
			repositoryId, "%test%", -1, 1))
			paths.push_back(row.name);
		return paths;
	}

	FileImpact GraphQueries::ImpactOfFile(const std::string& repositoryId, const std::string& relPath, int limit)
	{
		FileImpact impact;
		for (const GraphRow& row : Rows("WITH RECURSIVE walk(id, distance) AS (SELECT f.id, 0 FROM files f WHERE f.repo_id = ?1 AND lower(f.rel_path) = lower(?2) "
			"UNION SELECT e.src_id, walk.distance + 1 FROM graph_edges e JOIN walk ON e.dst_id = walk.id "
			"WHERE e.type = 'INCLUDES' AND walk.distance < " + Depth(kMaxIncludeDepth) + ") "
			"SELECT DISTINCT f.rel_path FROM walk JOIN files f ON f.id = walk.id WHERE walk.distance > 0 ORDER BY f.rel_path LIMIT ?4",
			repositoryId, relPath, limit, 1))
			impact.dependentFiles.push_back(row.name);
		for (const GraphRow& row : Rows("SELECT DISTINCT caller.qualified_name FROM graph_edges e JOIN symbols callee ON callee.id = e.dst_id "
			"JOIN symbols caller ON caller.id = e.src_id JOIN files cf ON cf.id = callee.file_id WHERE e.type = 'CALLS' AND e.repo_id = ?1 "
			"AND lower(cf.rel_path) = lower(?2) AND caller.file_id <> callee.file_id AND e.confidence >= ?3 ORDER BY caller.qualified_name LIMIT ?4",
			repositoryId, relPath, limit, 1))
			impact.externalCallers.push_back(row.name);
		return impact;
	}

	std::vector<GraphFact> GraphQueries::FactsAround(const std::string& repositoryId, const std::vector<std::string>& qualifiedNames,
		int maxFacts, std::vector<std::string>* neighbourNames, int perSymbol)
	{
		std::vector<GraphFact> facts;
		std::set<std::tuple<std::string, std::string, std::string>> seen;
		for (const std::string& name : qualifiedNames)
		{
			for (const GraphRow& row : Neighbourhood(repositoryId, name, perSymbol))
			{
				if (static_cast<int>(facts.size()) >= maxFacts)
					return facts;
				if (row.name.empty())
					continue;
				const std::string& subject = row.outgoing ? name : row.name;
				const std::string& object = row.outgoing ? row.name : name;
				if (!seen.insert({ subject, row.relation, object }).second)
					continue;
				facts.push_back({ subject, row.relation, object, row.confidence, row.relPath, row.line });
				if (neighbourNames)
					neighbourNames->push_back(row.name);
			}
		}
		return facts;
	}
}
