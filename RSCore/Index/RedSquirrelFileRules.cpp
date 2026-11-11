#include "RedSquirrelFileRules.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string_view text)
		{
			std::string lower(text);
			std::transform(lower.begin(), lower.end(), lower.begin(),
				[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return lower;
		}

		std::string Slashes(std::string_view path)
		{
			std::string normal(path);
			std::replace(normal.begin(), normal.end(), '\\', '/');
			return normal;
		}

		// One "[...]" set at pattern[index]; moves index past it. False when it is not a closed set.
		bool MatchSet(std::string_view pattern, std::size_t& index, char character, bool& matched)
		{
			std::size_t cursor = index + 1;
			const bool negate = cursor < pattern.size() && pattern[cursor] == '!';
			if (negate)
				++cursor;
			const std::size_t first = cursor;
			matched = false;
			while (cursor < pattern.size() && (pattern[cursor] != ']' || cursor == first))
			{
				if (cursor + 2 < pattern.size() && pattern[cursor + 1] == '-' && pattern[cursor + 2] != ']')
				{
					matched = matched || (pattern[cursor] <= character && character <= pattern[cursor + 2]);
					cursor += 3;
				}
				else
				{
					matched = matched || pattern[cursor] == character;
					++cursor;
				}
			}
			if (cursor >= pattern.size())
				return false;
			matched = matched != negate;
			index = cursor + 1;
			return true;
		}

		bool Wildcard(std::string_view text, std::string_view pattern)
		{
			std::size_t textIndex = 0;
			std::size_t patternIndex = 0;
			std::size_t starPattern = std::string_view::npos;
			std::size_t starText = 0;
			while (textIndex < text.size())
			{
				if (patternIndex < pattern.size() && pattern[patternIndex] == '*')
				{
					starPattern = patternIndex++;
					starText = textIndex;
					continue;
				}
				bool advanced = false;
				if (patternIndex < pattern.size())
				{
					if (pattern[patternIndex] == '?')
					{
						++patternIndex;
						advanced = true;
					}
					else if (pattern[patternIndex] == '[')
					{
						std::size_t next = patternIndex;
						bool matched = false;
						if (MatchSet(pattern, next, text[textIndex], matched))
						{
							if (matched)
							{
								patternIndex = next;
								advanced = true;
							}
						}
						else if (text[textIndex] == '[')
						{
							++patternIndex;   // an unclosed "[" is just a character
							advanced = true;
						}
					}
					else if (pattern[patternIndex] == text[textIndex])
					{
						++patternIndex;
						advanced = true;
					}
				}
				if (advanced)
				{
					++textIndex;
					continue;
				}
				if (starPattern == std::string_view::npos)
					return false;
				patternIndex = starPattern + 1;
				textIndex = ++starText;
			}
			while (patternIndex < pattern.size() && pattern[patternIndex] == '*')
				++patternIndex;
			return patternIndex == pattern.size();
		}
	}

	Language LanguageFor(std::string_view fileName)
	{
		static const std::unordered_map<std::string, Language> byName = {
			{ "cmakelists.txt", Language::Build }, { "makefile", Language::Build }, { "gnumakefile", Language::Build },
			{ "meson.build", Language::Build }, { "build.bat", Language::Build }, { "build.sh", Language::Build },
			{ "readme", Language::Document }, { "install", Language::Document }, { "changelog", Language::Document },
		};
		static const std::unordered_map<std::string, Language> byExtension = {
			{ ".c", Language::C }, { ".cc", Language::Cpp }, { ".cpp", Language::Cpp }, { ".cxx", Language::Cpp },
			{ ".c++", Language::Cpp }, { ".ixx", Language::Cpp }, { ".cppm", Language::Cpp },
			{ ".h", Language::Header }, { ".hh", Language::Header }, { ".hpp", Language::Header },
			{ ".hxx", Language::Header }, { ".inl", Language::Header },
			{ ".md", Language::Document }, { ".markdown", Language::Document }, { ".rst", Language::Document },
			{ ".txt", Language::Document }, { ".adoc", Language::Document }, { ".asciidoc", Language::Document },
			{ ".cmake", Language::Build }, { ".sln", Language::Build }, { ".vcxproj", Language::Build },
			{ ".props", Language::Build }, { ".pri", Language::Build }, { ".pro", Language::Build },
		};
		const std::string name = Lower(fileName.substr(fileName.find_last_of("/\\") + 1));
		if (const auto found = byName.find(name); found != byName.end())
			return found->second;
		const std::size_t dot = name.rfind('.');
		if (dot == std::string::npos || dot == 0)
			return Language::Unknown;
		const auto found = byExtension.find(name.substr(dot));
		return found == byExtension.end() ? Language::Unknown : found->second;
	}

	const char* LanguageName(Language language)
	{
		switch (language)
		{
		case Language::Cpp: return "cpp";
		case Language::C: return "c";
		case Language::Header: return "cpp_header";
		case Language::Document: return "doc";
		case Language::Build: return "build";
		case Language::Unknown: return "unknown";
		}
		return "unknown";
	}

	bool IsDocument(Language language)
	{
		return language == Language::Document || language == Language::Build;
	}

	FileRules::FileRules(const IndexSettings& settings)
	{
		for (const std::string& glob : settings.includeGlobs)
			includeGlobs.push_back(Lower(glob));
		for (const std::string& glob : settings.documentGlobs)
			includeGlobs.push_back(Lower(glob));
		for (const std::string& glob : settings.excludeGlobs)
			excludeGlobs.push_back(Lower(glob));
		for (const std::string& folder : settings.excludeFolders)
			excludeFolders.insert(Lower(folder));
	}

	bool FileRules::SkipsFolder(std::string_view folderName) const
	{
		return (!folderName.empty() && folderName.front() == '.') || excludeFolders.count(Lower(folderName)) > 0;
	}

	bool FileRules::Accepts(std::string_view relPath) const
	{
		const std::string path = Lower(Slashes(relPath));
		const auto matches = [&](const std::string& glob) { return Matches(path, glob); };
		return std::any_of(includeGlobs.begin(), includeGlobs.end(), matches) &&
			std::none_of(excludeGlobs.begin(), excludeGlobs.end(), matches);
	}

	namespace
	{
		// Each "/**/" from 'from' on is tried as it is (one or more folders) and as "/" (no folder); at most eight of them.
		bool MatchesFolderStars(std::string_view path, const std::string& pattern, std::size_t from, int depth)
		{
			const std::size_t star = depth < 8 ? pattern.find("/**/", from) : std::string::npos;
			if (star == std::string::npos)
				return Wildcard(path, pattern);
			if (MatchesFolderStars(path, pattern, star + 1, depth + 1))
				return true;
			const std::string collapsed = pattern.substr(0, star) + "/" + pattern.substr(star + 4);
			return MatchesFolderStars(path, collapsed, star + 1, depth + 1);
		}
	}

	bool FileRules::Matches(std::string_view path, std::string_view pattern)
	{
		const std::string text(pattern);
		if (MatchesFolderStars(path, text, 0, 0))
			return true;
		return (pattern.substr(0, 3) == "**/" && MatchesFolderStars(path, text.substr(3), 0, 0));
	}
}
