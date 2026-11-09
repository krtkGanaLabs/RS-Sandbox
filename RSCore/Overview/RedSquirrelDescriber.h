#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// Which rules wrote a description. A text saved under another version (or for other code) is out of date and is
	// written again; a model may later reword one, keeping the names it holds.
	inline constexpr const char* kDescriberVersion = "structure-1";
	inline constexpr int kSmallFunctionLines = 5;

	// One line on what a symbol does, made from the code alone: no model, works offline.
	struct SymbolDescription
	{
		std::string qualifiedName;
		std::string kind;
		int startLine = 0;
		int endLine = 0;
		std::string text;     // Markdown: `names` open their page
		std::string source;   // "comment" (the author's words) or "structure" (from what the code calls and changes)
		bool small = false;   // a function of a few lines and no comment: a getter, a setter, a forwarder
	};

	// Every class, function and data member of a file, in the order they are written.
	std::vector<SymbolDescription> DescribeFile(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& relPath, double minConfidence);

	// What a file says about itself: its opening comment (not a licence), or empty.
	std::string FileHeadline(const std::filesystem::path& root, const std::string& relPath);
	// False for comments that open a file without describing it: licences, generated-code markers, notes for tools.
	bool DescribesTheFile(const std::string& comment);

	// One symbol, from its definition when it has one. Empty text when the name is not in the index.
	SymbolDescription DescribeSymbol(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& qualifiedName, double minConfidence);
}
