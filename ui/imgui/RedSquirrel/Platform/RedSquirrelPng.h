#pragma once

#include <filesystem>
#include <vector>

namespace redsquirrel
{
	// Writes 8-bit RGB pixels (top row first) as a PNG. Its own small deflate (fixed codes, short matches), so screen
	// captures stay a few hundred KB without a zlib dependency. False when the file cannot be written.
	bool WritePng(const std::filesystem::path& file, int width, int height, const std::vector<unsigned char>& rgb);
}
