#pragma once

#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// A relationship as one line of text: cheaper for the model than code and easier to follow than JSON.
	struct GraphFact
	{
		std::string subject;
		std::string relation;
		std::string object;
		double confidence = 1.0;
		std::string relPath;
		int line = 0;

		std::string Render() const;   // "Axis::Home CALLS Axis::Move (confidence 0.70)"
	};

	struct GraphRow
	{
		std::string name;       // qualified name, or a path for file queries
		std::string relPath;
		int line = 0;
		double confidence = 1.0;
		std::string relation;   // CALLS, INHERITS, CONTAINS, INCLUDES
		bool outgoing = false;  // for the neighbourhood
		int distance = 0;       // for hierarchies, 1 is direct
		std::string detail;     // signature or kind, where a query has one
	};

	struct FileImpact
	{
		std::vector<std::string> dependentFiles;   // include it, directly or through other headers
		std::vector<std::string> externalCallers;  // functions elsewhere that call into it
	};

	// The read side of the graph, one query per question. These answer the model's tools, so every
	// result is bounded and weak edges stay out.
	class GraphQueries
	{
	public:
		static constexpr int kMaxCallDepth = 4;
		static constexpr int kMaxInheritDepth = 5;
		static constexpr int kMaxIncludeDepth = 3;

		GraphQueries(Database& database, double minConfidence) : database(database), minConfidence(minConfidence) {}

		std::vector<GraphRow> CallersOf(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		std::vector<GraphRow> CalleesOf(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		// The functions that read or write a data member; detail is "writes" when any of its uses writes.
		std::vector<GraphRow> UsersOf(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		// The data members a function reads or writes.
		std::vector<GraphRow> MembersUsedBy(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		std::vector<GraphRow> CallHierarchy(const std::string& repositoryId, const std::string& qualifiedName, bool callers, int limit = 25);
		std::vector<GraphRow> ClassAncestors(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		std::vector<GraphRow> ClassDescendants(const std::string& repositoryId, const std::string& qualifiedName, int limit = 25);
		std::vector<GraphRow> ClassMethods(const std::string& repositoryId, const std::string& qualifiedName, int limit = 50);
		std::vector<GraphRow> FileSymbols(const std::string& repositoryId, const std::string& relPath, int limit = 100);
		std::vector<GraphRow> IncludedBy(const std::string& repositoryId, const std::string& relPath, int limit = 50);
		std::vector<GraphRow> IncludesOf(const std::string& repositoryId, const std::string& relPath, int limit = 50);
		std::vector<GraphRow> Neighbourhood(const std::string& repositoryId, const std::string& qualifiedName, int limit = 30);
		// Where a symbol is, by its qualified name, its end ("Axis::Home" finds "motion::Axis::Home")
		// or its short name; the definition before a declaration.
		std::optional<GraphRow> Locate(const std::string& repositoryId, const std::string& name);
		// Every indexed file whose name without folders and extension is `stem` (the case as written), by path, with no limit: the other half of a
		// header or source file. A list of "the first files by name" would miss any file late in the alphabet in a big repository.
		std::vector<std::string> FilesWithStem(const std::string& repositoryId, const std::string& stem);
		// Every indexed file with "test" in its path (any case), by path, with no limit.
		std::vector<std::string> TestFiles(const std::string& repositoryId);
		FileImpact ImpactOfFile(const std::string& repositoryId, const std::string& relPath, int limit = 50);

		// The neighbourhood of each seed as facts, without repeats; neighbourNames gets the other ends.
		std::vector<GraphFact> FactsAround(const std::string& repositoryId, const std::vector<std::string>& qualifiedNames,
			int maxFacts, std::vector<std::string>* neighbourNames = nullptr, int perSymbol = 12);

	private:
		std::vector<GraphRow> Rows(const std::string& sql, const std::string& repositoryId, const std::string& subject, int limit,
			int columns);

		Database& database;
		double minConfidence;
	};
}
