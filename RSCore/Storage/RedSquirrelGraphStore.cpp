#include "RedSquirrelGraphStore.h"

#include <cmath>
#include <unordered_map>

namespace redsquirrel
{
	namespace
	{
		std::string EdgeKey(const std::string& type, const std::string& source, const std::string& target, int line)
		{
			return (type + '\x1f' + source + '\x1f' + target + '\x1f' + std::to_string(line));
		}

		std::string ReferenceKey(const std::string& symbol, const std::string& file, int line, const std::string& kind)
		{
			return (symbol + '\x1f' + file + '\x1f' + std::to_string(line) + '\x1f' + kind);
		}

		bool Same(double first, double second)
		{
			return std::fabs(first - second) < 1e-9;
		}

		void BindOptional(Statement& statement, int index, const std::string& value)
		{
			if (value.empty())
				statement.BindNull(index);
			else
				statement.Bind(index, value);
		}
	}

	SyncCounts GraphStore::SyncEdges(const std::string& repositoryId, const std::vector<GraphEdge>& edges)
	{
		struct Stored { double confidence; std::string resolution; std::string access; std::string type; std::string source; std::string target; int line; };
		Connection& connection = database.ForThisThread();
		std::unordered_map<std::string, Stored> stored;
		Statement row = connection.Prepare(
			"SELECT type, src_id, dst_id, line, confidence, resolution, access FROM graph_edges WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		while (row.Step())
		{
			Stored edge{ row.Real(4), row.Text(5), row.Text(6), row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)) };
			stored.emplace(EdgeKey(edge.type, edge.source, edge.target, edge.line), std::move(edge));
		}

