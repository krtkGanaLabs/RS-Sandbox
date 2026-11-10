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
		std::string_view TrimRight(std::string_view text)
		{
			while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
				text.remove_suffix(1);
			return text;
		}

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

		void AppendRun(std::vector<InlineRun>& runs, std::string text, uint8_t style, const std::string& color = std::string(),
			const std::string& target = std::string())
		{
			if (text.empty())
				return;
			InlineRun* last = runs.empty() ? nullptr : &runs.back();
			if (last != nullptr && last->style == style && last->color == color && last->target == target)
				last->text += text;
			else
				runs.push_back({ std::move(text), style, color, target });
		}

		bool EndsInBreak(const std::string& text)
		{
			return (text.size() > 2 && text.compare(text.size() - 2, 2, "  ") == 0);
		}

		std::string Lower(std::string_view text)
		{
			std::string lower(text);
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return lower;
		}

		// The colour in <span style="color: orange"> or <font color="#e07a3a">; empty when it names none.
		std::string ColorInTag(const std::string& tag)
		{
			static const std::regex color(R"(color\s*[:=]\s*["']?\s*(#[0-9a-f]{3,8}|[a-z]+))");
			std::smatch found;
			return (std::regex_search(tag, found, color) ? found[1].str() : std::string());
		}
	}

	std::vector<InlineRun> ParseInline(std::string_view text)
	{
		std::vector<InlineRun> runs;
		uint8_t style = StylePlain;
		std::vector<std::string> colors;   // open <span>/<font> colours, the innermost last
		std::string pending;
		const auto currentColor = [&]() { return (colors.empty() ? std::string() : colors.back()); };
		const auto flush = [&]()
		{
			AppendRun(runs, std::move(pending), style, currentColor());
			pending.clear();
		};
		// A paired marker (** ~~ ==) switches its style when it closes one, or when another one follows to close it.
		const auto toggle = [&](uint8_t flag, std::string_view marker, size_t& index)
		{
			if (text.substr(index, marker.size()) != marker)
				return false;
			const bool closing = (style & flag) != 0;
			const size_t after = index + marker.size();
			const bool opens = after < text.size() && text[after] != ' ' && text.find(marker, after + 1) != std::string_view::npos;
			if (!closing && !opens)
				return false;
			flush();
			style = static_cast<uint8_t>(style ^ flag);
			index = after;
			return true;
		};
		const auto setStyle = [&](uint8_t flag, bool on)
		{
			flush();
			style = static_cast<uint8_t>(on ? (style | flag) : (style & ~flag));
		};

		size_t index = 0;
		while (index < text.size())
		{
			const char character = text[index];
			if (character == '\\' && index + 1 < text.size() && std::string_view("\\`*_~=[]()<>#|!").find(text[index + 1]) != std::string_view::npos)
			{
				pending.push_back(text[index + 1]);   // \* is a star, not italics
				index += 2;
				continue;
			}
			if (character == '`')
			{
				const size_t close = text.find('`', index + 1);
				if (close != std::string_view::npos)
				{
					flush();
					AppendRun(runs, std::string(text.substr(index + 1, close - index - 1)), static_cast<uint8_t>(style | StyleCode), currentColor());
					index = close + 1;
					continue;
				}
			}
			if (character == '<')
			{
				// The few HTML tags documents use for what Markdown has no mark for; any other tag stays text.
				const size_t close = text.find('>', index);
				if (close != std::string_view::npos && close - index < 120)
				{
					const std::string tag = Lower(text.substr(index + 1, close - index - 1));
					const size_t nameEnd = tag.find_first_of(" \t/", 1);
					const std::string name = tag.substr(0, nameEnd);
					bool known = true;
					if (name == "br")
						pending.push_back('\n');
					else if (tag == "mark" || tag == "/mark")
						setStyle(StyleHighlight, tag[0] != '/');
					else if (tag == "b" || tag == "strong" || tag == "/b" || tag == "/strong")
						setStyle(StyleBold, tag[0] != '/');
					else if (tag == "i" || tag == "em" || tag == "/i" || tag == "/em")
						setStyle(StyleItalic, tag[0] != '/');
					else if (tag == "s" || tag == "del" || tag == "/s" || tag == "/del")
						setStyle(StyleStrike, tag[0] != '/');
					else if (name == "span" || name == "font")
					{
						flush();
						const std::string color = ColorInTag(tag);
						colors.push_back(color.empty() ? currentColor() : color);
					}
					else if (tag == "/span" || tag == "/font")
					{
						flush();
						if (!colors.empty())
							colors.pop_back();
					}
					else
						known = false;
					if (known)
					{
						index = close + 1;
						continue;
					}
				}
			}
			// A link keeps its words as a link run; a picture inside a line (a README badge) is dropped, also inside a link.
			if (character == '[' || (character == '!' && index + 1 < text.size() && text[index + 1] == '['))
			{
				const bool image = character == '!';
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
					int parentheses = 0;
					for (size_t at = target; at < text.size(); ++at)
					{
						if (text[at] == '(')
							++parentheses;
						else if (text[at] == ')' && --parentheses == 0)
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
					{
						flush();
						const std::string address(text.substr(target + 1, end - target - 1));
						for (const InlineRun& part : ParseInline(words))
							AppendRun(runs, part.text, static_cast<uint8_t>(part.style | style | StyleLink),
								part.color.empty() ? currentColor() : part.color, address);
					}
					index = end + 1;
					continue;
				}
			}
			if (toggle(StyleBold, "**", index) || toggle(StyleStrike, "~~", index) || toggle(StyleHighlight, "==", index))
				continue;
			if (character == '*')
			{
				const bool closing = (style & StyleItalic) != 0;
				const bool opens = index + 1 < text.size() && text[index + 1] != ' ' && text[index + 1] != '*' &&
					text.find('*', index + 1) != std::string_view::npos;
				if (closing || opens)
				{
					flush();
					style = static_cast<uint8_t>(style ^ StyleItalic);
					++index;
					continue;
				}
			}
			pending.push_back(character);
			++index;
		}
		flush();
		return runs;
	}

	std::vector<MarkdownBlock> ParseMarkdown(std::string_view text)
	{
		std::vector<MarkdownBlock> blocks;
		constexpr size_t none = static_cast<size_t>(-1);
		size_t paragraph = none;   // open paragraph that the next text line continues
		size_t code = none;        // open fenced code block
		std::string fence;         // what closes it: ``` or ::: (Azure DevOps wiki blocks, ":::mermaid" ... ":::")
		size_t table = none;       // open table that the next | row continues
		std::string paragraphText;
		bool breakAfter = false;   // the last text line ended with two spaces or a backslash: the next one starts a new line

		auto closeParagraph = [&]() {
			if (paragraph != none)
			{
				// A picture on its own line (a screenshot): its own block, drawn as a picture card where the app can.
				static const std::regex picture(R"(^\s*!\[([^\]]*)\]\(([^)\s]+)\)\s*$)");
				std::smatch found;
				// A file on this PC or in the repository; web pictures (badges, hosted logos) stay out, and so does SVG.
				const auto local = [](const std::string& path)
				{
					const std::string lower = Lower(path);
					const bool web = lower.rfind("http:", 0) == 0 || lower.rfind("https:", 0) == 0 || lower.rfind("data:", 0) == 0;
					return (!web && (lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".svg") != 0));
				};
				const bool plain = blocks[paragraph].kind == BlockKind::Paragraph;
				if (plain && std::regex_match(paragraphText, found, picture) && local(found[2].str()))
				{
					blocks[paragraph].kind = BlockKind::Image;
					blocks[paragraph].code = found[2].str();
					blocks[paragraph].runs = { InlineRun{ found[1].str(), StylePlain, std::string(), std::string() } };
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
			breakAfter = false;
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
				if (fence == "```" ? StartsWith(body, "```") : TrimRight(body) == ":::")
				{
					code = none;
					continue;
				}
				std::string& lines = blocks[code].code;
				lines += (lines.empty() ? "" : "\n") + std::string(line);
				continue;
			}
			if (StartsWith(body, ":::") && TrimRight(body) == ":::")
				continue;   // a closing ::: with nothing open: dropped, so it cannot swallow the rest
			if (StartsWith(body, "```") || StartsWith(body, ":::"))
			{
				// "```cpp", and the wiki's ":::mermaid" (also "::: mermaid"): a block whose lines are kept as they are.
				fence = std::string(body.substr(0, 3));
				std::string_view language = body.substr(3);
				while (!language.empty() && language.front() == ' ')
					language.remove_prefix(1);
				addBlock(BlockKind::Code, 0, "").language = std::string(TrimRight(language));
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
				std::string_view itemText = body.substr(2);
				int task = -1;   // - [ ] open, - [x] done
				if (itemText.size() >= 3 && itemText[0] == '[' && (itemText[1] == ' ' || itemText[1] == 'x' || itemText[1] == 'X') && itemText[2] == ']'
					&& (itemText.size() == 3 || itemText[3] == ' '))
				{
					task = itemText[1] == ' ' ? 0 : 1;
					itemText.remove_prefix((std::min)(itemText.size(), std::size_t(4)));
				}
				openItem(BlockKind::Bullet, static_cast<int>(indent / 2), itemText).task = task;
				breakAfter = false;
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
				const std::string_view quoted = body.substr(body.size() > 1 && body[1] == ' ' ? 2 : 1);
				if (paragraph != none && blocks[paragraph].kind == BlockKind::Quote)
				{
					// The quote goes on: a line joins it, a bare > starts a new paragraph inside it.
					if (quoted.find_first_not_of(' ') == std::string_view::npos)
					{
						if (!paragraphText.empty() && paragraphText.back() != '\n')
							paragraphText += "\n\n";
					}
					else
						paragraphText += (paragraphText.empty() || paragraphText.back() == '\n' ? "" : (breakAfter ? "\n" : " ")) + std::string(quoted);
					breakAfter = EndsInBreak(paragraphText);
					continue;
				}
				MarkdownBlock& quote = openItem(BlockKind::Quote, 0, quoted);
				// > [!NOTE], [!TIP], [!IMPORTANT], [!WARNING], [!CAUTION]: a callout, as on GitHub.
				static const std::regex calloutMark(R"(^\s*\[!(note|tip|important|warning|caution)\]\s*(.*)$)", std::regex::icase);
				std::smatch found;
				const std::string first(quoted);
				if (std::regex_match(first, found, calloutMark))
				{
					quote.callout = Lower(found[1].str());
					quote.calloutTitle = found[2].str();
					paragraphText.clear();
				}
				breakAfter = EndsInBreak(paragraphText);
				continue;
			}
			if (paragraph == none)
			{
				blocks.push_back({});
				paragraph = blocks.size() - 1;
			}
			std::string lineText(body);
			if (!lineText.empty() && lineText.back() == '\\')
				lineText.pop_back();   // a backslash at the end breaks the line, as two spaces do
			paragraphText += (paragraphText.empty() ? "" : (breakAfter ? "\n" : " ")) + lineText;
			breakAfter = body.back() == '\\' || (body.size() > 2 && body.compare(body.size() - 2, 2, "  ") == 0);
		}
		closeParagraph();
		return blocks;
	}

	std::string WrapSelection(const std::string& text, int& begin, int& end, const std::string& before, const std::string& after)
	{
		const int size = static_cast<int>(text.size());
		begin = (std::clamp)(begin, 0, size);
		end = (std::clamp)(end, 0, size);
		if (begin > end)
			std::swap(begin, end);
		const std::size_t from = static_cast<std::size_t>(begin);
		const std::size_t to = static_cast<std::size_t>(end);
		const int beforeSize = static_cast<int>(before.size());
		const bool wrapped = from >= before.size() && text.compare(from - before.size(), before.size(), before) == 0
			&& text.compare(to, after.size(), after) == 0;
		if (wrapped && begin != end)
		{
			begin -= beforeSize;
			end -= beforeSize;
			return (text.substr(0, from - before.size()) + text.substr(from, to - from) + text.substr(to + after.size()));
		}
		const std::string changed = text.substr(0, from) + before + text.substr(from, to - from) + after + text.substr(to);
		begin += beforeSize;
		end += beforeSize;
		return changed;
	}

	std::string PrefixLines(const std::string& text, int& begin, int& end, const std::string& prefix)
	{
		const int size = static_cast<int>(text.size());
		begin = (std::clamp)(begin, 0, size);
		end = (std::clamp)(end, 0, size);
		if (begin > end)
			std::swap(begin, end);
		std::size_t first = text.rfind('\n', begin == 0 ? 0 : static_cast<std::size_t>(begin - 1));
		first = (begin == 0 || first == std::string::npos) ? 0 : first + 1;
		std::vector<std::size_t> starts;   // the start of every line the selection touches
		for (std::size_t at = first; at <= static_cast<std::size_t>(end);)
		{
			starts.push_back(at);
			const std::size_t newline = text.find('\n', at);
			if (newline == std::string::npos || newline >= static_cast<std::size_t>(end))
				break;
			at = newline + 1;
		}
		const bool all = std::all_of(starts.begin(), starts.end(), [&](std::size_t at) { return text.compare(at, prefix.size(), prefix) == 0; });
		std::string changed = text;
		const int step = static_cast<int>(prefix.size());
		for (auto at = starts.rbegin(); at != starts.rend(); ++at)
		{
			if (all)
				changed.erase(*at, prefix.size());
			else
				changed.insert(*at, prefix);
		}
		const int moved = step * static_cast<int>(starts.size());
		begin = all ? (std::max)(static_cast<int>(first), begin - step) : begin + step;
		end = all ? (std::max)(begin, end - moved) : end + moved;
		return changed;
	}
}
