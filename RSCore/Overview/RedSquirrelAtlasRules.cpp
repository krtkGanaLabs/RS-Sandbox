#include "RedSquirrelAtlasRules.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	namespace
	{
		std::string Letters(const std::string& text)
		{
			std::string letters;
			for (const char character : text)
				if (std::isalnum(static_cast<unsigned char>(character)))
					letters += static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			return letters;
		}

		std::string Plain(int count, const char* one, const char* many)
		{
			return (std::to_string(count) + " " + (count == 1 ? one : many));
		}
	}

	bool ModuleFoldsIntoFile(int fileCount)
	{
		return (fileCount >= 1 && fileCount <= kFoldIntoFileMostFiles);
	}

	bool IsSmallFunction(int lines, int callers)
	{
		return (lines <= kSmallFunctionMostLines && callers <= kSmallFunctionMostCallers);
	}

	bool SectionHasContent(const AtlasSection& section)
	{
		return (!section.rows.empty() || section.hidden > 0);
	}

	bool SentenceRepeatsName(const std::string& sentence, const std::string& name)
	{
		const std::string said = Letters(sentence);
		if (said.empty())
			return true;
		const std::size_t split = name.rfind("::");
		const std::string shortName = Letters(split == std::string::npos ? name : name.substr(split + 2));
		return (said == shortName || said == Letters(name));
	}

	std::string HonestLine(const AtlasHonestFacts& facts)
	{
		std::string line;
		if (facts.classes > 0)
			line = Plain(facts.classes, "class", "classes");
		if (facts.functions > 0)
			line += (line.empty() ? "" : ", ") + Plain(facts.functions, "function", "functions");
		if (line.empty() && facts.lines > 0)
			line = Plain(facts.lines, "line", "lines");
		if (!facts.callers.empty())
		{
			std::string who = "`" + facts.callers[0] + "`";
			if (facts.callers.size() == 2)
				who += " and `" + facts.callers[1] + "`";
			else if (facts.callers.size() > 2)
				who += ", `" + facts.callers[1] + "` and " + std::to_string(facts.callers.size() - 2) + " more";
			line += (line.empty() ? "Called from " : ", called from ") + who;
		}
		if (!facts.changedSubject.empty())
		{
			line += (line.empty() ? "Changed last in " : "; changed last in ") + ("\"" + facts.changedSubject + "\"");
			if (!facts.changedWhen.empty())
				line += ", " + facts.changedWhen;
		}
		if (line.empty())
			return line;
		return (line + ".");
	}

	std::string CountsLine(const std::vector<std::pair<int, std::pair<const char*, const char*>>>& counts)
	{
		std::string line;
		for (const auto& [count, words] : counts)
			if (count > 0)
				line += (line.empty() ? "" : " \xC2\xB7 ") + Plain(count, words.first, words.second);
		return line;
	}

	void TidyPage(AtlasPage& page, const AtlasHonestFacts& facts)
	{
		std::vector<AtlasSection> kept;
		for (AtlasSection& section : page.sections)
		{
			if (SectionHasContent(section))
				kept.push_back(std::move(section));
			else if (!section.note.empty())
				page.quiet.push_back(section.note);
		}
		page.sections = std::move(kept);
		page.sentences.erase(std::remove_if(page.sentences.begin(), page.sentences.end(),
			[&page](const std::string& sentence) { return SentenceRepeatsName(sentence, page.name); }), page.sentences.end());
		if (page.sentences.empty())
		{
			const std::string line = HonestLine(facts);
			if (!line.empty())
				page.sentences.push_back(line);
		}
	}
}
