#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	enum class DiffRowKind { Context, Added, Removed, Gap };

	enum class SpanKind { Keyword, Type, String, Comment, Number, Function, AddStrong, RemoveStrong };

	// [begin, end) in bytes of the row text.
	struct DiffSpan
	{
		size_t begin = 0;
		size_t end = 0;
		SpanKind kind = SpanKind::Keyword;
	};

	struct DiffRow
	{
		DiffRowKind kind = DiffRowKind::Context;
		int oldLine = 0;   // 0 when the row has no old line
		int newLine = 0;   // 0 when the row has no new line
		std::string text;  // without the leading ' ', '+' or '-'
		std::vector<DiffSpan> spans;
	};

	// One hunk as the core sends it; span columns count characters, not bytes.
	struct DiffHunkInput
	{
		int oldStart = 0;
		int newStart = 0;
		std::vector<std::string> lines;
		struct Span { int begin = 0; int end = 0; std::string kind; };
		std::vector<std::vector<Span>> spans;
	};

	struct DiffFile
	{
		std::string relPath;
		int added = 0;
		int removed = 0;
		std::vector<DiffRow> rows;
	};

	std::optional<SpanKind> SpanKindFromName(std::string_view name);

	// Rows with line numbers; a Gap row separates hunks.
	std::vector<DiffRow> RowsFromHunks(const std::vector<DiffHunkInput>& hunks);

	// Fallback when only the unified text is known (no colours, numbers from the @@ headers).
	std::vector<DiffRow> RowsFromUnified(std::string_view unified);
	// A unified diff over several files, one DiffFile each, named by its "+++ b/<path>" line;
	// text before the first file (a summary line) is left out.
	std::vector<DiffFile> FilesFromUnified(std::string_view unified);

	// For a removed block followed by an added block, marks what changed inside each
	// line pair (common start and end stay plain). Used when the core sent no spans.
	void MarkChangedWords(std::vector<DiffRow>& rows);

	// One line of a side-by-side view: indexes into the rows, -1 for an empty side.
	struct SideBySideRow
	{
		int left = -1;    // context, removed or gap
		int right = -1;   // context, added or gap
	};

	// Context and gaps sit on both sides; a removed block lines up with the added block after it.
	std::vector<SideBySideRow> PairSideBySide(const std::vector<DiffRow>& rows);

	// Replaces tabs with spaces up to the next tab stop and moves the spans with the text.
	void ExpandTabs(DiffRow& row, int tabWidth);

	// Byte offset of character `column` in UTF-8 `text`, clamped to its size.
	size_t ByteOffsetOfColumn(std::string_view text, int column);
}
