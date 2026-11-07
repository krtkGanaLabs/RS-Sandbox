#pragma once

#include <string>

#include "RedSquirrelParsedFile.h"

namespace redsquirrel
{
	// A parsed file as plain text, one fact per line, fields separated by tabs. Readable when
	// debugging and needs no library. Diagnostics are not kept; the file status carries them.
	std::string EncodeFacts(const ParsedFile& file);
	// Leaves relPath and language to the caller, who knows them from the file row. False on damage.
	bool DecodeFacts(const std::string& text, ParsedFile& file);
}
