#include "RedSquirrelDocumentSplitter.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMaxBodyCharacters = 4000;

		struct Heading
		{
			int line = 0;        // 1-based
			int level = 1;
			std::string title;
			std::size_t bodyStart = 0;   // index of the first body line
		};

		std::string_view Trim(std::string_view text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		std::vector<std::string_view> SplitLines(std::string_view text)
		{
			std::vector<std::string_view> lines;
			std::size_t start = 0;
			while (start < text.size())
			{
				std::size_t end = text.find('\n', start);
				if (end == std::string_view::npos)
					end = text.size();
				std::string_view line = text.substr(start, end - start);
				if (!line.empty() && line.back() == '\r')
					line.remove_suffix(1);
				lines.push_back(line);
				start = end + 1;
			}
			return lines;
		}

		bool IsFence(std::string_view line)
		{
			line = Trim(line);
			return line.substr(0, 3) == "```" || line.substr(0, 3) == "~~~";
		}

		// "## Title ##" gives level 2 and "Title".
		bool AtxHeading(std::string_view line, int& level, std::string& title)
		{
			std::size_t hashes = 0;
			while (hashes < line.size() && line[hashes] == '#')
				++hashes;
			if (hashes == 0 || hashes > 6 || hashes >= line.size() || !std::isspace(static_cast<unsigned char>(line[hashes])))
				return false;
			std::string_view rest = Trim(line.substr(hashes));
			while (!rest.empty() && rest.back() == '#')
				rest.remove_suffix(1);
			rest = Trim(rest);
			if (rest.empty())
				return false;
			level = static_cast<int>(hashes);
			title = std::string(rest);
			return true;
		}

		// "====" or "----" (Markdown), or three or more of one punctuation character (reStructuredText).
		bool IsUnderline(std::string_view line)
		{
			line = Trim(line);
			if (line.empty() || std::any_of(line.begin(), line.end(), [&](char character) { return character != line[0]; }))
				return false;
			if (line[0] == '=' || line[0] == '-')
				return true;
			return line.size() >= 3 && std::string_view("~^\"'`*+#").find(line[0]) != std::string_view::npos;
		}

		std::vector<Heading> FindHeadings(const std::vector<std::string_view>& lines)
		{
			std::vector<Heading> found;
			bool inFence = false;
			for (std::size_t index = 0; index < lines.size(); ++index)
			{
				const std::string_view line = lines[index];
				if (IsFence(line))
				{
					inFence = !inFence;
					continue;
				}
				if (inFence)
					continue;
				Heading heading;
				if (AtxHeading(line, heading.level, heading.title))
				{
					heading.line = static_cast<int>(index) + 1;
					heading.bodyStart = index + 1;
					found.push_back(std::move(heading));
					continue;
				}
				if (index == 0 || !IsUnderline(line))
					continue;
				const std::string_view title = Trim(lines[index - 1]);
				if (title.empty() || IsFence(lines[index - 1]) || Trim(line).size() < title.size() / 2)
					continue;
				if (!found.empty() && found.back().line == static_cast<int>(index))
					continue;   // the title line is already a heading
				const char mark = Trim(line)[0];
				found.push_back({ static_cast<int>(index), mark == '=' || mark == '#' ? 1 : 2, std::string(title), index + 1 });
			}
			return found;
		}

		std::string Body(const std::vector<std::string_view>& lines, std::size_t from, std::size_t to)
		{
			std::string body;
			for (std::size_t index = from; index < to && index < lines.size(); ++index)
			{
				body.append(lines[index]);
				body.push_back('\n');
			}
			const std::string trimmed(Trim(body));
			if (trimmed.size() < kMaxBodyCharacters)
				return trimmed;
			// Cut at the last line end inside the limit, so a cited section never ends in the middle of a line.
			const std::size_t lineEnd = trimmed.rfind('\n', kMaxBodyCharacters);
			return (trimmed.substr(0, lineEnd == std::string::npos ? kMaxBodyCharacters : lineEnd));
		}

		std::string FileName(const std::string& relPath)
		{
			return relPath.substr(relPath.rfind('/') + 1);
		}
	}

	std::vector<DocumentSection> SplitDocument(std::string_view text, const std::string& relPath, Language language)
	{
		const std::vector<std::string_view> lines = SplitLines(text);
		if (lines.empty())
			return {};
		const int lineCount = static_cast<int>(lines.size());
		const std::vector<Heading> headings = language == Language::Build ? std::vector<Heading>() : FindHeadings(lines);
		if (headings.empty())
			return { { FileName(relPath), 1, 1, lineCount, Body(lines, 0, lines.size()), {} } };

		std::vector<DocumentSection> sections;
		const int firstHeading = headings.front().line;
		if (firstHeading > 1)
		{
			std::string preamble = Body(lines, 0, static_cast<std::size_t>(firstHeading - 1));
			if (!preamble.empty())
				sections.push_back({ FileName(relPath), 1, 1, firstHeading - 1, std::move(preamble), {} });
		}
		std::vector<std::pair<int, std::string>> open;   // level and title of enclosing headings
		for (std::size_t position = 0; position < headings.size(); ++position)
		{
			const Heading& heading = headings[position];
			const int end = position + 1 < headings.size() ? headings[position + 1].line - 1 : lineCount;
			while (!open.empty() && open.back().first >= heading.level)
				open.pop_back();
			DocumentSection section{ heading.title, heading.level, heading.line, (std::max)(heading.line, end),
				Body(lines, heading.bodyStart, static_cast<std::size_t>(end)), {} };
			for (const auto& [level, title] : open)
				section.ancestors.push_back(title);
			sections.push_back(std::move(section));
			open.emplace_back(heading.level, heading.title);
		}
		return sections;
	}
}
