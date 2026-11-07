#include "RedSquirrelContextSeed.h"

#include <algorithm>

#include "RedSquirrelTokens.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kSearchHits = 8;
		constexpr int kGraphSeeds = 3;
		constexpr int kGraphSymbols = 4;
		constexpr std::size_t kOverviewModules = 8;
		constexpr std::size_t kOverviewEntryPoints = 3;

		std::string Overview(const Atlas* atlas)
		{
			if (atlas == nullptr || atlas->modules.empty())
				return std::string();
			std::vector<const AtlasModule*> modules;
			for (const AtlasModule& module : atlas->modules)
				modules.push_back(&module);
			std::stable_sort(modules.begin(), modules.end(), [](const AtlasModule* left, const AtlasModule* right) { return left->symbols > right->symbols; });
			std::string text = "Repository overview (largest modules): ";
			for (std::size_t index = 0; index < modules.size() && index < kOverviewModules; ++index)
				text += (index ? ", " : "") + modules[index]->name + " (" + std::to_string(modules[index]->files) + " files)";
			if (!atlas->entryPoints.empty())
			{
				text += "\nEntry points: ";
				for (std::size_t index = 0; index < atlas->entryPoints.size() && index < kOverviewEntryPoints; ++index)
					text += (index ? ", " : "") + atlas->entryPoints[index].name + " (" + atlas->entryPoints[index].relPath + ")";
			}
			return text;
		}
	}

	ContextSeed BuildContextSeed(const SeedSources& sources, const SeedRequest& request)
	{
		RetrievalInput input;
		input.repositoryId = request.repositoryId;
		input.root = request.root;
		input.pinnedPaths = request.pinnedPaths;
		input.symbolHits = sources.search.Symbols(request.repositoryId, request.question, kSearchHits);
		std::vector<std::string> seeds;
		for (std::size_t index = 0; index < input.symbolHits.size() && static_cast<int>(index) < kGraphSeeds; ++index)
			seeds.push_back(input.symbolHits[index].symbol.qualifiedName);
		std::vector<std::string> neighbours;
		input.facts = sources.graph.FactsAround(request.repositoryId, seeds, sources.settings.maxGraphFacts, &neighbours);
		for (const std::string& name : neighbours)
		{
			if (static_cast<int>(input.graphSymbols.size()) >= kGraphSymbols)
				break;
			const std::vector<SymbolRecord> found = sources.symbols.ByQualifiedName(request.repositoryId, name);
			if (!found.empty())
				input.graphSymbols.push_back(found.front());
		}

		RetrievalSettings seedSettings = sources.settings;
		seedSettings.contextTokenBudget = sources.settings.seedTokenBudget;
		seedSettings.pinnedTokenBudget = sources.settings.seedTokenBudget / 2;
		ContextBuilder builder(sources.files, sources.symbols, seedSettings);
		const ContextBundle bundle = builder.Build(input);

		ContextSeed seed;
		const std::string overview = Overview(sources.atlas);
		std::vector<std::string> parts = { "## Starting context",
			"Found by a local search before you were asked. Use it to skip searching, but check anything you rely on with the tools." };
		if (!overview.empty())
			parts.push_back(overview);
		if (!request.workingSet.empty())
		{
			std::string used = "Files this conversation already used: ";
			for (std::size_t index = 0; index < request.workingSet.size(); ++index)
				used += (index ? ", " : "") + request.workingSet[index];
			parts.push_back(used);
		}
		if (!bundle.chunks.empty() || !bundle.facts.empty())
			parts.push_back(RenderContext(bundle));
		for (std::size_t index = 0; index < parts.size(); ++index)
			seed.text += (index ? "\n\n" : "") + parts[index];
		for (const CodeChunk& chunk : bundle.chunks)
			seed.files.push_back({ chunk.relPath, chunk.startLine, chunk.endLine, chunk.source });
		seed.tokens = EstimateTokens(seed.text);
		return seed;
	}
}
