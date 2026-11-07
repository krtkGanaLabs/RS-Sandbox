#include "RedSquirrelContext.h"

#include <algorithm>
#include <unordered_map>

#include "RedSquirrelSlicer.h"
#include "RedSquirrelTokens.h"

namespace redsquirrel
{
	namespace
	{
		// Above this a hit's relevance includes an exact name or path match (see CodeSearch::Symbols).
		constexpr double kExactMatchScore = 50.0;

		bool Contains(const CodeChunk& outer, const CodeChunk& inner)
		{
			if (outer.relPath != inner.relPath || (outer.startLine == inner.startLine && outer.endLine == inner.endLine))
				return false;
			return outer.startLine <= inner.startLine && outer.endLine >= inner.endLine;
		}

		bool SameChunk(const CodeChunk& left, const CodeChunk& right)
		{
			if (left.relPath != right.relPath)
				return false;
			if (!left.symbolId.empty() && !right.symbolId.empty())
				return left.symbolId == right.symbolId;
			return left.startLine == right.startLine && left.endLine == right.endLine && left.symbolName == right.symbolName;
		}

		// The kept chunk already covers the other's lines; only where it came from moves over.
		void Absorb(CodeChunk& keeper, const CodeChunk& absorbed)
		{
			keeper.source = (std::min)(keeper.source, absorbed.source);
			keeper.score = (std::max)(keeper.score, absorbed.score);
			if (keeper.symbolId.empty())
				keeper.symbolId = absorbed.symbolId;
			if (keeper.symbolName.empty())
				keeper.symbolName = absorbed.symbolName;
		}

		// Repeated symbols collapse; a chunk inside another disappears into it. Adjacent symbols may share
		// blank context lines and both stay.
		std::vector<CodeChunk> Dedupe(std::vector<CodeChunk> candidates)
		{
			std::vector<CodeChunk> kept;
			for (CodeChunk& chunk : candidates)
			{
				const auto container = std::find_if(kept.begin(), kept.end(), [&](const CodeChunk& existing) { return Contains(existing, chunk); });
				if (container != kept.end())
				{
					Absorb(*container, chunk);
					continue;
				}
				for (auto inner = kept.begin(); inner != kept.end();)
				{
					if (Contains(chunk, *inner))
					{
						Absorb(chunk, *inner);
						inner = kept.erase(inner);
					}
					else
						++inner;
				}
				const auto duplicate = std::find_if(kept.begin(), kept.end(), [&](const CodeChunk& existing) { return SameChunk(existing, chunk); });
				if (duplicate == kept.end())
				{
					kept.push_back(std::move(chunk));
					continue;
				}
				if (chunk.endLine - chunk.startLine > duplicate->endLine - duplicate->startLine)
				{
					duplicate->startLine = chunk.startLine;
					duplicate->endLine = chunk.endLine;
					duplicate->text = chunk.text;
				}
				Absorb(*duplicate, chunk);
			}
			return kept;
		}

		// Cuts an excerpt to whole lines that fit, and says so in the text.
		void TruncateToTokens(CodeChunk& chunk, int tokenLimit)
		{
			const std::string marker = "\n// [excerpt truncated by context budget]";
			const int available = tokenLimit - EstimateTokens(marker);
			std::size_t low = 0;
			std::size_t high = chunk.text.size();
			while (low < high)
			{
				const std::size_t middle = (low + high + 1) / 2;
				if (EstimateTokens(std::string_view(chunk.text).substr(0, middle)) <= available)
					low = middle;
				else
					high = middle - 1;
			}
			std::string text = chunk.text.substr(0, low);
			const std::size_t lastBreak = text.rfind('\n');
			if (lastBreak != std::string::npos)
				text.resize(lastBreak);
			const int keptLines = static_cast<int>(std::count(text.begin(), text.end(), '\n')) + 1;
			chunk.text = text + marker;
			chunk.endLine = (std::min)(chunk.endLine, chunk.startLine + keptLines - 1);
			chunk.tokens = EstimateTokens(chunk.text);
		}
	}

	const char* ChunkSourceName(ChunkSource source)
	{
		switch (source)
		{
		case ChunkSource::Pinned: return "pinned";
		case ChunkSource::Exact: return "exact";
		case ChunkSource::Graph: return "graph";
		case ChunkSource::Lexical: return "lexical";
		}
		return "lexical";
	}

