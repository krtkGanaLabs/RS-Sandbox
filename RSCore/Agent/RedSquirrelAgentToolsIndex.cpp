#include "RedSquirrelAgentToolsIndex.h"

#include <memory>

#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	TestImpactIndex AgentGraphTestImpact(Database& database, const std::string& repositoryId, double minConfidence)
	{
		const auto queries = std::make_shared<GraphQueries>(database, minConfidence);
		TestImpactIndex index;
		index.functionsIn = [queries, repositoryId](const std::string& file)
		{
			std::vector<std::string> names;
			for (const GraphRow& row : queries->FileSymbols(repositoryId, file, 200))
				if (row.detail == "function" || row.detail == "method")
					names.push_back(row.name);
			return names;
		};
		index.callersOf = [queries, repositoryId](const std::string& function)
		{
			std::vector<TestCaller> callers;
			for (const GraphRow& row : queries->CallersOf(repositoryId, function, 25))
				callers.push_back({ row.name, row.relPath });
			return callers;
		};
		index.includedBy = [queries, repositoryId](const std::string& file)
		{
			std::vector<std::string> files;
			for (const GraphRow& row : queries->IncludedBy(repositoryId, file, 50))
				files.push_back(row.relPath);
			return files;
		};
		return index;
	}
}
