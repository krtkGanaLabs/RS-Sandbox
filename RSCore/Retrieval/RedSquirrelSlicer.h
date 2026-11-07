#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "RedSquirrelContext.h"

namespace redsquirrel
{
	// Symbol-shaped excerpts: a function with a few lines around it, never running into the next
	// symbol, at most 200 lines. Reads files from disk inside the repository root only.
	class CodeSlicer
	{
	public:
		static constexpr int kMaxChunkLines = 200;

		CodeSlicer(std::filesystem::path root, int contextLines) : root(std::move(root)), contextLines(contextLines) {}

		std::optional<CodeChunk> Range(const std::string& fileId, const std::string& relPath, int startLine, int endLine,
			ChunkSource source, double score, const std::string& symbolName, const std::vector<SymbolRecord>& fileSymbols);
		std::optional<CodeChunk> WholeFile(const std::string& fileId, const std::string& relPath, int maxLines = 400);

	private:
		const std::vector<std::string>* Lines(const std::string& relPath);

		std::filesystem::path root;
		int contextLines;
		std::unordered_map<std::string, std::vector<std::string>> cache;
	};
}