	ContextBundle ContextBuilder::Build(const RetrievalInput& input)
	{
		CodeSlicer slicer(input.root, settings.chunkContextLines);
		std::unordered_map<std::string, std::vector<SymbolRecord>> symbolsByFile;
		const auto chunkFor = [&](const SymbolRecord& symbol, const std::string& relPath, ChunkSource source, double score)
		{
			auto& fileSymbols = symbolsByFile[symbol.fileId];
			if (fileSymbols.empty())
				fileSymbols = symbols.ForFile(symbol.fileId);
			std::optional<CodeChunk> chunk = slicer.Range(symbol.fileId, relPath, symbol.startLine, symbol.endLine, source, score,
				symbol.qualifiedName, fileSymbols);
			if (chunk)
				chunk->symbolId = symbol.id;
			return chunk;
		};

		std::vector<CodeChunk> candidates;
		for (const std::string& relPath : input.pinnedPaths)
			if (const std::optional<FileRecord> file = files.GetByPath(input.repositoryId, relPath))
				if (std::optional<CodeChunk> chunk = slicer.WholeFile(file->id, file->relPath))
					candidates.push_back(std::move(*chunk));
		for (const SymbolHit& hit : input.symbolHits)
			if (std::optional<CodeChunk> chunk = chunkFor(hit.symbol, hit.relPath,
				hit.score >= kExactMatchScore ? ChunkSource::Exact : ChunkSource::Lexical, hit.score))
				candidates.push_back(std::move(*chunk));
		for (const SymbolRecord& symbol : input.graphSymbols)
			if (const std::optional<FileRecord> file = files.Get(symbol.fileId))
				if (std::optional<CodeChunk> chunk = chunkFor(symbol, file->relPath, ChunkSource::Graph, 0.5))
					candidates.push_back(std::move(*chunk));

		std::vector<CodeChunk> chunks = Dedupe(std::move(candidates));
		for (CodeChunk& chunk : chunks)
			chunk.tokens = EstimateTokens(chunk.text);
		std::stable_sort(chunks.begin(), chunks.end(), [](const CodeChunk& left, const CodeChunk& right)
			{ return left.source != right.source ? left.source < right.source : left.score > right.score; });

		ContextBundle bundle;
		bundle.budget = settings.contextTokenBudget;
		bundle.facts = input.facts;
		std::stable_sort(bundle.facts.begin(), bundle.facts.end(), [](const GraphFact& left, const GraphFact& right) { return left.confidence > right.confidence; });
		if (static_cast<int>(bundle.facts.size()) > settings.maxGraphFacts)
			bundle.facts.resize(static_cast<std::size_t>(settings.maxGraphFacts));
		for (const GraphFact& fact : bundle.facts)
			bundle.tokens += EstimateTokens(fact.Render());

		int pinnedUsed = 0;
		for (CodeChunk& chunk : chunks)
		{
			if (static_cast<int>(bundle.chunks.size()) >= settings.maxChunks)
			{
				++bundle.droppedChunks;
				continue;
			}
			if (chunk.source == ChunkSource::Pinned)
			{
				const int remaining = (std::min)(settings.pinnedTokenBudget - pinnedUsed, bundle.budget - bundle.tokens);
				if (remaining <= 32)
				{
					++bundle.droppedChunks;
					bundle.degradedReasons.push_back("pinned context budget reached");
					continue;
				}
				if (chunk.tokens > remaining)
				{
					TruncateToTokens(chunk, remaining);
					bundle.degradedReasons.push_back("pinned file " + chunk.relPath + " was truncated");
				}
				pinnedUsed += chunk.tokens;
			}
			else if (bundle.tokens + chunk.tokens > bundle.budget)
			{
				// A symbol the question names is cut to fit rather than lost to smaller, weaker excerpts.
				const int remaining = bundle.budget - bundle.tokens;
				if (chunk.source != ChunkSource::Exact || remaining <= 32)
				{
					++bundle.droppedChunks;
					continue;
				}
				TruncateToTokens(chunk, remaining);
				bundle.degradedReasons.push_back(chunk.symbolName + " was truncated");
			}
			bundle.tokens += chunk.tokens;
			bundle.chunks.push_back(std::move(chunk));
		}
		bundle.degradedReasons.erase(std::unique(bundle.degradedReasons.begin(), bundle.degradedReasons.end()), bundle.degradedReasons.end());

		std::vector<std::string> cited;
		for (const CodeChunk& chunk : bundle.chunks)
		{
			bundle.citations.push_back({ chunk.relPath, chunk.startLine, chunk.endLine, chunk.symbolName, chunk.source });
			cited.push_back(chunk.relPath);
		}
		for (const GraphFact& fact : bundle.facts)
		{
			if (fact.relPath.empty() || std::find(cited.begin(), cited.end(), fact.relPath) != cited.end())
				continue;
			cited.push_back(fact.relPath);
			bundle.citations.push_back({ fact.relPath, 0, 0, "", ChunkSource::Graph });
		}
		return bundle;
	}

	std::string RenderContext(const ContextBundle& bundle)
	{
		std::string text;
		const auto line = [&](const std::string& value) { text += value + "\n"; };
		if (!bundle.facts.empty())
		{
			line("## Known relationships (from the code graph)");
			for (const GraphFact& fact : bundle.facts)
				line("- " + fact.Render());
			line("");
		}
		if (!bundle.chunks.empty())
		{
			line("## Source excerpts");
			for (const CodeChunk& chunk : bundle.chunks)
			{
				std::string header = "### " + chunk.relPath + ":" + std::to_string(chunk.startLine) + "-" + std::to_string(chunk.endLine);
				if (!chunk.symbolName.empty())
					header += "  (" + chunk.symbolName + ")";
				line(header);
				line("```cpp");
				line(chunk.text);
				line("```");
				line("");
			}
		}
		if (bundle.droppedChunks > 0)
			line("_Note: " + std::to_string(bundle.droppedChunks) +
				" further excerpt(s) matched but did not fit the context budget. Say so if the answer needs them._");
		if (!bundle.degradedReasons.empty())
		{
			std::string reasons;
			for (const std::string& reason : bundle.degradedReasons)
				reasons += (reasons.empty() ? "" : "; ") + reason;
			line("_Retrieval notes: " + reasons + "._");
		}
		if (!text.empty())
			text.pop_back();
		return text;
	}
}
