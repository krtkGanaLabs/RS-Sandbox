#include "RedSquirrelSlicer.h"

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	const std::vector<std::string>* CodeSlicer::Lines(const std::string& relPath)
	{
		const auto cached = cache.find(relPath);
		if (cached != cache.end())
			return &cached->second;
		const std::optional<std::filesystem::path> path = InsideRoot(root, relPath);
		if (!path)
			return nullptr;
		std::ifstream stream(*path, std::ios::binary);
		if (!stream)
			return nullptr;
		std::vector<std::string> lines;
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			lines.push_back(std::move(line));
		}
		return &cache.emplace(relPath, std::move(lines)).first->second;
	}

	std::optional<CodeChunk> CodeSlicer::Range(const std::string& fileId, const std::string& relPath, int startLine, int endLine,
		ChunkSource source, double score, const std::string& symbolName, const std::vector<SymbolRecord>& fileSymbols)
	{
		const std::vector<std::string>* lines = Lines(relPath);
		if (lines == nullptr || lines->empty())
			return std::nullopt;
		const int lineCount = static_cast<int>(lines->size());
		int start = (std::max)(1, startLine - contextLines);
		int end = (std::min)(lineCount, endLine + contextLines);
		// The padding stops at a neighbouring symbol; a containing one (the class around a method) does not clip.
		for (const SymbolRecord& symbol : fileSymbols)
		{
			if (start <= symbol.endLine && symbol.endLine < startLine)
				start = (std::max)(start, symbol.endLine + 1);
			if (endLine < symbol.startLine && symbol.startLine <= end)
				end = (std::min)(end, symbol.startLine - 1);
		}
		const bool truncated = end - start + 1 > kMaxChunkLines;
		if (truncated)
			end = start + kMaxChunkLines - 1;
		std::string text;
		for (int number = start; number <= end; ++number)
		{
			char prefix[32];
			std::snprintf(prefix, sizeof(prefix), "%6d | ", number);
			text += (text.empty() ? "" : "\n") + std::string(prefix) + (*lines)[static_cast<std::size_t>(number - 1)];
		}
		if (truncated)
			text += "\n// ... truncated at " + std::to_string(kMaxChunkLines) + " lines ...";
		CodeChunk chunk;
		chunk.fileId = fileId;
		chunk.relPath = relPath;
		chunk.startLine = start;
		chunk.endLine = end;
		chunk.text = std::move(text);
		chunk.source = source;
		chunk.score = score;
		chunk.symbolName = symbolName;
		return chunk;
	}

	std::optional<CodeChunk> CodeSlicer::WholeFile(const std::string& fileId, const std::string& relPath, int maxLines)
	{
		const std::vector<std::string>* lines = Lines(relPath);
		if (lines == nullptr)
			return std::nullopt;
		return Range(fileId, relPath, 1, (std::min)(static_cast<int>(lines->size()), maxLines), ChunkSource::Pinned, 1.0, "", {});
	}
}
