#pragma once

#include <filesystem>
#include <vector>

namespace redsquirrel
{
	// Writes 8-bit RGB pixels (top row first) as a PNG. Its own small deflate (fixed codes, short matches), so screen
	// captures stay a few hundred KB without a zlib dependency. False when the file cannot be written.
	bool WritePng(const std::filesystem::path& file, int width, int height, const std::vector<unsigned char>& rgb);
	// A small copy for picture cards, at most `widest` pixels wide: "RST1", width and height as 32-bit numbers, RGB rows.
	bool WriteThumbnail(const std::filesystem::path& file, int width, int height, const std::vector<unsigned char>& rgb, int widest = 640);
}
