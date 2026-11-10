#include "RedSquirrelGraphStore.h"

#include "RedSquirrelLog.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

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

		constexpr const char* kResolverRow = "*resolver*";   // a row of graph_file_hashes that holds the resolver version

		// A group's fingerprint: a hash of each row, added up, so the order rows come in does not matter.
		struct Fingerprint
		{
			std::uint64_t sum = 0;
			std::uint64_t count = 0;

			void Add(std::initializer_list<std::string_view> fields)
			{
				std::uint64_t hash = 1469598103934665603ULL;   // FNV-1a over the fields, then mixed
				for (const std::string_view field : fields)
				{
					for (const char character : field)
						hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
					hash = (hash ^ 0x1fU) * 1099511628211ULL;
				}
				hash ^= hash >> 33;
				hash *= 0xff51afd7ed558ccdULL;
				hash ^= hash >> 33;
				sum += hash;
				++count;
			}

			std::string Text() const
			{
				char text[40];
				std::snprintf(text, sizeof(text), "%016" PRIx64 "-%" PRIu64, sum, count);
				return text;
			}
		};

		std::string Number(double value)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.6f", value);
			return text;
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
			"SELECT type, src_id, dst_id, line, confidence, resolution, access, file_id FROM graph_edges WHERE " + std::string(column) +
			" = ? AND (? = '' OR type = ?) ORDER BY confidence DESC, line LIMIT ?");
		row.Bind(1, id).Bind(2, type).Bind(3, type).Bind(4, limit);
		std::vector<GraphEdge> edges;
		while (row.Step())
			edges.push_back({ row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)), row.Real(4), row.Text(5), row.Text(6), row.Text(7) });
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

	std::string GraphStore::ResolverVersion(const std::string& repositoryId)
	{
		Statement row = database.ForThisThread().Prepare(
			"SELECT edges_hash FROM graph_file_hashes WHERE repo_id = ? AND file_id = ?");
		row.Bind(1, repositoryId).Bind(2, kResolverRow);
		return row.Step() ? row.Text(0) : std::string();
	}

	SyncCounts GraphStore::SyncGraph(const std::string& repositoryId, const std::vector<GraphEdge>& edges,
		const std::vector<SymbolReference>& references, SyncCounts& referenceCounts, const std::string& resolverVersion,
		const std::function<bool()>& cancelled)
	{
		struct Group
		{
			Fingerprint edges;
			Fingerprint references;
			std::vector<const GraphEdge*> edgeRows;
			std::vector<const SymbolReference*> referenceRows;
		};
		std::map<std::string, Group> groups;   // by file id
		for (const GraphEdge& edge : edges)
		{
			Group& group = groups[edge.fileId];
			group.edges.Add({ edge.type, edge.sourceId, edge.targetId, std::to_string(edge.line), Number(edge.confidence), edge.resolution, edge.access });
			group.edgeRows.push_back(&edge);
		}
		for (const SymbolReference& reference : references)
		{
			Group& group = groups[reference.fileId];
			group.references.Add({ reference.symbolId, std::to_string(reference.line), reference.kind, reference.enclosingId,
				Number(reference.confidence), reference.resolution });
			group.referenceRows.push_back(&reference);
		}

		Connection& connection = database.ForThisThread();
		std::unordered_map<std::string, std::pair<std::string, std::string>> stored;   // file -> (edges, references)
		Statement read = connection.Prepare("SELECT file_id, edges_hash, references_hash FROM graph_file_hashes WHERE repo_id = ?");
		read.Bind(1, repositoryId);
		while (read.Step())
			if (read.Text(0) != kResolverRow)
				stored.emplace(read.Text(0), std::make_pair(read.Text(1), read.Text(2)));

		SyncCounts edgeCounts;
		referenceCounts = {};
		std::vector<std::string> rebuild;   // index definitions to create again after a bulk load
		// The indexes come back however this ends (done, Stop, an error), after the open part is rolled back.
		struct RebuildIndexes
		{
			Connection& connection;
			std::vector<std::string>& definitions;
			~RebuildIndexes()
			{
				for (std::string definition : definitions)
					try
					{
						for (const char* create : { "CREATE INDEX ", "CREATE UNIQUE INDEX " })
							if (definition.rfind(create, 0) == 0)
								definition.insert(std::char_traits<char>::length(create), "IF NOT EXISTS ");
						connection.Execute(definition);
					}
					catch (const DatabaseError& problem)
					{
						Log(LogLevel::Error, std::string("Graph: an index was not rebuilt: ") + problem.what());
					}
			}
		} rebuildIndexes{ connection, rebuild };
		// Written in parts of about 50,000 rows, each its own transaction: the chat and the Atlas write between
		// the parts instead of waiting for one long write. A run stopped half way keeps the parts written, and
		// their fingerprints let the next run carry on from there.
		// A large page cache for this write only: the edge and reference tables with their unique keys are far
		// bigger than SQLite's default 2 MB, and a cache that holds them saves most of the disk reads.
		connection.Execute("PRAGMA cache_size=-262144");
		struct DefaultCache
		{
			Connection& connection;
			~DefaultCache()
			{
				try { connection.Execute("PRAGMA cache_size=-2000"); } catch (const DatabaseError&) {}
			}
		} defaultCache{ connection };
		constexpr int kRowsPerPart = 50000;
		int rowsInPart = 0;
		std::optional<Transaction> transaction;
		transaction.emplace(connection);
		if (stored.empty())
		{
			// The first run, or rows from before files were remembered: replace everything once. Loading without
			// the indexes and building them once at the end is several times faster than keeping them up to date.
			connection.Prepare("DELETE FROM graph_edges WHERE repo_id = ?").Bind(1, repositoryId).Run();
			connection.Prepare("DELETE FROM symbol_references WHERE repo_id = ?").Bind(1, repositoryId).Run();
			std::vector<std::string> names;
			Statement indexes = connection.Prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND sql IS NOT NULL "
				"AND tbl_name IN ('graph_edges', 'symbol_references')");
			while (indexes.Step())
			{
				names.push_back(indexes.Text(0));
				rebuild.push_back(indexes.Text(1));
			}
			for (const std::string& name : names)
				connection.Execute("DROP INDEX \"" + name + "\"");
		}
		Statement insertEdge = connection.Prepare(
			"INSERT INTO graph_edges(repo_id, type, src_id, dst_id, line, confidence, resolution, access, file_id) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(type, src_id, dst_id, line) DO UPDATE SET "
			"repo_id = excluded.repo_id, confidence = excluded.confidence, resolution = excluded.resolution, "
			"access = excluded.access, file_id = excluded.file_id");
		Statement insertReference = connection.Prepare(
			"INSERT INTO symbol_references(repo_id, symbol_id, file_id, line, kind, enclosing_id, confidence, resolution) "
			"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(repo_id, symbol_id, file_id, line, kind) DO UPDATE SET "
			"enclosing_id = excluded.enclosing_id, confidence = excluded.confidence, resolution = excluded.resolution");
		const auto forFile = [&repositoryId](Statement& statement, const std::string& fileId)
		{
			statement.Bind(1, repositoryId).Bind(2, fileId).Run();
			statement.Reset();
		};
		Statement dropEdges = connection.Prepare("DELETE FROM graph_edges WHERE repo_id = ? AND file_id = ?");
		Statement dropReferences = connection.Prepare("DELETE FROM symbol_references WHERE repo_id = ? AND file_id = ?");
		Statement saveHash = connection.Prepare(
			"INSERT INTO graph_file_hashes(repo_id, file_id, edges_hash, references_hash) VALUES (?, ?, ?, ?) "
			"ON CONFLICT(repo_id, file_id) DO UPDATE SET edges_hash = excluded.edges_hash, references_hash = excluded.references_hash");
		for (const auto& [fileId, group] : groups)
		{
			if (cancelled && cancelled())
				return edgeCounts;   // Stop: the transaction rolls back, the stored graph stays as it was
			const std::string edgesHash = group.edges.Text();
			const std::string referencesHash = group.references.Text();
			const auto before = stored.find(fileId);
			const bool edgesSame = before != stored.end() && before->second.first == edgesHash;
			const bool referencesSame = before != stored.end() && before->second.second == referencesHash;
			if (!edgesSame)
			{
				if (before != stored.end())
					forFile(dropEdges, fileId);
				for (const GraphEdge* edge : group.edgeRows)
				{
					insertEdge.Bind(1, repositoryId).Bind(2, edge->type).Bind(3, edge->sourceId).Bind(4, edge->targetId).Bind(5, edge->line)
						.Bind(6, edge->confidence);
					BindOptional(insertEdge, 7, edge->resolution);
					BindOptional(insertEdge, 8, edge->access);
					BindOptional(insertEdge, 9, edge->fileId);
					insertEdge.Run();
					insertEdge.Reset();
				}
				edgeCounts.changed += static_cast<int>(group.edgeRows.size());
			}
			if (!referencesSame)
			{
				if (before != stored.end())
					forFile(dropReferences, fileId);
				for (const SymbolReference* reference : group.referenceRows)
				{
					insertReference.Bind(1, repositoryId).Bind(2, reference->symbolId).Bind(3, reference->fileId).Bind(4, reference->line)
						.Bind(5, reference->kind);
					BindOptional(insertReference, 6, reference->enclosingId);
					insertReference.Bind(7, reference->confidence);
					BindOptional(insertReference, 8, reference->resolution);
					insertReference.Run();
					insertReference.Reset();
				}
				referenceCounts.changed += static_cast<int>(group.referenceRows.size());
			}
			if (!edgesSame || !referencesSame)
			{
				saveHash.Bind(1, repositoryId).Bind(2, fileId).Bind(3, edgesHash).Bind(4, referencesHash).Run();
				saveHash.Reset();
				rowsInPart += static_cast<int>((edgesSame ? 0 : group.edgeRows.size()) + (referencesSame ? 0 : group.referenceRows.size()));
			}
			if (before != stored.end())
				stored.erase(before);
			if (rowsInPart >= kRowsPerPart)
			{
				transaction->Commit();
				transaction.emplace(connection);
				rowsInPart = 0;
			}
		}
		Statement dropHash = connection.Prepare("DELETE FROM graph_file_hashes WHERE repo_id = ? AND file_id = ?");
		for (const auto& [fileId, hashes] : stored)   // files that produce nothing any more
		{
			forFile(dropEdges, fileId);
			forFile(dropReferences, fileId);
			forFile(dropHash, fileId);
			++edgeCounts.removed;
		}
		saveHash.Bind(1, repositoryId).Bind(2, kResolverRow).Bind(3, resolverVersion).Bind(4, "").Run();
		saveHash.Reset();
		transaction->Commit();
		transaction.reset();
		Log(LogLevel::Info, "Graph: links written; building the indexes again");
		edgeCounts.total = static_cast<int>(edges.size());
		referenceCounts.total = static_cast<int>(references.size());
		return edgeCounts;
	}
}
