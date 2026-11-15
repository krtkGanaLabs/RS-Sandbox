#include "RedSquirrelGolden.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cmath>

#include "RedSquirrelPng.h"
#include "../GUI/GUI_RedSquirrelPictureFile.h"

namespace redsquirrel
{
	namespace
	{
		bool Masked(const std::vector<GoldenMask>& masks, int x, int y)
		{
			for (const GoldenMask& mask : masks)
				if (x >= mask.x && y >= mask.y && x < mask.x + mask.width && y < mask.y + mask.height)
					return true;
			return false;
		}

		bool ReadPicture(const std::filesystem::path& file, GoldenPicture& picture)
		{
			std::vector<unsigned char> rgba;
			if (!ReadPictureFile(file, 1 << 20, rgba, picture.width, picture.height))
				return false;
			picture.rgb.resize(static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height) * 3u);
			for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(picture.width) * static_cast<std::size_t>(picture.height); ++pixel)
				for (std::size_t channel = 0; channel < 3; ++channel)
					picture.rgb[pixel * 3u + channel] = rgba[pixel * 4u + channel];
			return true;
		}

		std::string Percent(double value)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.2f", value);
			return text;
		}
	}

	bool ParseGoldenMasks(const std::string& text, std::vector<GoldenMask>& masks, std::string& error)
	{
		masks.clear();
		std::size_t start = 0;
		while (start <= text.size())
		{
			std::size_t end = text.find(';', start);
			if (end == std::string::npos)
				end = text.size();
			const std::string part = text.substr(start, end - start);
			start = end + 1;
			if (part.empty())
				continue;   // a trailing ; is fine
			GoldenMask mask;
			char extra = 0;
			if (std::sscanf(part.c_str(), "%d,%d,%d,%d%c", &mask.x, &mask.y, &mask.width, &mask.height, &extra) != 4 || mask.x < 0 || mask.y < 0 || mask.width <= 0 || mask.height <= 0)
			{
				error = "mask \"" + part + "\" is not x,y,w,h (whole numbers, size above 0)";
				masks.clear();
				return false;
			}
			masks.push_back(mask);
		}
		return true;
	}

	GoldenResult ComparePictures(const GoldenPicture& actual, const GoldenPicture& golden, const GoldenOptions& options, GoldenPicture* diff)
	{
		GoldenResult result;
		const int width = (std::max)(actual.width, golden.width);
		const int height = (std::max)(actual.height, golden.height);
		if (diff != nullptr)
		{
			diff->width = width;
			diff->height = height;
			diff->rgb.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u, 0);
		}
		for (int y = 0; y < height; ++y)
			for (int x = 0; x < width; ++x)
			{
				const bool inActual = (x < actual.width && y < actual.height);
				const bool inGolden = (x < golden.width && y < golden.height);
				unsigned char* out = diff != nullptr ? &diff->rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3u] : nullptr;
				const unsigned char* a = inActual ? &actual.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(actual.width) + static_cast<std::size_t>(x)) * 3u] : nullptr;
				const unsigned char* g = inGolden ? &golden.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(golden.width) + static_cast<std::size_t>(x)) * 3u] : nullptr;
				if (Masked(options.masks, x, y))
				{
					if (out != nullptr)
					{
						out[0] = 40; out[1] = 60; out[2] = 120;   // blue-grey: not compared
					}
					continue;
				}
				++result.compared;
				bool differs = (a == nullptr || g == nullptr);
				if (!differs)
					for (int channel = 0; channel < 3; ++channel)
						if (std::abs(static_cast<int>(a[channel]) - static_cast<int>(g[channel])) > options.channelThreshold)
							differs = true;
				if (differs)
					++result.differing;
				if (out != nullptr)
				{
					if (differs)
					{
						out[0] = 255; out[1] = 0; out[2] = 0;
					}
					else if (g != nullptr)
						for (int channel = 0; channel < 3; ++channel)
							out[channel] = static_cast<unsigned char>(g[channel] / 3 + 170);   // the golden, washed out
				}
			}
		result.percent = result.compared > 0 ? (100.0 * static_cast<double>(result.differing) / static_cast<double>(result.compared)) : 0.0;
		const bool sameSize = (actual.width == golden.width && actual.height == golden.height);
		if (result.percent > options.tolerancePercent)
		{
			result.status = GoldenResult::Status::Changed;
			result.detail = Percent(result.percent) + "% of the pixels differ (limit " + Percent(options.tolerancePercent) + "%)";
			if (!sameSize)
				result.detail += "; size " + std::to_string(actual.width) + "x" + std::to_string(actual.height) + " against golden " + std::to_string(golden.width) + "x" + std::to_string(golden.height);
		}
		else
			result.detail = Percent(result.percent) + "% differ (limit " + Percent(options.tolerancePercent) + "%)";
		return result;
	}

	GoldenResult CompareGoldenFiles(const std::filesystem::path& actualFile, const std::filesystem::path& goldenFile, const GoldenOptions& options)
	{
		GoldenResult result;
		GoldenPicture actual;
		if (!ReadPicture(actualFile, actual))
		{
			result.status = GoldenResult::Status::Error;
			result.detail = "the picture " + actualFile.filename().string() + " was not written or cannot be read";
			return result;
		}
		std::error_code ignored;
		const std::string stem = actualFile.stem().string();
		const std::filesystem::path folder = actualFile.parent_path();
		if (!std::filesystem::exists(goldenFile, ignored))
		{
			result.status = GoldenResult::Status::New;
			result.detail = "no golden picture yet (" + goldenFile.generic_string() + "); accept this one if it is right";
			return result;
		}
		GoldenPicture golden;
		if (!ReadPicture(goldenFile, golden))
		{
			result.status = GoldenResult::Status::Error;
			result.detail = "the golden picture " + goldenFile.generic_string() + " cannot be read";
			return result;
		}
		GoldenPicture diff;
		result = ComparePictures(actual, golden, options, &diff);
		if (result.status != GoldenResult::Status::Match)
		{
			std::filesystem::copy_file(goldenFile, folder / (stem + ".golden.png"), std::filesystem::copy_options::overwrite_existing, ignored);
			WritePng(folder / (stem + ".diff.png"), diff.width, diff.height, diff.rgb);
		}
		return result;
	}
}
