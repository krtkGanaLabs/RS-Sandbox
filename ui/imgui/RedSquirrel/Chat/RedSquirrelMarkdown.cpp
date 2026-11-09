#include "RedSquirrelMarkdown.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <utility>

namespace redsquirrel
{
	namespace
	{
		size_t LeadingSpaces(std::string_view line)
		{
			size_t count = 0;
			while (count < line.size() && line[count] == ' ')
				++count;
			return count;
		}

		bool StartsWith(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

		bool IsRule(std::string_view line)
		{
			size_t marks = 0;
			for (char character : line)
			{
				if (character == '-' || character == '*' || character == '_')
					++marks;
				else if (character != ' ')
					return false;
			}
			return (marks >= 3);
		}

		// "12. text" -> number 12 and the text after the marker.
		bool NumberedItem(std::string_view line, int& number, std::string_view& rest)
		{
			size_t digits = 0;
			while (digits < line.size() && digits < 9 && std::isdigit(static_cast<unsigned char>(line[digits])))
				++digits;
			if (digits == 0 || digits + 1 >= line.size() || (line[digits] != '.' && line[digits] != ')') || line[digits + 1] != ' ')
				return false;
			number = std::stoi(std::string(line.substr(0, digits)));
			rest = line.substr(digits + 2);
			return true;
		}

		void AppendRun(std::vector<InlineRun>& runs, std::string text, uint8_t style)
		{
			if (text.empty())
				return;
			if (!runs.empty() && runs.back().style == style)
				runs.back().text += text;
			else
				runs.push_back({ std::move(text), style });
		}
	}

	std::vector<InlineRun> ParseInline(std::string_view text)
	{
		std::vector<InlineRun> runs;
		uint8_t style = StylePlain;
		std::string pending;
		size_t index = 0;
		while (index < text.size())
		{
			if (text[index] == '`')
			{
				const size_t close = text.find('`', index + 1);
				if (close != std::string_view::npos)
				{
					AppendRun(runs, std::move(pending), style);
					pending.clear();
					AppendRun(runs, std::string(text.substr(index + 1, close - index - 1)), static_cast<uint8_t>(style | StyleCode));
					index = close + 1;
					continue;
				}
			}
			// A link keeps its words; an image (a README badge) is dropped, also inside a link.
			if (text[index] == '[' || (text[index] == '!' && index + 1 < text.size() && text[index + 1] == '['))
			{
				const bool image = text[index] == '!';
				const size_t open = index + (image ? 1 : 0);
				size_t depth = 0;
				size_t close = std::string_view::npos;
				for (size_t at = open; at < text.size(); ++at)
				{
					if (text[at] == '[')
						++depth;
					else if (text[at] == ']' && --depth == 0)
					{
						close = at;
						break;
					}
				}
				const size_t target = close == std::string_view::npos ? close : close + 1;
				size_t end = std::string_view::npos;   // the ')' that closes the address, which may hold (...) itself
				if (target < text.size() && text[target] == '(')
				{
					int open = 0;
					for (size_t at = target; at < text.size(); ++at)
					{
						if (text[at] == '(')
							++open;
						else if (text[at] == ')' && --open == 0)
						{
							end = at;
							break;
						}
					}
				}
				if (end != std::string_view::npos)
				{
					const std::string_view words = text.substr(open + 1, close - open - 1);
					if (!image && !StartsWith(words, "!["))
						pending += words;
					index = end + 1;
					continue;
				}
			}
			if (StartsWith(text.substr(index), "**"))
			{
				const bool closing = (style & StyleBold) != 0;
				if (closing || text.find("**", index + 2) != std::string_view::npos)
				{
					AppendRun(runs, std::move(pending), style);
					pending.clear();
					style = static_cast<uint8_t>(style ^ StyleBold);
					index += 2;
					continue;
				}
			}
			if (text[index] == '*')
			{
				const bool closing = (style & StyleItalic) != 0;
				const bool opens = index + 1 < text.size() && text[index + 1] != ' ' && text[index + 1] != '*' &&
					text.find('*', index + 1) != std::string_view::npos;
				if (closing || opens)
				{
					AppendRun(runs, std::move(pending), style);
					pending.clear();
					style = static_cast<uint8_t>(style ^ StyleItalic);
					++index;
					continue;
				}
			}
			pending.push_back(text[index]);
			++index;
		}
		AppendRun(runs, std::move(pending), style);
		return runs;
	}

