#pragma once

#include <string>

namespace redsquirrel
{
	// A Word file's text as Markdown, for the document index: headings (from the style names in
	// styles.xml, so a German "Überschrift 1" is a heading too), paragraphs, list items, tables, bold and
	// line breaks. Pictures become "[picture]". Empty paragraphs are dropped. A reason in error when the
	// bytes are not a .docx.
	std::string DocxToMarkdown(const std::string& bytes, std::string& error);
}
