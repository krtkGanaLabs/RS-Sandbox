#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	enum class BlockKind { Paragraph, Heading, Bullet, Numbered, Code, Quote, Rule };

	enum InlineStyle : uint8_t { StylePlain = 0, StyleBold = 1, StyleItalic = 2, StyleCode = 4 };

	struct InlineRun
	{
		std::string text;
		uint8_t style = StylePlain;
	};

	struct MarkdownBlock
	{
		BlockKind kind = BlockKind::Paragraph;
		int level = 0;              // heading 1..6, list nesting from 0
		int number = 0;             // numbered list item
		std::string language;       // code block
		std::string code;           // code block text, lines joined with '\n'
		std::vector<InlineRun> runs;
	};

	// The subset model replies use: headings, paragraphs, lists, quotes, rules,
	// fenced code (an unclosed fence runs to the end, as while streaming),
	// and inline **bold**, *italic* and `code`. Anything else stays plain text.
	std::vector<MarkdownBlock> ParseMarkdown(std::string_view text);
	std::vector<InlineRun> ParseInline(std::string_view text);
}
