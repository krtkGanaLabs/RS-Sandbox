#pragma once

#include <filesystem>
#include <vector>

namespace redsquirrel::testbench
{
	// 8-bit RGB pixels (top row first) as PNG bytes; its own small deflate, so screen captures stay a few hundred KB.
	std::vector<unsigned char> EncodePng(int width, int height, const std::vector<unsigned char>& rgb);
	bool WriteBytes(const std::filesystem::path& file, const std::vector<unsigned char>& bytes);
}
