#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	enum class BlockKind { Paragraph, Heading, Bullet, Numbered, Code, Quote, Rule, Table, Image };   // Image: a paragraph that is only ![alt](path); path in code

	enum InlineStyle : uint8_t
	{
		StylePlain = 0, StyleBold = 1, StyleItalic = 2, StyleCode = 4,
		StyleStrike = 8,       // ~~gone~~
		StyleHighlight = 16,   // ==marked== or <mark>
		StyleLink = 32         // [words](target)
	};

	struct InlineRun
	{
		std::string text;      // may hold '\n' for a line break (<br>, two spaces at a line's end)
		uint8_t style = StylePlain;
		std::string color;     // <span style="color:orange">: a colour name or #rrggbb; empty is the text colour
		std::string target;    // a link's address
	};

	struct MarkdownBlock
	{
		BlockKind kind = BlockKind::Paragraph;
		int level = 0;              // heading 1..6, list nesting from 0
		int number = 0;             // numbered list item
		int task = -1;              // a task list item (- [ ] / - [x]): 0 open, 1 done; -1 not a task
		std::string callout;        // a quote opening with [!NOTE], [!TIP], [!IMPORTANT], [!WARNING] or [!CAUTION]: that word, lower case
		std::string calloutTitle;   // words after the mark on its line ("> [!WARNING] Motion is gated"); empty: the callout's own name
		std::string language;       // code block
		std::string code;           // code block text, lines joined with '\n'
		std::vector<InlineRun> runs;
		std::vector<std::vector<std::vector<InlineRun>>> cells;   // table: rows of cells, the header row first
	};

	// The Markdown that model replies and documents use: headings, paragraphs, lists and task lists, quotes and
	// callouts, rules, fenced code (an unclosed fence runs to the end, as while streaming), tables, pictures on their
	// own line, and inline **bold**, *italic*, ~~strike~~, ==highlight==, `code`, [links](...), <br> and
	// <span style="color:...">colour</span> (also <mark>, <b>, <i>, <s>, <font color>). Web pictures (badges) and
	// HTML lines (<p>, <img>) are left out. Anything else stays plain text.
	std::vector<MarkdownBlock> ParseMarkdown(std::string_view text);
	std::vector<InlineRun> ParseInline(std::string_view text);

	// The edits an editor's formatting buttons make; begin and end (byte offsets of the selection) move with the text.
	// Wraps the selection in the marks, or takes them off when it is wrapped already; an empty selection gets both marks.
	std::string WrapSelection(const std::string& text, int& begin, int& end, const std::string& before, const std::string& after);
	// Puts the prefix in front of every line the selection touches, or takes it off when all of them have it.
	std::string PrefixLines(const std::string& text, int& begin, int& end, const std::string& prefix);
}
