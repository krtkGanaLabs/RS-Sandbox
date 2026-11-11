#pragma once

#include <cstddef>
#include <filesystem>
#include <vector>

namespace redsquirrel
{
	// Reads a PNG, JPEG, BMP or GIF picture into RGBA rows, shrunk to at most `widest` pixels across.
	// False when the file is missing or not a picture it can read.
	bool ReadPictureFile(const std::filesystem::path& file, int widest, std::vector<unsigned char>& rgba, int& width, int& height);
	// The same from bytes in memory (a compiled-in picture).
	bool ReadPictureBytes(const unsigned char* bytes, std::size_t size, int widest, std::vector<unsigned char>& rgba, int& width, int& height);
}
