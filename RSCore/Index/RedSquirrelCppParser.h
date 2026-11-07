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
		static constexpr const char* kVersion = "3";   // raise when parse results change, so stored files are parsed again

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
