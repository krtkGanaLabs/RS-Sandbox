#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelContext.h"

namespace redsquirrel
{
	struct SeedFile
	{
		std::string relPath;
		int startLine = 0;
		int endLine = 0;
		ChunkSource source = ChunkSource::Lexical;
		std::string kind = "file";   // "grep" for a line found by the text search (RSCore/Search), startLine == endLine
	};

	// What a question starts with, found locally before the model is asked, so it rarely has to search.
	struct ContextSeed
	{
		std::string text;               // goes into the first message
		std::vector<SeedFile> files;    // "Looked at N files" in the reply card
		int tokens = 0;
	};

	struct SeedSources
	{
		CodeSearch& search;
		GraphQueries& graph;
		FileStore& files;
		SymbolStore& symbols;
		const RetrievalSettings& settings;
		const Atlas* atlas = nullptr;   // the repository overview, when one is built
	};

	struct SeedRequest
	{
		std::string repositoryId;
		std::filesystem::path root;
		std::string question;
		std::vector<std::string> pinnedPaths;
		std::vector<std::string> workingSet;   // files this conversation already used
	};

	// Search hits for the question, the graph around the best three, pins and the working set, plus a
	// short overview, inside the seed token budget. The model is told these are candidates to check.
	ContextSeed BuildContextSeed(const SeedSources& sources, const SeedRequest& request);
}
