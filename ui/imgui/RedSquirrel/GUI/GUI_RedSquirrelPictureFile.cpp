#include "GUI_RedSquirrelPictureFile.h"

#include <algorithm>
#include <fstream>
#include <iterator>

// stb_image (public domain), only the decoders documents need, reading from memory so paths stay std::filesystem.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif
#include "../../../../third_party/stb/stb_image.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace redsquirrel
{
	bool ReadPictureFile(const std::filesystem::path& file, int widest, std::vector<unsigned char>& rgba, int& width, int& height)
	{
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
			return false;
		const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		return (ReadPictureBytes(bytes.data(), bytes.size(), widest, rgba, width, height));
	}

	bool ReadPictureBytes(const unsigned char* bytes, std::size_t size, int widest, std::vector<unsigned char>& rgba, int& width, int& height)
	{
		if (bytes == nullptr || size == 0 || size > 64u * 1024u * 1024u)
			return false;
		int sourceWidth = 0;
		int sourceHeight = 0;
		int channels = 0;
		unsigned char* pixels = stbi_load_from_memory(bytes, static_cast<int>(size), &sourceWidth, &sourceHeight, &channels, 4);
		if (pixels == nullptr || sourceWidth <= 0 || sourceHeight <= 0)
		{
			stbi_image_free(pixels);
			return false;
		}
		// Shrunk by whole steps of averaged boxes: a document picture is shown at a card's width, never larger.
		int step = 1;
		while (sourceWidth / step > widest)
			++step;
		width = sourceWidth / step;
		height = (std::max)(1, sourceHeight / step);
		rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u, 0);
		for (int row = 0; row < height; ++row)
			for (int column = 0; column < width; ++column)
				for (int channel = 0; channel < 4; ++channel)
				{
					unsigned total = 0;
					unsigned count = 0;
					for (int down = 0; down < step && row * step + down < sourceHeight; ++down)
						for (int across = 0; across < step; ++across)
						{
							total += pixels[(static_cast<std::size_t>(row * step + down) * static_cast<std::size_t>(sourceWidth)
								+ static_cast<std::size_t>(column * step + across)) * 4u + static_cast<std::size_t>(channel)];
							++count;
						}
					rgba[(static_cast<std::size_t>(row) * static_cast<std::size_t>(width) + static_cast<std::size_t>(column)) * 4u
						+ static_cast<std::size_t>(channel)] = static_cast<unsigned char>(total / (std::max)(1u, count));
				}
		stbi_image_free(pixels);
		return true;
	}
}
