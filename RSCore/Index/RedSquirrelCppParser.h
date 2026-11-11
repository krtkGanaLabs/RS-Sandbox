#pragma once

#include <string>
#include <string_view>

#include "RedSquirrelParsedFile.h"

struct TSParser;

namespace redsquirrel
{
	// C/C++ symbols, includes, calls, inheritance, variables and type mentions via tree-sitter.
	// Needs no compile database or include paths and copes with files that do not compile.
	// Known limits, which the resolver makes up for by scoring edges: overloads differ only by
	// line, template specialisations collapse into one symbol, "auto" is not resolved and macros
	// are not expanded. One parser per thread.
	class CppParser
	{
	public:
		static constexpr const char* kBackend = "treesitter";
		static constexpr const char* kVersion = "7";   // raise when parse results change; a full re-index picks them up
		// Stored facts from this version on are used as they are, so a new build does not parse everything again.
		// Raise it only when older facts cannot be read or would be wrong: then they are parsed again.
		static constexpr const char* kCompatibleVersion = "7";

		CppParser();
		~CppParser();
		CppParser(const CppParser&) = delete;
		CppParser& operator=(const CppParser&) = delete;

		static bool Supports(Language language);
		ParsedFile Parse(const std::string& relPath, std::string_view source, Language language);

	private:
		TSParser* parser = nullptr;
	};
}
