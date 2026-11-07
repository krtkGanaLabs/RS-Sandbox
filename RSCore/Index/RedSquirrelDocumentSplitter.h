#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelDocumentStore.h"
#include "RedSquirrelFileRules.h"

namespace redsquirrel
{
	// A document's unit is a heading and the lines under it: searchable by name, sliceable by
	// line range, citable. Markdown (#, underlined) and reStructuredText headings; fenced code is
	// skipped, so "# build" in a shell block is not a heading. Build files stay one section.
	std::vector<DocumentSection> SplitDocument(std::string_view text, const std::string& relPath, Language language);
}