	std::vector<MarkdownBlock> ParseMarkdown(std::string_view text)
	{
		std::vector<MarkdownBlock> blocks;
		constexpr size_t none = static_cast<size_t>(-1);
		size_t paragraph = none;   // open paragraph that the next text line continues
		size_t code = none;        // open fenced code block
		size_t table = none;       // open table that the next | row continues
		std::string paragraphText;

		auto closeParagraph = [&]() {
			if (paragraph != none)
			{
				// A picture on its own line (a screenshot): its own block, drawn as a picture card where the app can.
				static const std::regex picture(R"(^\s*!\[([^\]]*)\]\(([^)\s]+)\)\s*$)");
				std::smatch found;
				// Only a file on this PC by its full path (D:/..., /home/...): a README's own pictures and badges stay out.
				const auto onThisPc = [](const std::string& path)
				{
					return (path.rfind("/", 0) == 0 || path.rfind("file:", 0) == 0 || (path.size() > 2 && path[1] == ':' && (path[2] == '/' || path[2] == '\\')));
				};
				const bool plain = blocks[paragraph].kind == BlockKind::Paragraph;
				if (plain && std::regex_match(paragraphText, found, picture) && onThisPc(found[2].str()))
				{
					blocks[paragraph].kind = BlockKind::Image;
					blocks[paragraph].code = found[2].str();
					blocks[paragraph].runs = { InlineRun{ found[1].str(), StylePlain } };
					paragraph = none;
					paragraphText.clear();
					return;
				}
				blocks[paragraph].runs = ParseInline(paragraphText);
				const bool empty = std::all_of(blocks[paragraph].runs.begin(), blocks[paragraph].runs.end(),
					[](const InlineRun& run) { return run.text.find_first_not_of(" \t") == std::string::npos; });
				if (plain && empty && paragraph + 1 == blocks.size())
					blocks.pop_back();   // only images (README badges): nothing to read
			}
			paragraph = none;
			paragraphText.clear();
		};
		auto addBlock = [&](BlockKind kind, int level, std::string_view content) -> MarkdownBlock& {
			closeParagraph();
			MarkdownBlock block;
			block.kind = kind;
			block.level = level;
			block.runs = ParseInline(content);
			blocks.push_back(std::move(block));
			return blocks.back();
		};
		// A list item or quote stays open, so a wrapped line under it joins its text.
		auto openItem = [&](BlockKind kind, int level, std::string_view content) -> MarkdownBlock& {
			closeParagraph();
			MarkdownBlock block;
			block.kind = kind;
			block.level = level;
			blocks.push_back(std::move(block));
			paragraph = blocks.size() - 1;
			paragraphText = std::string(content);
			return blocks.back();
		};

		while (!text.empty())
		{
			const size_t end = text.find('\n');
			std::string_view line = text.substr(0, end);
			text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);

			const size_t indent = LeadingSpaces(line);
			const std::string_view body = line.substr(indent);

			if (code != none)
			{
				if (StartsWith(body, "```"))
				{
					code = none;
					continue;
				}
				std::string& lines = blocks[code].code;
				lines += (lines.empty() ? "" : "\n") + std::string(line);
				continue;
			}
			if (StartsWith(body, "```"))
			{
				addBlock(BlockKind::Code, 0, "").language = std::string(body.substr(3));
				code = blocks.size() - 1;
				continue;
			}
			if (body.empty() || (body[0] == '<' && body.back() == '>'))
			{
				closeParagraph();   // a blank line, or an HTML line from a README
				table = none;
				continue;
			}
			if (body[0] == '|')
			{
				// A table row: cells between the pipes. The |---|:--:| row under the header is left out.
				std::string_view cellsText = body.substr(1);
				if (!cellsText.empty() && cellsText.back() == '|')
					cellsText.remove_suffix(1);
				if (cellsText.find_first_not_of("-:| ") == std::string_view::npos)
					continue;
				if (table == none)
				{
					addBlock(BlockKind::Table, 0, "");
					table = blocks.size() - 1;
				}
				std::vector<std::vector<InlineRun>> row;
				size_t start = 0;
				while (start <= cellsText.size())
				{
					size_t bar = cellsText.find('|', start);
					if (bar == std::string_view::npos)
						bar = cellsText.size();
					std::string_view cell = cellsText.substr(start, bar - start);
					while (!cell.empty() && cell.front() == ' ')
						cell.remove_prefix(1);
					while (!cell.empty() && cell.back() == ' ')
						cell.remove_suffix(1);
					row.push_back(ParseInline(cell));
					start = bar + 1;
				}
				blocks[table].cells.push_back(std::move(row));
				continue;
			}
			table = none;
			if (body[0] == '#')
			{
				size_t level = 0;
				while (level < body.size() && level < 6 && body[level] == '#')
					++level;
				if (level < body.size() && body[level] == ' ')
				{
					addBlock(BlockKind::Heading, static_cast<int>(level), body.substr(level + 1));
					continue;
				}
			}
			if (IsRule(body))
			{
				addBlock(BlockKind::Rule, 0, "");
				continue;
			}
			if (body.size() > 1 && (body[0] == '-' || body[0] == '*' || body[0] == '+') && body[1] == ' ')
			{
				openItem(BlockKind::Bullet, static_cast<int>(indent / 2), body.substr(2));
				continue;
			}
			int number = 0;
			std::string_view rest;
			if (NumberedItem(body, number, rest))
			{
				openItem(BlockKind::Numbered, static_cast<int>(indent / 2), rest).number = number;
				continue;
			}
			if (body[0] == '>')
			{
				openItem(BlockKind::Quote, 0, body.substr(body.size() > 1 && body[1] == ' ' ? 2 : 1));
				continue;
			}
			if (paragraph == none)
			{
				blocks.push_back({});
				paragraph = blocks.size() - 1;
			}
			paragraphText += (paragraphText.empty() ? "" : " ") + std::string(body);
		}
		closeParagraph();
		return blocks;
	}
}
