#include "RedSquirrelGraphStore.h"

#include "RedSquirrelLog.h"

#include <cinttypes>
#include <algorithm>
#include <cmath>
#include <iterator>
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

		// A first full write of a big graph goes in primary-key order with the secondary indexes taken away and built
		// afterwards. Symbol and file ids are hashes, so rows in file order land all over every b-tree: each short part then
		// dirtied nearly every page of four trees and the cost per row grew with the table. Sorted rows only append to
		// the primary key, and CREATE INDEX sorts once. The definitions equal migrations 0002, 0003 and 0013.
		constexpr std::size_t kBulkRows = 20000;
		struct IndexDefinition
		{
			const char* name;
			const char* sql;
		};
		const IndexDefinition kGraphIndexes[] = {
			{ "idx_edges_out", "CREATE INDEX IF NOT EXISTS idx_edges_out ON graph_edges(repo_id, type, src_id, confidence DESC)" },
			{ "idx_edges_in", "CREATE INDEX IF NOT EXISTS idx_edges_in  ON graph_edges(repo_id, type, dst_id, confidence DESC)" },
			{ "idx_edges_file", "CREATE INDEX IF NOT EXISTS idx_edges_file ON graph_edges(file_id)" },
			{ "idx_refs_symbol", "CREATE INDEX IF NOT EXISTS idx_refs_symbol ON symbol_references(repo_id, symbol_id, confidence DESC)" },
			{ "idx_refs_file", "CREATE INDEX IF NOT EXISTS idx_refs_file ON symbol_references(repo_id, file_id)" },
		};

		// Builds the indexes a stopped or failed bulk write left missing (a no-op when all are there).
		void EnsureGraphIndexes(Connection& connection)
		{
			Statement count = connection.Prepare(
				"SELECT COUNT(*) FROM sqlite_master WHERE type = 'index' AND name IN "
				"('idx_edges_out', 'idx_edges_in', 'idx_edges_file', 'idx_refs_symbol', 'idx_refs_file')");
			const bool complete = count.Step() && count.Int(0) == static_cast<std::int64_t>(std::size(kGraphIndexes));
			if (complete)
				return;
			for (const IndexDefinition& index : kGraphIndexes)
				connection.Execute(index.sql);
		}
	}

	SyncCounts GraphStore::SyncEdges(const std::string& repositoryId, const std::vector<GraphEdge>& edges)
	{
		struct Stored { double confidence; std::string resolution; std::string access; std::string type; std::string source; std::string target; int line; };
		Connection& reader = database.ForThisThread();   // the stored rows are read here; only the writer writes
		std::unordered_map<std::string, Stored> stored;
		Statement row = reader.Prepare(
			"SELECT type, src_id, dst_id, line, confidence, resolution, access FROM graph_edges WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		while (row.Step())
		{
			Stored edge{ row.Real(4), row.Text(5), row.Text(6), row.Text(0), row.Text(1), row.Text(2), static_cast<int>(row.Int(3)) };
			stored.emplace(EdgeKey(edge.type, edge.source, edge.target, edge.line), std::move(edge));
		}

		SyncCounts counts;
		database.WriteChunked("graph.edges", [&](Connection& connection)
		{   // one part: the edges of a repository change together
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
		});
		counts.total = static_cast<int>(edges.size());
		return counts;
	}

	SyncCounts GraphStore::SyncReferences(const std::string& repositoryId, const std::vector<SymbolReference>& references)
	{
		struct Stored { double confidence; std::string enclosing; std::string resolution; SymbolReference key; };
		Connection& reader = database.ForThisThread();
		std::unordered_map<std::string, Stored> stored;
		Statement row = reader.Prepare(
			"SELECT symbol_id, file_id, line, kind, enclosing_id, confidence, resolution FROM symbol_references WHERE repo_id = ?");
		row.Bind(1, repositoryId);
		while (row.Step())
		{
			SymbolReference key{ row.Text(0), row.Text(1), static_cast<int>(row.Int(2)), row.Text(3), "", 1.0, "" };
			stored.emplace(ReferenceKey(key.symbolId, key.fileId, key.line, key.kind),
				Stored{ row.Real(5), row.Text(4), row.Text(6), std::move(key) });
		}

		SyncCounts counts;
		database.WriteChunked("graph.references", [&](Connection& connection)
		{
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
		});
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

	void GraphStore::ForgetResolverVersion(const std::string& repositoryId)
	{
		database.Write("graph.forget", [&](Connection& connection)
		{
			connection.Prepare("DELETE FROM graph_file_hashes WHERE repo_id = ? AND file_id = ?").Bind(1, repositoryId).Bind(2, kResolverRow).Run();
		});
	}

	bool GraphStore::HasLinksFromOtherFiles(const std::string& repositoryId, const std::unordered_set<std::string>& fileIds)
	{
		Connection& connection = database.ForThisThread();
		Statement symbols = connection.Prepare("SELECT id FROM symbols WHERE file_id = ?");
		Statement other = connection.Prepare(
			"SELECT 1 FROM graph_edges WHERE repo_id = ? AND type = ? AND src_id = ? AND file_id <> ? LIMIT 1");
		for (const std::string& fileId : fileIds)
		{
			symbols.Bind(1, fileId);
			std::vector<std::string> ids;
			while (symbols.Step())
				ids.push_back(symbols.Text(0));
			symbols.Reset();
			for (const std::string& id : ids)
				for (const char* type : { EdgeType::kCalls, EdgeType::kInherits, EdgeType::kUses })
				{
					other.Bind(1, repositoryId).Bind(2, std::string(type)).Bind(3, id).Bind(4, fileId);
					const bool found = other.Step();
					other.Reset();
					if (found)
						return true;
				}
		}
		return false;
	}

	bool GraphStore::SyncGraphFiles(const std::string& repositoryId, const std::unordered_set<std::string>& fileIds,
		const std::vector<GraphEdge>& edges, const std::vector<SymbolReference>& references, const std::string& resolverVersion,
		const std::function<bool()>& cancelled)
	{
		struct Group
		{
			Fingerprint edges;
			Fingerprint references;
		};
		std::map<std::string, Group> groups;   // by file id
		for (const GraphEdge& edge : edges)
		{
			if (fileIds.count(edge.fileId) == 0)
				return false;
			groups[edge.fileId].edges.Add({ edge.type, edge.sourceId, edge.targetId, std::to_string(edge.line), Number(edge.confidence), edge.resolution, edge.access });
		}
		for (const SymbolReference& reference : references)
		{
			if (fileIds.count(reference.fileId) == 0)
				return false;
			groups[reference.fileId].references.Add({ reference.symbolId, std::to_string(reference.line), reference.kind, reference.enclosingId,
				Number(reference.confidence), reference.resolution });
		}
		struct StoppedWrite {};
		try
		{
			return database.WriteChunked("graph.files", [&](Connection& connection) -> bool
			{   // one part: the files' rows change together, or (stopped, collision) not at all
			Statement dropEdges = connection.Prepare("DELETE FROM graph_edges WHERE repo_id = ? AND file_id = ?");
			Statement dropReferences = connection.Prepare("DELETE FROM symbol_references WHERE repo_id = ? AND file_id = ?");
			Statement dropHash = connection.Prepare("DELETE FROM graph_file_hashes WHERE repo_id = ? AND file_id = ?");
			for (const std::string& fileId : fileIds)
			{
				for (Statement* drop : { &dropEdges, &dropReferences, &dropHash })
				{
					drop->Bind(1, repositoryId).Bind(2, fileId).Run();
					drop->Reset();
				}
			}
			// Plain inserts: a row that is already there belongs to a file that is not being replaced.
			Statement insertEdge = connection.Prepare(
				"INSERT INTO graph_edges(repo_id, type, src_id, dst_id, line, confidence, resolution, access, file_id) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)");
			for (const GraphEdge& edge : edges)
			{
				if (cancelled && cancelled())
					throw StoppedWrite();   // the part rolls back
				insertEdge.Bind(1, repositoryId).Bind(2, edge.type).Bind(3, edge.sourceId).Bind(4, edge.targetId).Bind(5, edge.line).Bind(6, edge.confidence);
				BindOptional(insertEdge, 7, edge.resolution);
				BindOptional(insertEdge, 8, edge.access);
				BindOptional(insertEdge, 9, edge.fileId);
				insertEdge.Run();
				insertEdge.Reset();
			}
			Statement insertReference = connection.Prepare(
				"INSERT INTO symbol_references(repo_id, symbol_id, file_id, line, kind, enclosing_id, confidence, resolution) "
				"VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
			for (const SymbolReference& reference : references)
			{
				insertReference.Bind(1, repositoryId).Bind(2, reference.symbolId).Bind(3, reference.fileId).Bind(4, reference.line).Bind(5, reference.kind);
				BindOptional(insertReference, 6, reference.enclosingId);
				insertReference.Bind(7, reference.confidence);
				BindOptional(insertReference, 8, reference.resolution);
				insertReference.Run();
				insertReference.Reset();
			}
			Statement saveHash = connection.Prepare(
				"INSERT INTO graph_file_hashes(repo_id, file_id, edges_hash, references_hash) VALUES (?, ?, ?, ?) "
				"ON CONFLICT(repo_id, file_id) DO UPDATE SET edges_hash = excluded.edges_hash, references_hash = excluded.references_hash");
			for (const auto& [fileId, group] : groups)
			{
				saveHash.Bind(1, repositoryId).Bind(2, fileId).Bind(3, group.edges.Text()).Bind(4, group.references.Text()).Run();
				saveHash.Reset();
			}
			saveHash.Bind(1, repositoryId).Bind(2, kResolverRow).Bind(3, resolverVersion).Bind(4, "").Run();
			saveHash.Reset();
			return true;
			});
		}
		catch (const DatabaseError&)
		{
			return false;   // the part rolled back
		}
		catch (const StoppedWrite&)
		{
			return false;
		}
	}

	SyncCounts GraphStore::SyncGraph(const std::string& repositoryId, const std::vector<GraphEdge>& edges,
		const std::vector<SymbolReference>& references, SyncCounts& referenceCounts, const std::string& resolverVersion,
		const std::function<bool()>& cancelled, const std::function<void(int done, int total)>& progress)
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

		Connection& reader = database.ForThisThread();   // what is stored is read here; only the writer thread writes
		std::unordered_map<std::string, std::pair<std::string, std::string>> stored;   // file -> (edges, references)
		Statement read = reader.Prepare("SELECT file_id, edges_hash, references_hash FROM graph_file_hashes WHERE repo_id = ?");
		read.Bind(1, repositoryId);
		while (read.Step())
			if (read.Text(0) != kResolverRow)
				stored.emplace(read.Text(0), std::make_pair(read.Text(1), read.Text(2)));

		SyncCounts edgeCounts;
		referenceCounts = {};
		return database.WriteChunked("graph.sync", [&](Connection& connection) -> SyncCounts
		{
		// Written in short parts at file boundaries, each its own transaction: the chat, the settings and the Atlas
		// write between the parts instead of waiting for one long write, and readers keep every index all along (WAL
		// readers see the last committed part, never a table without its indexes). A run stopped half way keeps the
		// parts written, and their fingerprints let the next run carry on from there.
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
		WriterParts parts(database);
		EnsureGraphIndexes(connection);   // after a bulk write that was stopped or failed half way
		ForgetResolverVersion(repositoryId);   // set again at the end: a write that is stopped half way leaves no version
		if (stored.empty())
		{
			// The first run, or rows from before files were remembered: what this repository had goes once.
			connection.Prepare("DELETE FROM graph_edges WHERE repo_id = ?").Bind(1, repositoryId).Run();
			connection.Prepare("DELETE FROM symbol_references WHERE repo_id = ?").Bind(1, repositoryId).Run();
			if (edges.size() + references.size() >= kBulkRows)
			{
				// Taking the indexes away also takes them from readers of other repositories, so only where the tables hold
				// nothing else. Otherwise the rows still go in primary-key order, with the indexes kept up as they go.
				Statement others = connection.Prepare("SELECT EXISTS (SELECT 1 FROM graph_edges) OR EXISTS (SELECT 1 FROM symbol_references)");
				const bool tableIsOurs = others.Step() && others.Int(0) == 0;
				others.Reset();
				{
					if (tableIsOurs)
						for (const IndexDefinition& index : kGraphIndexes)
							connection.Execute(std::string("DROP INDEX IF EXISTS ") + index.name);
					std::vector<const GraphEdge*> sortedEdges;
					sortedEdges.reserve(edges.size());
					for (const GraphEdge& edge : edges)
						sortedEdges.push_back(&edge);
					std::stable_sort(sortedEdges.begin(), sortedEdges.end(), [](const GraphEdge* left, const GraphEdge* right)
					{
						if (left->type != right->type)
							return (left->type < right->type);
						if (left->sourceId != right->sourceId)
							return (left->sourceId < right->sourceId);
						if (left->targetId != right->targetId)
							return (left->targetId < right->targetId);
						return (left->line < right->line);
					});
					std::vector<const SymbolReference*> sortedReferences;
					sortedReferences.reserve(references.size());
					for (const SymbolReference& reference : references)
						sortedReferences.push_back(&reference);
					std::stable_sort(sortedReferences.begin(), sortedReferences.end(), [](const SymbolReference* left, const SymbolReference* right)
					{
						if (left->symbolId != right->symbolId)
							return (left->symbolId < right->symbolId);
						if (left->fileId != right->fileId)
							return (left->fileId < right->fileId);
						if (left->line != right->line)
							return (left->line < right->line);
						return (left->kind < right->kind);
					});
					const auto stopped = [&]
					{
						// Nothing is remembered about these rows (no fingerprints yet), so they go and the indexes come back.
						connection.Prepare("DELETE FROM graph_edges WHERE repo_id = ?").Bind(1, repositoryId).Run();
						connection.Prepare("DELETE FROM symbol_references WHERE repo_id = ?").Bind(1, repositoryId).Run();
						EnsureGraphIndexes(connection);
						parts.Commit();
					};
					Statement bulkEdge = connection.Prepare(
						"INSERT INTO graph_edges(repo_id, type, src_id, dst_id, line, confidence, resolution, access, file_id) "
						"VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(type, src_id, dst_id, line) DO UPDATE SET "
						"repo_id = excluded.repo_id, confidence = excluded.confidence, resolution = excluded.resolution, "
						"access = excluded.access, file_id = excluded.file_id");
					Statement bulkReference = connection.Prepare(
						"INSERT INTO symbol_references(repo_id, symbol_id, file_id, line, kind, enclosing_id, confidence, resolution) "
						"VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(repo_id, symbol_id, file_id, line, kind) DO UPDATE SET "
						"enclosing_id = excluded.enclosing_id, confidence = excluded.confidence, resolution = excluded.resolution");
					const int groupsTotal = static_cast<int>(groups.size());
					const std::size_t rowsTotal = sortedEdges.size() + sortedReferences.size();
					std::size_t rowsDone = 0;
					const auto advance = [&]
					{
						++rowsDone;
						if (parts.Boundary() && progress)
							progress(static_cast<int>(static_cast<double>(groupsTotal) * 0.9 * static_cast<double>(rowsDone) / static_cast<double>(rowsTotal)), groupsTotal);
					};
					for (const GraphEdge* edge : sortedEdges)
					{
						if (cancelled && cancelled())
						{
							stopped();
							return edgeCounts;
						}
						bulkEdge.Bind(1, repositoryId).Bind(2, edge->type).Bind(3, edge->sourceId).Bind(4, edge->targetId).Bind(5, edge->line)
							.Bind(6, edge->confidence);
						BindOptional(bulkEdge, 7, edge->resolution);
						BindOptional(bulkEdge, 8, edge->access);
						BindOptional(bulkEdge, 9, edge->fileId);
						bulkEdge.Run();
						bulkEdge.Reset();
						advance();
					}
					for (const SymbolReference* reference : sortedReferences)
					{
						if (cancelled && cancelled())
						{
							stopped();
							return edgeCounts;
						}
						bulkReference.Bind(1, repositoryId).Bind(2, reference->symbolId).Bind(3, reference->fileId).Bind(4, reference->line)
							.Bind(5, reference->kind);
						BindOptional(bulkReference, 6, reference->enclosingId);
						bulkReference.Bind(7, reference->confidence);
						BindOptional(bulkReference, 8, reference->resolution);
						bulkReference.Run();
						bulkReference.Reset();
						advance();
					}
					// The fingerprints last: a run stopped before this point has none, so the next one starts over cleanly.
					Statement bulkHash = connection.Prepare(
						"INSERT INTO graph_file_hashes(repo_id, file_id, edges_hash, references_hash) VALUES (?, ?, ?, ?) "
						"ON CONFLICT(repo_id, file_id) DO UPDATE SET edges_hash = excluded.edges_hash, references_hash = excluded.references_hash");
					for (const auto& [fileId, group] : groups)
					{
						bulkHash.Bind(1, repositoryId).Bind(2, fileId).Bind(3, group.edges.Text()).Bind(4, group.references.Text()).Run();
						bulkHash.Reset();
					}
					bulkHash.Bind(1, repositoryId).Bind(2, kResolverRow).Bind(3, resolverVersion).Bind(4, "").Run();
					bulkHash.Reset();
					if (tableIsOurs)
						for (const IndexDefinition& index : kGraphIndexes)
						{
							connection.Execute(index.sql);
							parts.Boundary(true);   // one index per part: a waiting writer gets in between them
						}
					parts.Commit();
					if (progress)
						progress(groupsTotal, groupsTotal);
					edgeCounts.changed = static_cast<int>(edges.size());
					edgeCounts.total = static_cast<int>(edges.size());
					referenceCounts.changed = static_cast<int>(references.size());
					referenceCounts.total = static_cast<int>(references.size());
					Log(LogLevel::Info, "Graph: links written in bulk (" + std::to_string(parts.Parts()) + " parts" + (tableIsOurs ? ", indexes built after)" : ")"));
					return edgeCounts;
				}
			}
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
		const int groupsTotal = static_cast<int>(groups.size());
		int groupsDone = 0;
		for (const auto& [fileId, group] : groups)
		{
			if (cancelled && cancelled())
				return edgeCounts;   // Stop: the open part rolls back; the parts written stay with their fingerprints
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
			}
			if (before != stored.end())
				stored.erase(before);
			++groupsDone;
			if (parts.Boundary() && progress)
				progress(groupsDone, groupsTotal);
		}
		Statement dropHash = connection.Prepare("DELETE FROM graph_file_hashes WHERE repo_id = ? AND file_id = ?");
		for (const auto& [fileId, hashes] : stored)   // files that produce nothing any more
		{
			forFile(dropEdges, fileId);
			forFile(dropReferences, fileId);
			forFile(dropHash, fileId);
			++edgeCounts.removed;
			parts.Boundary();
		}
		saveHash.Bind(1, repositoryId).Bind(2, kResolverRow).Bind(3, resolverVersion).Bind(4, "").Run();
		saveHash.Reset();
		parts.Commit();
		if (progress)
			progress(groupsTotal, groupsTotal);
		Log(LogLevel::Info, "Graph: links written in " + std::to_string(parts.Parts()) + " parts");
		edgeCounts.total = static_cast<int>(edges.size());
		referenceCounts.total = static_cast<int>(references.size());
		return edgeCounts;
		});
	}
}
