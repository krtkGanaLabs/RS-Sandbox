#include "RedSquirrelDiffModel.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>

namespace redsquirrel
{
	namespace
	{
		DiffRowKind KindOfMarker(char marker)
		{
			switch (marker)
			{
			case '+': return DiffRowKind::Added;
			case '-': return DiffRowKind::Removed;
			default:  return DiffRowKind::Context;
			}
		}

		// Adds a row for one unified line and advances the line counters.
		void AppendLine(std::vector<DiffRow>& rows, std::string_view line, int& oldLine, int& newLine)
		{
			DiffRow row;
			row.kind = line.empty() ? DiffRowKind::Context : KindOfMarker(line.front());
			row.text = std::string(line.empty() ? line : line.substr(1));
			if (row.kind != DiffRowKind::Added)
				row.oldLine = oldLine++;
			if (row.kind != DiffRowKind::Removed)
				row.newLine = newLine++;
			rows.push_back(std::move(row));
		}

		int NumberAfter(std::string_view text, char sign)
		{
			const size_t at = text.find(sign);
			if (at == std::string_view::npos)
				return 0;
			return std::atoi(std::string(text.substr(at + 1, 12)).c_str());
		}
	}

	namespace
	{
		bool IsContinuation(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) == 0x80; }

		void MarkPair(DiffRow& removed, DiffRow& added)
		{
			const std::string& before = removed.text;
			const std::string& after = added.text;
			size_t prefix = 0;
			while (prefix < before.size() && prefix < after.size() && before[prefix] == after[prefix])
				++prefix;
			while (prefix > 0 && prefix < before.size() && IsContinuation(before[prefix]))
				--prefix;
			size_t suffix = 0;
			while (suffix < before.size() - prefix && suffix < after.size() - prefix &&
				before[before.size() - 1 - suffix] == after[after.size() - 1 - suffix])
				++suffix;
			while (suffix > 0 && IsContinuation(before[before.size() - suffix]))
				--suffix;
			if (prefix + suffix == 0)
				return;   // nothing in common: the whole line is the change, its background says enough
			if (prefix < before.size() - suffix)
				removed.spans.push_back({ prefix, before.size() - suffix, SpanKind::RemoveStrong });
			if (prefix < after.size() - suffix)
				added.spans.push_back({ prefix, after.size() - suffix, SpanKind::AddStrong });
		}
	}

	std::vector<SideBySideRow> PairSideBySide(const std::vector<DiffRow>& rows)
	{
		std::vector<SideBySideRow> pairs;
		size_t index = 0;
		while (index < rows.size())
		{
			if (rows[index].kind == DiffRowKind::Context || rows[index].kind == DiffRowKind::Gap)
			{
				pairs.push_back({ static_cast<int>(index), static_cast<int>(index) });
				++index;
				continue;
			}
			const size_t removedStart = index;
			while (index < rows.size() && rows[index].kind == DiffRowKind::Removed)
				++index;
			const size_t addedStart = index;
			while (index < rows.size() && rows[index].kind == DiffRowKind::Added)
				++index;
			const size_t removed = addedStart - removedStart;
			const size_t added = index - addedStart;
			for (size_t row = 0; row < (std::max)(removed, added); ++row)
				pairs.push_back({ row < removed ? static_cast<int>(removedStart + row) : -1,
					row < added ? static_cast<int>(addedStart + row) : -1 });
		}
		return pairs;
	}

	void MarkChangedWords(std::vector<DiffRow>& rows)
	{
		size_t index = 0;
		while (index < rows.size())
		{
			if (rows[index].kind != DiffRowKind::Removed)
			{
				++index;
				continue;
			}
			const size_t removedStart = index;
			while (index < rows.size() && rows[index].kind == DiffRowKind::Removed)
				++index;
			const size_t addedStart = index;
			while (index < rows.size() && rows[index].kind == DiffRowKind::Added)
				++index;
			const size_t pairs = (std::min)(addedStart - removedStart, index - addedStart);
			for (size_t pair = 0; pair < pairs; ++pair)
				MarkPair(rows[removedStart + pair], rows[addedStart + pair]);
		}
	}

	void ExpandTabs(DiffRow& row, int tabWidth)
	{
		if (row.text.find('\t') == std::string::npos)
			return;
		std::string expanded;
		std::vector<size_t> newOffset(row.text.size() + 1, 0);   // old byte offset -> new byte offset
		int column = 0;
		for (size_t i = 0; i < row.text.size(); ++i)
		{
			newOffset[i] = expanded.size();
			const char character = row.text[i];
			if (character == '\t')
			{
				const int spaces = tabWidth - column % tabWidth;
				expanded.append(static_cast<size_t>(spaces), ' ');
				column += spaces;
				continue;
			}
			expanded.push_back(character);
			if ((static_cast<unsigned char>(character) & 0xC0) != 0x80)   // count characters, not continuation bytes
				++column;
		}
		newOffset[row.text.size()] = expanded.size();
		for (DiffSpan& span : row.spans)
		{
			span.begin = newOffset[span.begin];
			span.end = newOffset[span.end];
		}
		row.text = std::move(expanded);
	}

	std::optional<SpanKind> SpanKindFromName(std::string_view name)
	{
		static const std::array<std::pair<std::string_view, SpanKind>, 8> names = { {
			{ "keyword", SpanKind::Keyword }, { "type", SpanKind::Type }, { "string", SpanKind::String },
			{ "comment", SpanKind::Comment }, { "number", SpanKind::Number }, { "function", SpanKind::Function },
			{ "add_strong", SpanKind::AddStrong }, { "remove_strong", SpanKind::RemoveStrong },
		} };
		for (const auto& [text, kind] : names)
			if (text == name)
				return kind;
		return std::nullopt;
	}

	size_t ByteOffsetOfColumn(std::string_view text, int column)
	{
		size_t offset = 0;
		for (int characters = 0; characters < column && offset < text.size(); ++characters)
		{
			const unsigned char lead = static_cast<unsigned char>(text[offset]);
			const size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
			offset += length;
		}
		return (offset < text.size() ? offset : text.size());
	}

	std::vector<DiffRow> RowsFromHunks(const std::vector<DiffHunkInput>& hunks)
	{
		std::vector<DiffRow> rows;
		for (size_t hunkIndex = 0; hunkIndex < hunks.size(); ++hunkIndex)
		{
			const DiffHunkInput& hunk = hunks[hunkIndex];
			if (hunkIndex > 0)
				rows.push_back({ DiffRowKind::Gap, 0, 0, "", {} });
			int oldLine = hunk.oldStart;
			int newLine = hunk.newStart;
			for (size_t lineIndex = 0; lineIndex < hunk.lines.size(); ++lineIndex)
			{
				AppendLine(rows, hunk.lines[lineIndex], oldLine, newLine);
				if (lineIndex >= hunk.spans.size())
					continue;
				DiffRow& row = rows.back();
				for (const DiffHunkInput::Span& span : hunk.spans[lineIndex])
				{
					const auto kind = SpanKindFromName(span.kind);
					const size_t begin = ByteOffsetOfColumn(row.text, span.begin);
					const size_t end = ByteOffsetOfColumn(row.text, span.end);
					if (kind && begin < end)
						row.spans.push_back({ begin, end, *kind });
				}
			}
		}
		for (DiffRow& row : rows)
		{
			ExpandTabs(row, 4);
			std::stable_sort(row.spans.begin(), row.spans.end(),
				[](const DiffSpan& left, const DiffSpan& right) { return left.begin < right.begin; });
		}
		return rows;
	}

	std::vector<DiffRow> RowsFromUnified(std::string_view unified)
	{
		std::vector<DiffRow> rows;
		int oldLine = 0;
		int newLine = 0;
		bool inHunk = false;
		while (!unified.empty())
		{
			const size_t end = unified.find('\n');
			std::string_view line = unified.substr(0, end);
			unified = end == std::string_view::npos ? std::string_view() : unified.substr(end + 1);
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			if (line.rfind("@@", 0) == 0)
			{
				if (inHunk)
					rows.push_back({ DiffRowKind::Gap, 0, 0, "", {} });
				oldLine = NumberAfter(line, '-');
				newLine = NumberAfter(line, '+');
				inHunk = true;
				continue;
			}
			if (!inHunk || line.rfind("\\ ", 0) == 0)   // file headers, "\ No newline at end of file"
				continue;
			AppendLine(rows, line, oldLine, newLine);
			ExpandTabs(rows.back(), 4);
		}
		MarkChangedWords(rows);
		return rows;
	}

	std::vector<DiffFile> FilesFromUnified(std::string_view unified)
	{
		std::vector<DiffFile> files;
		std::string current;   // the diff text of the file being read, headers included
		std::string relPath;
		const auto flush = [&]
		{
			if (relPath.empty())
				return;
			DiffFile file;
			file.relPath = relPath;
			file.rows = RowsFromUnified(current);
			for (const DiffRow& row : file.rows)
			{
				file.added += row.kind == DiffRowKind::Added ? 1 : 0;
				file.removed += row.kind == DiffRowKind::Removed ? 1 : 0;
			}
			files.push_back(std::move(file));
		};
		std::string_view previous;
		while (!unified.empty())
		{
			const size_t end = unified.find('\n');
			const std::string_view line = unified.substr(0, end);
			unified = end == std::string_view::npos ? std::string_view() : unified.substr(end + 1);
			if (line.rfind("+++ ", 0) == 0 && previous.rfind("--- ", 0) == 0)
			{
				// The "--- " line went into the previous file; take it back out.
				if (!current.empty())
					current.resize(current.size() - previous.size() - 1);
				flush();
				std::string_view path = line.substr(4);
				if (path.rfind("b/", 0) == 0)
					path.remove_prefix(2);
				while (!path.empty() && (path.back() == '\r' || path.back() == ' '))
					path.remove_suffix(1);
				relPath = std::string(path);
				current.clear();
			}
			else if (!relPath.empty() || line.rfind("--- ", 0) == 0)
				current.append(line).append("\n");
			previous = line;
		}
		flush();
		return files;
	}
}
