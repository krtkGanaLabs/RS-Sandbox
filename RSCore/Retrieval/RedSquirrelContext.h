#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelFileStore.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelSearch.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelSymbolStore.h"

namespace redsquirrel
{
	// Where an excerpt came from, in the order it keeps its place when the budget runs out.
	enum class ChunkSource { Pinned, Exact, Graph, Lexical };
	const char* ChunkSourceName(ChunkSource source);

	struct CodeChunk
	{
		std::string fileId;
		std::string relPath;
		int startLine = 0;
		int endLine = 0;
		std::string text;   // numbered lines
		ChunkSource source = ChunkSource::Lexical;
		double score = 0.0;
		std::string symbolId;
		std::string symbolName;
		int tokens = 0;
	};

	struct Citation
	{
		std::string relPath;
		int startLine = 0;
		int endLine = 0;
		std::string symbolName;
		ChunkSource source = ChunkSource::Lexical;
	};

	struct ContextBundle
	{
		std::vector<CodeChunk> chunks;
		std::vector<GraphFact> facts;
		std::vector<Citation> citations;
		int tokens = 0;
		int budget = 0;
		int droppedChunks = 0;                      // matched but did not fit; said in the prompt
		std::vector<std::string> degradedReasons;   // e.g. a pinned file was cut
	};

	struct RetrievalInput
	{
		std::string repositoryId;
		std::filesystem::path root;
		std::vector<std::string> pinnedPaths;
		std::vector<SymbolHit> symbolHits;
		std::vector<SymbolRecord> graphSymbols;
		std::vector<GraphFact> facts;
	};

	// The one place that decides what code reaches the model; nothing else adds to a prompt. Order when
	// the budget runs out: pinned excerpts (with their own ceiling), symbols the question names, their
	// graph neighbours, other matches. Whatever does not fit is counted and said, so a thin answer is
	// explainable.
	class ContextBuilder
	{
	public:
		ContextBuilder(FileStore& files, SymbolStore& symbols, const RetrievalSettings& settings)
			: files(files), symbols(symbols), settings(settings) {}

		ContextBundle Build(const RetrievalInput& input);

	private:
		FileStore& files;
		SymbolStore& symbols;
		const RetrievalSettings& settings;
	};

	// Plain delimited text, not JSON: models follow it reliably and the line numbers let them cite.
	std::string RenderContext(const ContextBundle& bundle);
}