		SyncCounts counts;
		Transaction transaction(connection);
		Statement upsert = connection.Prepare(
			"INSERT INTO graph_edges(repo_id, type, src_id, dst_id, line, confidence, resolution, access) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(type, src_id, dst_id, line) DO UPDATE SET "
			"repo_id = excluded.repo_id, confidence = excluded.confidence, resolution = excluded.resolution, access = excluded.access");
		for (const GraphEdge& edge : edges)
		{
			const auto found = stored.find(EdgeKey(edge.type, edge.sourceId, edge.targetId, edge.line));
			const bool known = found != stored.end();
			if (known && Same(found->second.confidence, edge.confidence) && found->second.resolution == edge.resolution &&
				found->second.access == edge.access)
			{
				stored.erase(found);
				continue;
			}
			if (known)
			{
				stored.erase(found);
				++counts.changed;
			}
			else
				++counts.added;
			upsert.Bind(1, repositoryId).Bind(2, edge.type).Bind(3, edge.sourceId).Bind(4, edge.targetId).Bind(5, edge.line)
				.Bind(6, edge.confidence);
			BindOptional(upsert, 7, edge.resolution);
			BindOptional(upsert, 8, edge.access);
			upsert.Run();
			upsert.Reset();
		}
		Statement remove = connection.Prepare("DELETE FROM graph_edges WHERE type = ? AND src_id = ? AND dst_id = ? AND line = ?");
		for (const auto& [key, edge] : stored)   // what is left was not produced again
		{
			remove.Bind(1, edge.type).Bind(2, edge.source).Bind(3, edge.target).Bind(4, edge.line).Run();
			remove.Reset();
			++counts.removed;
		}
		transaction.Commit();
		counts.total = static_cast<int>(edges.size());
		return counts;
	}

	SyncCounts GraphStore::SyncReferences(const std::string& repositoryId, const std::vector<SymbolReference>& references)
	{
		struct Stored { double confidence; std::string enclosing; std::string resolution; SymbolReference key; };
		Connection& connection = database.ForThisThread();
		std::unordered_map<std::string, Stored> stored;
		Statement row = connection.Prepare(
			"SELECT symbol_id, file_id, line, kind, enclosing_id, confidence, resolution FROM symbol_references WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		while (row.Step())
		{
			SymbolReference key{ row.Text(0), row.Text(1), static_cast<int>(row.Int(2)), row.Text(3), "", 1.0, "" };
			stored.emplace(ReferenceKey(key.symbolId, key.fileId, key.line, key.kind),
				Stored{ row.Real(5), row.Text(4), row.Text(6), std::move(key) });
		}

		SyncCounts counts;
		Transaction transaction(connection);
		Statement upsert = connection.Prepare(
			"INSERT INTO symbol_references(repo_id, symbol_id, file_id, line, kind, enclosing_id, confidence, resolution) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(repo_id, symbol_id, file_id, line, kind) DO UPDATE SET "
			"enclosing_id = excluded.enclosing_id, confidence = excluded.confidence, resolution = excluded.resolution");
		for (const SymbolReference& reference : references)
		{
			const auto found = stored.find(ReferenceKey(reference.symbolId, reference.fileId, reference.line, reference.kind));
			const bool known = found != stored.end();
			if (known && Same(found->second.confidence, reference.confidence) && found->second.enclosing == reference.enclosingId &&
				found->second.resolution == reference.resolution)
			{
				stored.erase(found);
				continue;
			}
			if (known)
			{
				stored.erase(found);
				++counts.changed;
			}
			else
				++counts.added;
			upsert.Bind(1, repositoryId).Bind(2, reference.symbolId).Bind(3, reference.fileId).Bind(4, reference.line)
				.Bind(5, reference.kind);
			BindOptional(upsert, 6, reference.enclosingId);
			upsert.Bind(7, reference.confidence);
			BindOptional(upsert, 8, reference.resolution);
			upsert.Run();
			upsert.Reset();
		}
		Statement remove = connection.Prepare(
			"DELETE FROM symbol_references WHERE repo_id = ? AND symbol_id = ? AND file_id = ? AND line = ? AND kind = ?");
		for (const auto& [key, reference] : stored)
		{
			remove.Bind(1, repositoryId).Bind(2, reference.key.symbolId).Bind(3, reference.key.fileId).Bind(4, reference.key.line)
				.Bind(5, reference.key.kind).Run();
			remove.Reset();
			++counts.removed;
		}
		transaction.Commit();
		counts.total = static_cast<int>(references.size());
		return counts;
	}

	int GraphStore::EdgeCount(const std::string& repositoryId, const std::string& type)
	{
		Statement row = database.ForThisThread().Prepare(type.empty()
			? "SELECT COUNT(*) FROM graph_edges WHERE repo_id = ?"
			: "SELECT COUNT(*) FROM graph_edges WHERE repo_id = ? AND type = ?");
		row.Bind(1, repositoryId);
		if (!type.empty())
			row.Bind(2, type);
		row.Step();
		return static_cast<int>(row.Int(0));
	}

	std::vector<GraphEdge> GraphStore::Edges(const char* column, const std::string& id, const std::string& type, int limit)
	{
		Statement row = database.ForThisThread().Prepare(
			"SELECT type, src_id, dst_id, line, confidence, resolution, access FROM graph_edges WHERE " + std::string(column) +
			" = ? AND (? = '' OR type = ?) ORDER BY confidence DESC, line LIMIT ?");
		row.Bind(1, id).Bind(2, type).Bind(3, type).Bind(4, limit);
		std::vector<GraphEdge> edges;
		while (row.Step())
			edges.push_back({ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), row.Real(4), row.Text(5), row.Text(6) });
		return edges;
	}

	std::vector<GraphEdge> GraphStore::EdgesFrom(const std::string& sourceId, const std::string& type, int limit)
	{
		return Edges("src_id", sourceId, type, limit);
	}

	std::vector<GraphEdge> GraphStore::EdgesTo(const std::string& targetId, const std::string& type, int limit)
	{
		return Edges("dst_id", targetId, type, limit);
	}
}
