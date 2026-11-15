#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "RedSquirrelGolden.h"
#include "RedSquirrelPng.h"
#include "RedSquirrelUiScript.h"

using namespace redsquirrel;

namespace
{
	GoldenPicture Flat(int width, int height, unsigned char grey)
	{
		GoldenPicture picture;
		picture.width = width;
		picture.height = height;
		picture.rgb.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u, grey);
		return picture;
	}

	// Paints a rectangle of one colour.
	void Paint(GoldenPicture& picture, int left, int top, int width, int height, unsigned char value)
	{
		for (int y = top; y < top + height; ++y)
			for (int x = left; x < left + width; ++x)
				for (int channel = 0; channel < 3; ++channel)
					picture.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(picture.width) + static_cast<std::size_t>(x)) * 3u + static_cast<std::size_t>(channel)] = value;
	}

	std::filesystem::path FreshFolder(const char* name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}
}

TEST(RedSquirrelGolden, IdenticalPicturesMatch)
{
	const GoldenResult result = ComparePictures(Flat(100, 50, 80), Flat(100, 50, 80), GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::Match);
	EXPECT_EQ(result.differing, 0);
	EXPECT_EQ(result.compared, 5000);
}

TEST(RedSquirrelGolden, SmallNoiseUnderTheChannelThresholdIsIgnored)
{
	GoldenPicture noisy = Flat(100, 50, 80);
	Paint(noisy, 0, 0, 100, 50, 80 + 16);   // every pixel off by exactly the threshold: not different
	EXPECT_EQ(ComparePictures(noisy, Flat(100, 50, 80), GoldenOptions{}).status, GoldenResult::Status::Match);
}

TEST(RedSquirrelGolden, FewDifferingPixelsUnderTheToleranceStillMatch)
{
	GoldenPicture changed = Flat(100, 100, 80);
	Paint(changed, 0, 0, 7, 7, 255);   // 49 of 10000 pixels = 0.49%
	const GoldenResult result = ComparePictures(changed, Flat(100, 100, 80), GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::Match);
	EXPECT_EQ(result.differing, 49);
	GoldenOptions strict;
	strict.tolerancePercent = 0.1;
	EXPECT_EQ(ComparePictures(changed, Flat(100, 100, 80), strict).status, GoldenResult::Status::Changed);
}

TEST(RedSquirrelGolden, ARealChangeOverTheToleranceFailsAndShowsRedInTheDiff)
{
	GoldenPicture changed = Flat(100, 100, 80);
	Paint(changed, 10, 10, 20, 20, 255);   // 4%
	GoldenPicture diff;
	const GoldenResult result = ComparePictures(changed, Flat(100, 100, 80), GoldenOptions{}, &diff);
	EXPECT_EQ(result.status, GoldenResult::Status::Changed);
	EXPECT_NEAR(result.percent, 4.0, 0.001);
	ASSERT_EQ(diff.rgb.size(), 100u * 100u * 3u);
	const std::size_t inside = (15u * 100u + 15u) * 3u;
	EXPECT_EQ(diff.rgb[inside], 255);
	EXPECT_EQ(diff.rgb[inside + 1], 0);
	EXPECT_NE(diff.rgb[0 + 1], 0);   // a pixel that matches is the washed-out golden, not red
}

TEST(RedSquirrelGolden, AMaskLeavesAMovingAreaOut)
{
	GoldenPicture changed = Flat(100, 100, 80);
	Paint(changed, 10, 10, 20, 20, 255);
	GoldenOptions options;
	std::string error;
	ASSERT_TRUE(ParseGoldenMasks("5,5,30,30", options.masks, error)) << error;
	const GoldenResult result = ComparePictures(changed, Flat(100, 100, 80), options);
	EXPECT_EQ(result.status, GoldenResult::Status::Match);
	EXPECT_EQ(result.differing, 0);
	EXPECT_EQ(result.compared, 10000 - 900);
	// A change outside the mask still counts.
	Paint(changed, 60, 60, 20, 20, 0);
	EXPECT_EQ(ComparePictures(changed, Flat(100, 100, 80), options).status, GoldenResult::Status::Changed);
}

TEST(RedSquirrelGolden, ADifferentSizeIsAChange)
{
	const GoldenResult result = ComparePictures(Flat(100, 50, 80), Flat(100, 60, 80), GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::Changed);
	EXPECT_NE(result.detail.find("size 100x50 against golden 100x60"), std::string::npos) << result.detail;
}

TEST(RedSquirrelGolden, MasksParseOrNameTheProblem)
{
	std::vector<GoldenMask> masks;
	std::string error;
	ASSERT_TRUE(ParseGoldenMasks("1,2,3,4;10,20,30,40;", masks, error)) << error;
	ASSERT_EQ(masks.size(), 2u);
	EXPECT_EQ(masks[1].width, 30);
	EXPECT_FALSE(ParseGoldenMasks("1,2,3", masks, error));
	EXPECT_FALSE(ParseGoldenMasks("1,2,0,4", masks, error));
	EXPECT_FALSE(ParseGoldenMasks("1,2,3,4,5", masks, error));
	EXPECT_FALSE(error.empty());
}

