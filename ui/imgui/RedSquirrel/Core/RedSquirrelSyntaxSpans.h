#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	// One coloured stretch of a line: [begin, end) in bytes, and a kind the diff model knows
	// ("keyword", "type", "string", "comment", "number", "function").
	struct SyntaxSpan
	{
		int begin = 0;
		int end = 0;
		std::string kind;
	};

	// Colour spans for C/C++ source, one list per line, from tree-sitter. Runs on any thread.
	std::vector<std::vector<SyntaxSpan>> CppSyntaxSpans(std::string_view source);
}
