#pragma once

#include <functional>
#include <unordered_set>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	namespace EdgeType
	{
		constexpr const char* kContains = "CONTAINS";
		constexpr const char* kCalls = "CALLS";
		constexpr const char* kInherits = "INHERITS";
		constexpr const char* kIncludes = "INCLUDES";
		constexpr const char* kUses = "USES";   // a function reads or writes a data member (resolution "reads" or "writes")
	}

	struct GraphEdge
	{
		std::string type;
		std::string sourceId;
		std::string targetId;
		int line = 0;
		double confidence = 1.0;
		std::string resolution;   // which resolver rule made a CALLS edge
		std::string access;       // for INHERITS
		std::string fileId;       // the file whose facts produced it, so one file's edges are replaced together
	};

	struct SymbolReference
	{
		std::string symbolId;     // what is referred to
		std::string fileId;       // where
		int line = 0;
		std::string kind;         // call, type, inherit, declaration
		std::string enclosingId;  // the function it sits in
		double confidence = 1.0;
		std::string resolution;
	};

	struct SyncCounts
	{
		int added = 0;
		int changed = 0;
		int removed = 0;
		int total = 0;
	};

	// Edges and references of a repository. Sync compares with what is stored and writes only
	// the difference, so an index run that changed one file touches a handful of rows.
	class GraphStore
	{
	public:
		explicit GraphStore(Database& database) : database(database.ForIndex()) {}

		SyncCounts SyncEdges(const std::string& repositoryId, const std::vector<GraphEdge>& edges);
		SyncCounts SyncReferences(const std::string& repositoryId, const std::vector<SymbolReference>& references);
		// Edges and references grouped by the file that produced them, each group with a fingerprint: only the
		// groups whose fingerprint changed are rewritten. After a one-file edit that is that file plus the files
		// whose links point into it, instead of comparing every row of a large repository.
		SyncCounts SyncGraph(const std::string& repositoryId, const std::vector<GraphEdge>& edges,
			const std::vector<SymbolReference>& references, SyncCounts& referenceCounts, const std::string& resolverVersion,
			const std::function<bool()>& cancelled = nullptr,   // asked per file; yes keeps the parts written, the next run carries on
			const std::function<void(int done, int total)>& progress = nullptr);   // files written so far, after each part
		// Replaces the rows of only these files (by file id) with `edges` and `references`, which hold nothing but their links;
		// every other file keeps its rows. One transaction: false, with nothing changed, when it is stopped or when a new row
		// would collide with a row of another file (the caller then writes the whole graph).
		bool SyncGraphFiles(const std::string& repositoryId, const std::unordered_set<std::string>& fileIds,
			const std::vector<GraphEdge>& edges, const std::vector<SymbolReference>& references, const std::string& resolverVersion,
			const std::function<bool()>& cancelled = nullptr);
		// Whether another file's rows are attached to a function of one of these files (the same qualified name defined in
		// several files makes calls from one file belong to a function of another); such rows cannot be replaced by file.
		bool HasLinksFromOtherFiles(const std::string& repositoryId, const std::unordered_set<std::string>& fileIds);
		// Forgets that the stored graph is complete: a run stopped before it ends then links everything again next time.
		void ForgetResolverVersion(const std::string& repositoryId);
		// The resolver version the stored graph was made with; empty before the first graph.
		std::string ResolverVersion(const std::string& repositoryId);
		int EdgeCount(const std::string& repositoryId, const std::string& type = "");
		// Strongest first. An empty type means every type.
		std::vector<GraphEdge> EdgesFrom(const std::string& sourceId, const std::string& type = "", int limit = 100);
		std::vector<GraphEdge> EdgesTo(const std::string& targetId, const std::string& type = "", int limit = 100);

	private:
		std::vector<GraphEdge> Edges(const char* column, const std::string& id, const std::string& type, int limit);

		Database& database;
	};
}
