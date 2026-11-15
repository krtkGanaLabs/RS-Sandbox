#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// Golden screenshots: `expect screenshot` in a click script compares the frame with a picture the owner accepted.
	// Pixel by pixel; a pixel differs when any colour channel is off by more than the channel threshold; the picture fails
	// when more than `tolerancePercent` of the pixels (masked areas left out) differ.
	struct GoldenMask
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;
	};

	struct GoldenOptions
	{
		double tolerancePercent = 0.5;
		int channelThreshold = 16;
		std::vector<GoldenMask> masks;   // moving areas (clock, counters, timings), left out of the comparison
	};

	struct GoldenPicture
	{
		int width = 0;
		int height = 0;
		std::vector<unsigned char> rgb;   // top row first, 3 bytes a pixel
	};

	struct GoldenResult
	{
		enum class Status { Match, Changed, New, Error };
		Status status = Status::Match;
		double percent = 0.0;     // of the compared pixels
		long long differing = 0;
		long long compared = 0;
		std::string detail;
	};

	// "x,y,w,h;x,y,w,h" -> masks. False with the problem in `error` for anything else.
	bool ParseGoldenMasks(const std::string& text, std::vector<GoldenMask>& masks, std::string& error);
	// Compares two pictures. A different size counts every pixel outside the common part as different. The diff picture
	// (when asked for) is the larger of the two sizes: the golden dimmed, red where different, blue-grey where masked.
	GoldenResult ComparePictures(const GoldenPicture& actual, const GoldenPicture& golden, const GoldenOptions& options, GoldenPicture* diff = nullptr);
	// Reads both PNG files and compares them. The golden file missing is Status::New. When the picture is not a match,
	// <actualFile without .png>.golden.png and .diff.png are written next to the actual one (the golden only when there is one).
	GoldenResult CompareGoldenFiles(const std::filesystem::path& actualFile, const std::filesystem::path& goldenFile, const GoldenOptions& options);
}
