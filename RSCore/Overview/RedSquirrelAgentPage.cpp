#include "RedSquirrelAgentPage.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "RedSquirrelHash.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return std::string();
			return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			std::string line;
			while (std::getline(stream, line))
			{
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				lines.push_back(line);
			}
			return lines;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string ReadAll(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream buffer;
			buffer << stream.rdbuf();
			return buffer.str();
		}

		std::string Sha256OfText(const std::string& text)
		{
			Sha256 hash;
			hash.Update(text);
			return hash.HexDigest();
		}
	}

	AgentPage ParseAgentPage(const std::string& text)
	{
		AgentPage page;
		const std::vector<std::string> lines = Lines(text);
		std::size_t at = 0;
		if (!lines.empty() && Trim(lines[0]) == "---")
		{
			std::size_t end = 1;
			while (end < lines.size() && Trim(lines[end]) != "---")
				++end;
			if (end < lines.size())
			{
				for (std::size_t index = 1; index < end; ++index)
				{
					const std::size_t colon = lines[index].find(':');
					if (colon == std::string::npos)
						continue;
					const std::string key = Lower(Trim(lines[index].substr(0, colon)));
					const std::string value = Trim(lines[index].substr(colon + 1));
					if (key == "source")
						page.source = value;
					else if (key == "sha256")
						page.sha256 = Lower(value);
					else if (key == "made_by")
						page.madeBy = value;
					page.found = true;
				}
				at = end + 1;
			}
		}

		const std::string kOneLine = "**In one line:**";
		AgentPageSection* open = nullptr;
		for (; at < lines.size(); ++at)
		{
			const std::string line = Trim(lines[at]);
			if (line.rfind("## ", 0) == 0)
			{
				page.sections.push_back({ Trim(line.substr(3)), std::string() });
				open = &page.sections.back();
				page.found = true;
			}
			else if (line.rfind("# ", 0) == 0 && open == nullptr)
				continue;   // the file name: the page shows its own title
			else if (open == nullptr && line.rfind(kOneLine, 0) == 0)
			{
				page.oneLine = Trim(line.substr(kOneLine.size()));
				page.found = true;
			}
			else if (open != nullptr)
			{
				open->markdown += lines[at] + "\n";
			}
		}
		for (AgentPageSection& section : page.sections)
			section.markdown = Trim(section.markdown);
		return page;
	}

	AgentPageState AgentPageStateFor(const AgentPage& page, const std::string& currentSha256)
	{
		if (page.sha256.empty() || currentSha256.empty())
			return AgentPageState::Unknown;
		return (Lower(currentSha256) == page.sha256 ? AgentPageState::Current : AgentPageState::OutOfDate);
	}

	std::filesystem::path AgentPagePath(const std::filesystem::path& root, const std::string& relPath)
	{
		return (root / ".redsquirrel" / "atlas" / std::filesystem::path(relPath + ".md"));
	}

	LoadedAgentPage LoadAgentPage(const std::filesystem::path& root, const std::string& relPath)
	{
		LoadedAgentPage loaded;
		std::error_code error;
		const std::filesystem::path file = AgentPagePath(root, relPath);
		if (!std::filesystem::is_regular_file(file, error))
			return loaded;
		loaded.page = ParseAgentPage(ReadAll(file));
		if (!loaded.page.found)
			return loaded;
		const std::string source = ReadAll(root / std::filesystem::path(relPath));
		if (source.empty())
			return loaded;
		loaded.state = AgentPageStateFor(loaded.page, Sha256OfText(source));
		if (loaded.state == AgentPageState::OutOfDate && source.find('\r') != std::string::npos)
		{
			std::string normalised;
			normalised.reserve(source.size());
			for (std::size_t index = 0; index < source.size(); ++index)
				if (!(source[index] == '\r' && index + 1 < source.size() && source[index + 1] == '\n'))
					normalised += source[index];
			loaded.state = AgentPageStateFor(loaded.page, Sha256OfText(normalised));
		}
		return loaded;
	}
}
