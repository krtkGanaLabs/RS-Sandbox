#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelUiScript.h"

using namespace redsquirrel;

#ifndef REDSQUIRREL_UI_SCRIPTS_DIR
#error "REDSQUIRREL_UI_SCRIPTS_DIR must name the tests/ui folder"
#endif

namespace
{
	// Every script of tests/ui, by file name.
	std::vector<std::filesystem::path> RedSquirrelUiScriptFiles()
	{
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(REDSQUIRREL_UI_SCRIPTS_DIR))
			if (entry.is_regular_file() && entry.path().extension() == ".rsui")
				files.push_back(entry.path());
		std::sort(files.begin(), files.end());
		return files;
	}
}

// A script with a line the player cannot parse only fails when somebody runs it; this finds it with the unit tests.
TEST(RedSquirrelUiScripts, EveryScriptOfTestsUiLoads)
{
	const std::vector<std::filesystem::path> files = RedSquirrelUiScriptFiles();
	ASSERT_FALSE(files.empty()) << "no .rsui scripts in " << REDSQUIRREL_UI_SCRIPTS_DIR;
	std::vector<std::string> failures;
	for (const std::filesystem::path& file : files)
	{
		RedSquirrelUiScript script;
		std::string error;
		if (!script.Load(file, error))
			failures.push_back(error);   // "<file>:<line>: <problem>"
	}
	for (const std::string& failure : failures)
		ADD_FAILURE() << failure;
}

TEST(RedSquirrelUiScripts, AllowFreezeParsesAndRejectsOtherWords)
{
	RedSquirrelUiScript::Step step;
	std::string error;
	ASSERT_TRUE(RedSquirrelUiScript::ParseLine("allow freeze", 1, step, error)) << error;
	EXPECT_EQ(step.verb, "allow freeze");
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("allow", 2, step, error));
	error.clear();
	EXPECT_FALSE(RedSquirrelUiScript::ParseLine("allow crash", 3, step, error));
	EXPECT_FALSE(error.empty());
}

// The freeze watch: a long frame with a wait scope, or any frame over 1 s, fails the script; the first 10 s do not count.
TEST(RedSquirrelUiScripts, FreezeWatchRecordsLongFramesAfterTheGracePeriod)
{
	RedSquirrelUiScript script;
	script.NoteFrame(100.0, 5.0, "", 0.0, "frame");                 // the first frame sets the start
	script.NoteFrame(103.0, 3000.0, "SELECT", 2900.0, "Home");      // inside the first 10 s: excused
	EXPECT_TRUE(script.Freezes().empty());
	script.NoteFrame(120.0, 300.0, "", 0.0, "Home");                // slow but no wait and under 1 s: no freeze
	script.NoteFrame(121.0, 200.0, "SELECT", 150.0, "Home");        // a wait but under 250 ms: no freeze
	EXPECT_TRUE(script.Freezes().empty());
	script.NoteFrame(122.0, 300.0, "SELECT", 250.0, "Code");        // a wait in a frame over 250 ms
	script.NoteFrame(123.0, 1200.0, "", 0.0, "PR");                 // any frame over 1 s
	ASSERT_EQ(script.Freezes().size(), 2u);
	EXPECT_EQ(script.Freezes()[0].waitName, "SELECT");
	EXPECT_NEAR(script.Freezes()[0].at, 22.0, 0.001);
	EXPECT_EQ(script.Freezes()[1].place, "PR");
	script.NoteCapture();
	script.NoteFrame(124.0, 1400.0, "", 0.0, "present");            // the frame of the script's own screenshot: excused, once
	EXPECT_EQ(script.Freezes().size(), 2u);
	script.NoteFrame(125.0, 1400.0, "", 0.0, "present");            // the next present stall counts
	EXPECT_EQ(script.Freezes().size(), 3u);
	EXPECT_EQ(script.Failed(), 1);   // the freezes make the script fail even with all steps passing
}

namespace
{
	RedSquirrelUiScript::CoverWindow CoverBox(unsigned id, float minX, float minY, float maxX, float maxY)
	{
		RedSquirrelUiScript::CoverWindow window;
		window.id = id;
		window.minX = minX;
		window.minY = minY;
		window.maxX = maxX;
		window.maxY = maxY;
		return (window);
	}
}

// The Home overlay is drawn over the review panels: an item of the panel below it is not there for a person.
TEST(RedSquirrelUiScriptCover, WindowAboveCoversItemBelow)
{
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), CoverBox(2, 0, 0, 800, 600) };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 100.0f, 100.0f), 1);
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 2, 100.0f, 100.0f), -1);
}

TEST(RedSquirrelUiScriptCover, OnlyTheCoveredPartIsCovered)
{
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), CoverBox(2, 400, 0, 800, 600) };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 100.0f, 100.0f), -1);
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 500.0f, 100.0f), 1);
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 800.0f, 100.0f), -1);   // the far edge is outside
}

TEST(RedSquirrelUiScriptCover, TooltipsAndNoInputWindowsNeverCover)
{
	RedSquirrelUiScript::CoverWindow tooltip = CoverBox(2, 0, 0, 800, 600);
	tooltip.tooltip = true;
	RedSquirrelUiScript::CoverWindow passThrough = CoverBox(3, 0, 0, 800, 600);
	passThrough.noInputs = true;
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), tooltip, passThrough };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 10.0f, 10.0f), -1);
}

TEST(RedSquirrelUiScriptCover, ModalCoversEverythingBelowItWhereverItIs)
{
	RedSquirrelUiScript::CoverWindow modal = CoverBox(2, 300, 200, 500, 400);
	modal.modal = true;
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), modal };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 1, 10.0f, 10.0f), 1);
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 2, 350.0f, 250.0f), -1);   // the modal's own items stay reachable
}

