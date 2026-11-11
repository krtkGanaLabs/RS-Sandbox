#pragma once

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "RedSquirrelSettings.h"

namespace redsquirrel
{
	enum class Language { Cpp, C, Header, Document, Build, Unknown };

	// ".h" counts as a C++ header: on a C++ code base it nearly always is, and the C++ grammar parses C too.
	Language LanguageFor(std::string_view fileName);
	const char* LanguageName(Language language);   // as stored: "cpp", "c", "cpp_header", "doc", "build", "unknown"
	bool IsDocument(Language language);

	// Which folders and files the index covers, from the wildcards in the settings. Case-insensitive.
	class FileRules
	{
	public:
		explicit FileRules(const IndexSettings& settings);

		bool SkipsFolder(std::string_view folderName) const;
		bool Accepts(std::string_view relPath) const;

		// "*" also crosses "/"; a leading "**/" and a "/**/" in the middle may match no folder at all, so "**/*.cpp" takes
		// "a.cpp" and "src/**/*.cpp" takes "src/a.cpp".
		static bool Matches(std::string_view path, std::string_view pattern);

	private:
		std::vector<std::string> includeGlobs;
		std::vector<std::string> excludeGlobs;
		std::unordered_set<std::string> excludeFolders;
	};
}