TEST(RedSquirrelGolden, FilesMissingGoldenIsNewAndChangeWritesGoldenAndDiff)
{
	const std::filesystem::path folder = FreshFolder("rs_golden_files");
	const GoldenPicture shot = Flat(64, 48, 90);
	ASSERT_TRUE(WritePng(folder / "home.png", shot.width, shot.height, shot.rgb));
	const std::filesystem::path goldenFile = folder / "golden" / "home.png";

	GoldenResult result = CompareGoldenFiles(folder / "home.png", goldenFile, GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::New);   // nothing passes silently

	std::filesystem::create_directories(goldenFile.parent_path());
	ASSERT_TRUE(WritePng(goldenFile, shot.width, shot.height, shot.rgb));
	result = CompareGoldenFiles(folder / "home.png", goldenFile, GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::Match);
	EXPECT_FALSE(std::filesystem::exists(folder / "home.diff.png"));

	GoldenPicture other = shot;
	Paint(other, 0, 0, 32, 48, 250);   // half the picture
	ASSERT_TRUE(WritePng(folder / "home.png", other.width, other.height, other.rgb));
	result = CompareGoldenFiles(folder / "home.png", goldenFile, GoldenOptions{});
	EXPECT_EQ(result.status, GoldenResult::Status::Changed);
	EXPECT_NEAR(result.percent, 50.0, 0.001);
	EXPECT_TRUE(std::filesystem::exists(folder / "home.golden.png"));
	EXPECT_TRUE(std::filesystem::exists(folder / "home.diff.png"));

	EXPECT_EQ(CompareGoldenFiles(folder / "nothing.png", goldenFile, GoldenOptions{}).status, GoldenResult::Status::Error);
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelGolden, ExpectScreenshotParsesItsOptions)
{
	RedSquirrelUiScript::Step step;
	std::string error;
	ASSERT_TRUE(RedSquirrelUiScript::ParseLine("expect screenshot \"01-home\" tolerance=1.5 mask=0,0,100,20;5,5,10,10", 1, step, error)) << error;
	EXPECT_EQ(step.verb, "expect screenshot");
	EXPECT_EQ(step.argument, "01-home");
	EXPECT_NEAR(step.tolerance, 1.5, 1e-9);
	EXPECT_EQ(step.masks, "0,0,100,20;5,5,10,10");
	ASSERT_TRUE(RedSquirrelUiScript::ParseLine("expect screenshot \"plain\"", 2, step, error)) << error;
	EXPECT_LT(step.tolerance, 0.0);
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("expect screenshot \"x\" tolerance=abc", 3, step, error));
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("expect screenshot \"x\" mask=1,2", 4, step, error));
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("expect screenshot \"x\" color=red", 5, step, error));
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("expect no screenshot \"x\"", 6, step, error));
}

#include <fstream>

#include "imgui.h"

// The step goes through AfterFrame like every other step: it must ask for its picture, not wait as an `expect` for text.
TEST(RedSquirrelGolden, ExpectScreenshotStepAsksForItsPictureThroughAfterFrame)
{
	const std::filesystem::path folder = FreshFolder("rs_golden_step");
	{
		std::ofstream(folder / "demo.rsui") << "expect screenshot \"demo-shot\" tolerance=1 mask=0,0,10,10\n";
	}
	ImGuiContext* context = ImGui::CreateContext();
	RedSquirrelUiScript script;
	std::string error;
	ASSERT_TRUE(script.Load(folder / "demo.rsui", error)) << error;
	script.SetShotsFolder(folder / "shots");
	const auto shot = script.AfterFrame(1.0);
	ASSERT_TRUE(shot.has_value());
	EXPECT_EQ(shot->filename().string(), "demo-shot.png");
	EXPECT_TRUE(script.Done());
	ASSERT_EQ(script.Outcomes().size(), 1u);
	EXPECT_TRUE(script.Outcomes()[0].passed);
	// No golden next to the script: the comparison, at the end of the run, reports it as new and fails the step.
	std::filesystem::create_directories(folder / "shots");
	const GoldenPicture picture = Flat(16, 16, 50);
	ASSERT_TRUE(WritePng(*shot, picture.width, picture.height, picture.rgb));
	script.CompareScreenshots();
	ASSERT_EQ(script.ScreenshotChanges().size(), 1u);
	EXPECT_EQ(script.ScreenshotChanges()[0].status, "new");
	EXPECT_FALSE(script.Outcomes()[0].passed);
	ImGui::DestroyContext(context);
	std::filesystem::remove_all(folder);
}