TEST(RedSquirrelUiScriptCover, UnknownWindowIsNotCovered)
{
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600) };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 9, 10.0f, 10.0f), -1);
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow({}, 1, 10.0f, 10.0f), -1);
}

TEST(RedSquirrelUiScriptCover, TextIsHiddenOnlyUnderAnOpaqueWindowThatContainsIt)
{
	RedSquirrelUiScript::CoverWindow clear = CoverBox(3, 0, 0, 800, 600);
	clear.opaque = false;
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 100, 100, 300, 300), CoverBox(2, 0, 0, 800, 600), clear };
	EXPECT_TRUE(RedSquirrelUiScript::WindowHidden(stack, 0));
	EXPECT_FALSE(RedSquirrelUiScript::WindowHidden(stack, 1));   // only a window without background is above it
	const std::vector<RedSquirrelUiScript::CoverWindow> partly = { CoverBox(1, 0, 0, 800, 600), CoverBox(2, 400, 0, 800, 600) };
	EXPECT_FALSE(RedSquirrelUiScript::WindowHidden(partly, 0));
}

// A tooltip is on top and seen by a person, even when ImGui's list (not yet sorted this frame) puts a big window after it.
TEST(RedSquirrelUiScriptCover, TooltipTextIsVisibleEvenWithAWindowListedAfterIt)
{
	RedSquirrelUiScript::CoverWindow tooltip = CoverBox(2, 100, 100, 300, 140);
	tooltip.tooltip = true;
	tooltip.noInputs = true;
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), tooltip, CoverBox(3, 0, 0, 800, 600) };
	EXPECT_FALSE(RedSquirrelUiScript::WindowHidden(stack, 1));
	EXPECT_TRUE(RedSquirrelUiScript::WindowHidden(stack, 0));
}

// A popup or menu is above the ordinary windows: its items are reachable and the window under it does not cover them.
TEST(RedSquirrelUiScriptCover, PopupItemsAreNotCoveredByAWindowListedAfterIt)
{
	RedSquirrelUiScript::CoverWindow popup = CoverBox(2, 100, 100, 300, 300);
	popup.popup = true;
	const std::vector<RedSquirrelUiScript::CoverWindow> stack = { CoverBox(1, 0, 0, 800, 600), popup, CoverBox(3, 0, 0, 800, 600) };
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 2, 150.0f, 150.0f), -1);
	EXPECT_FALSE(RedSquirrelUiScript::WindowHidden(stack, 1));
	EXPECT_EQ(RedSquirrelUiScript::CoveringWindow(stack, 3, 150.0f, 150.0f), 1);   // and it covers what is under it
}

// A target below the fold of a scrolling window is not in the visible part; a person scrolls to it.
TEST(RedSquirrelUiScriptScroll, RangeVisibleNeedsAPixelInTheView)
{
	EXPECT_TRUE(RedSquirrelUiScript::RangeVisible(100.0f, 120.0f, 0.0f, 400.0f));
	EXPECT_TRUE(RedSquirrelUiScript::RangeVisible(390.0f, 420.0f, 0.0f, 400.0f));   // half in
	EXPECT_FALSE(RedSquirrelUiScript::RangeVisible(400.0f, 420.0f, 0.0f, 400.0f));  // just below
	EXPECT_FALSE(RedSquirrelUiScript::RangeVisible(-30.0f, 0.0f, 0.0f, 400.0f));    // just above
}

TEST(RedSquirrelUiScriptScroll, ScrollToRevealKeepsWhatIsInViewAndCentresWhatIsBelow)
{
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(50.0f, 500.0f, 0.0f, 400.0f, 100.0f, 120.0f), 50.0f);
	// 600..620 on a 0..400 view: its middle (610) goes to the middle of the view (200).
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(0.0f, 1000.0f, 0.0f, 400.0f, 600.0f, 620.0f), 410.0f);
	// above the view: scrolls back up
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(500.0f, 1000.0f, 0.0f, 400.0f, -200.0f, -180.0f), 110.0f);
}

TEST(RedSquirrelUiScriptScroll, ScrollToRevealGoesUpToATargetJustAboveTheView)
{
	// a header line at -30..-10 on a 0..400 view, scrolled 800 down: centred, so 800 - 30 - 10 + ... (middle -20 to middle 200) = 580
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(800.0f, 2000.0f, 0.0f, 400.0f, -30.0f, -10.0f), 580.0f);
	// half in view at the top: still not fully in, so it moves up as well
	EXPECT_LT(RedSquirrelUiScript::ScrollToReveal(800.0f, 2000.0f, 0.0f, 400.0f, -10.0f, 10.0f), 800.0f);
	// a tall range whose end is in view and whose start is above: up, never a page down
	EXPECT_LT(RedSquirrelUiScript::ScrollToReveal(800.0f, 2000.0f, 0.0f, 400.0f, -600.0f, 100.0f), 800.0f);
}

TEST(RedSquirrelUiScriptScroll, ScrollToRevealClampsToTheScrollableRange)
{
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(0.0f, 100.0f, 0.0f, 400.0f, 900.0f, 920.0f), 100.0f);
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(20.0f, 100.0f, 0.0f, 400.0f, -900.0f, -880.0f), 0.0f);
}

TEST(RedSquirrelUiScriptScroll, ATallRangeComesInFromItsTopAndIsThenReadOnByPages)
{
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(0.0f, 2000.0f, 0.0f, 400.0f, 700.0f, 1500.0f), 700.0f);
	EXPECT_FLOAT_EQ(RedSquirrelUiScript::ScrollToReveal(700.0f, 2000.0f, 0.0f, 400.0f, 0.0f, 800.0f), 1020.0f);   // top in view: a page (80 %) further
}
