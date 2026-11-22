#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "RedSquirrelUiScript.h"

using namespace redsquirrel;

// Headless Dear ImGui (no renderer): the real script runner plays `expect text` / `click` steps against a scrolling page window
// and must scroll to a target below, above, or inside a bordered child window, the way a person does.
// Needs ImGui built with IMGUI_ENABLE_TEST_ENGINE (the runner's item hooks), so this is its own test program.
namespace
{
	enum class Block { Lines, Card, ButtonCard, Rows, AgentCards, NarrowCell, Hides, JournalTable, PartialRow, ExactRow };

	struct Page
	{
		std::vector<std::pair<Block, int>> blocks;   // what the page holds, top to bottom (Lines/Rows: how many)
		bool inView = false;   // the page is a scrolling child ("view") of a window that does not scroll itself, like the job view of a place
	};

	struct Result
	{
		bool ran = false;
		std::vector<RedSquirrelUiScript::Outcome> outcomes;
		std::vector<RedSquirrelUiScript::ImGuiError> errors;
		float scrollEnd = 0.0f;
		float scrollMost = 0.0f;   // the furthest the page was scrolled at any frame
	};

	// What else is drawn after the page window, for the front-window tests.
	enum class Extra { None, Popup, SecondWindow, RailFirst, Ghost, Places };
	int frameNumber = 0;   // frames played in this run (Ghost / Places switch after a few)
	constexpr int switchFrame = 20;
	Extra extra = Extra::None;
	int saveHit = 0;      // 1: the button of the page, 2: the one of the other window / popup

	int openedRow = -1;   // which journal row's "Open step" button was pressed last
	int branchHit = 0;    // which branch row was pressed last: 1 the partial one (origin/...), 2 the one named exactly
	int hideHit = -1;     // which same-label "Hide" button was pressed last (numbered over the whole page, top to bottom)
	int pageNumber = 0;   // each run draws its own window, so no scroll position is left over from an earlier test

	// The runner's hooks are put in once per process (Install), so all runs share one context.
	ImGuiContext* SharedContext()
	{
		static ImGuiContext* context = nullptr;
		if (context == nullptr)
		{
			IMGUI_CHECKVERSION();
			context = ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.DisplaySize = ImVec2(1600, 1000);
			io.DeltaTime = 1.0f / 60.0f;
			unsigned char* pixels = nullptr;
			int width = 0, height = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
			RedSquirrelUiScript::Install();
		}
		return context;
	}

	void DrawPage(const Page& page, bool* clicked)
	{
		if (extra == Extra::Places)
		{
			// Two full-size windows of one place each; only one is begun per frame, the other is switched to after a few frames.
			const bool second = frameNumber >= switchFrame;
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(1600, 1000));
			ImGui::Begin(second ? "Place B" : "Place A", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
			if (ImGui::Button(second ? "Beta" : "Alpha"))
				saveHit = second ? 2 : 1;
			ImGui::End();
			return;
		}
		if (extra == Extra::Ghost && frameNumber < switchFrame)
		{
			// A full-size window drawn in the first frames only, begun after the page so it would be in front.
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(1600, 1000));
			ImGui::Begin("Ghost", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
			ImGui::End();
		}
		if (extra == Extra::RailFirst)
		{
			// A rail drawn before the page, put in front of it in the z order (focused), with its own "Home" at the top left.
			ImGui::SetNextWindowPos(ImVec2(0, 0));
			ImGui::SetNextWindowSize(ImVec2(200, 300));
			if (frameNumber < 1)
				ImGui::SetNextWindowFocus();
			ImGui::Begin("Rail", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
			if (ImGui::Button("Home"))
				saveHit = 2;
			ImGui::End();
		}
		ImGui::SetNextWindowPos(ImVec2(0, 0));
		ImGui::SetNextWindowSize(ImVec2(1600, 1000));
		char title[32];
		std::snprintf(title, sizeof(title), "Job %d", pageNumber);
		ImGui::Begin(title, nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
		if (page.inView)
			ImGui::BeginChild("##view", ImVec2(0, 0), ImGuiChildFlags_None);
		ImGui::Button("Refresh");   // an ID'd item before the text, so the text is cut into segments
		int cards = 0;
		int hides = 0;
		for (const auto& [block, count] : page.blocks)
		{
			if (block == Block::Lines)
				for (int line = 0; line < count; ++line)
					ImGui::Text("Intro line %d", line);
			else if (block == Block::Rows)
			{
				if (ImGui::BeginTable("##journal", 2, ImGuiTableFlags_Borders))
				{
					for (int row = 0; row < count; ++row)
					{
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::Text("Journal row %d", row);
						ImGui::TableNextColumn();
						ImGui::Text("done");
					}
					ImGui::EndTable();
				}
			}
			else if (block == Block::JournalTable)
			{
				// Like the job journal: many columns (fixed and stretching), resizable, row backgrounds, a header row, and a button in the last cell.
				if (ImGui::BeginTable("##jobJournal", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp))
				{
					ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 32.0f);
					ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, 76.0f);
					ImGui::TableSetupColumn("Step");
					ImGui::TableSetupColumn("Tool");
					ImGui::TableSetupColumn("Outcome", ImGuiTableColumnFlags_WidthFixed, 76.0f);
					ImGui::TableSetupColumn("Result");
					ImGui::TableHeadersRow();
					for (int row = 0; row < count; ++row)
					{
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::Text("%d", row);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted("12:00:00");
						ImGui::TableNextColumn();
						ImGui::TextUnformatted("read the diff");
						ImGui::TableNextColumn();
						ImGui::Text("git.diff.%d", row);
						ImGui::TableNextColumn();
						ImGui::TextUnformatted("allowed");
						ImGui::TableNextColumn();
						char openLabel[32];
						std::snprintf(openLabel, sizeof(openLabel), "Open step %d", row);
						if (ImGui::SmallButton(openLabel))
							openedRow = row;
					}
					ImGui::EndTable();
				}
			}
			else if (block == Block::PartialRow || block == Block::ExactRow)
			{
				// The Git branches page: a remote row "origin/bugfix/1174-empty" and the local row "bugfix/1174-empty".
				const bool exact = (block == Block::ExactRow);
				if (ImGui::Button(exact ? "bugfix/1174-empty" : "origin/bugfix/1174-empty"))
					branchHit = exact ? 2 : 1;
			}
			else if (block == Block::Hides)
			{
				// Finding rows of a checks page: each has the same "Hide" button.
				for (int row = 0; row < count; ++row)
				{
					ImGui::Text("Finding %d", hides);
					ImGui::SameLine();
					ImGui::PushID(hides);
					if (ImGui::Button("Hide"))
						hideHit = hides;
					ImGui::PopID();
					++hides;
				}
			}
			else if (block == Block::NarrowCell)
			{
				// Text in a column too narrow to show it: ImGui draws none of it, but a probe frame (everything unclipped) logs it.
				if (ImGui::BeginTable("##narrow", 2, ImGuiTableFlags_Borders))
				{
					ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, 6.0f);
					ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
					for (int row = 0; row < count; ++row)
					{
						ImGui::TableNextRow();
						ImGui::TableNextColumn();
						ImGui::Text("Commit 1 in a cell with no room");
						ImGui::TableNextColumn();
						ImGui::Text("tail %d", row);
					}
					ImGui::EndTable();
				}
			}
			else if (block == Block::AgentCards)
			{
				// Like the agent job's commit cards: bordered children that size themselves to their content, side by side, each with
				// its own ID'd buttons, wrapped text and a "Commit N", SameLine, short hash header.
				ImGui::Spacing();
				const float room = ImGui::GetContentRegionAvail().x;
				const float gap = ImGui::GetStyle().ItemSpacing.x;
				const float cardWidth = (room - gap * 2.0f) / 3.0f;
				for (int card = 0; card < count; ++card)
				{
					if (card % 3 != 0)
						ImGui::SameLine();
					ImGui::PushID(card);
					if (ImGui::BeginChild("##agentCard", ImVec2(cardWidth, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY))
					{
						ImGui::AlignTextToFramePadding();
						ImGui::Text("Commit %d", card + 1);
						ImGui::SameLine();
						ImGui::TextDisabled("8f9b77d");
						ImGui::TextWrapped("feat(stub): change %d", card + 1);
						ImGui::Text("Why");
						ImGui::TextWrapped("The stub needs the change so the next step has something to build on.");
						ImGui::Text("Tests run");
						ImGui::SameLine();
						ImGui::TextWrapped("StubTests: 1 passed");
						if (ImGui::SmallButton("Diff"))
							*clicked = true;
						char label[32];
						std::snprintf(label, sizeof(label), "Accept %d", card + 1);
						ImGui::Button(label);
					}
					ImGui::EndChild();
					ImGui::PopID();
				}
			}
			else
			{
				++cards;
				char id[32];
				std::snprintf(id, sizeof(id), "##card%d", cards);
				ImGui::BeginChild(id, ImVec2(0, 90), ImGuiChildFlags_Borders);
				ImGui::Text("Commit %d", cards);
				ImGui::SameLine();
				ImGui::Text("8f9b77d");
				if (block == Block::ButtonCard && ImGui::Button("Merge it"))
					*clicked = true;
				ImGui::EndChild();
			}
		}
		if (page.inView)
			ImGui::EndChild();
		if (extra == Extra::Popup)
		{
			ImGui::SetCursorPos(ImVec2(400, 30));   // higher than the popup's, so reading order alone would say the page
			if (ImGui::Button("Save"))
				saveHit = 1;
			ImGui::OpenPopup("##menu");
			ImGui::SetNextWindowPos(ImVec2(800, 500));
			if (ImGui::BeginPopup("##menu"))
			{
				if (ImGui::Button("Save"))
					saveHit = 2;
				ImGui::EndPopup();
			}
		}
		else if (extra == Extra::RailFirst)
		{
			ImGui::SetCursorPos(ImVec2(400, 30));   // the sub-tab "Home" of the page, right of the rail, lower than the rail's button
			if (ImGui::Button("Home"))
				saveHit = 1;
		}
		else if (extra == Extra::SecondWindow)
		{
			// The page's own "Save" sits high on the page; the other window's lower and further right, so reading order alone says the page.
			ImGui::SetCursorPos(ImVec2(400, 30));
			if (ImGui::Button("Save"))
				saveHit = 1;
		}
		ImGui::End();
		if (extra == Extra::SecondWindow)
		{
			ImGui::SetNextWindowPos(ImVec2(1000, 500));
			ImGui::SetNextWindowSize(ImVec2(300, 200));
			ImGui::Begin("Other panel", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
			if (ImGui::Button("Save"))
				saveHit = 2;
			ImGui::End();
		}
	}

	Result Play(const Page& page, const std::string& scriptText, bool* clicked, int maxFrames = 3000)
	{
		Result result;
		ImGui::SetCurrentContext(SharedContext());
		ImGuiIO& io = ImGui::GetIO();
		++pageNumber;
		const std::filesystem::path file = std::filesystem::temp_directory_path() / "redsquirrel_seek_test.rsui";
		{
			std::ofstream out(file);
			out << scriptText;
		}
		RedSquirrelUiScript script;
		std::string error;
		if (!script.Load(file, error))
		{
			ADD_FAILURE() << error;
			return result;
		}
		double now = 100.0;
		frameNumber = 0;
		for (int frame = 0; frame < maxFrames && !script.Done(); ++frame)
		{
			now += 1.0 / 60.0;
			io.DeltaTime = 1.0f / 60.0f;
			ImGui::NewFrame();
			DrawPage(page, clicked);
			++frameNumber;
			script.AfterFrame(now);
			if (ImGuiWindow* window = ImGui::FindWindowByName(("Job " + std::to_string(pageNumber)).c_str()))
			{
				float scrolled = window->Scroll.y;
				if (page.inView && !window->DC.ChildWindows.empty())
					scrolled = window->DC.ChildWindows.back()->Scroll.y;
				result.scrollMost = (std::max)(result.scrollMost, scrolled);
			}
			ImGui::Render();
		}
		result.ran = script.Done();
		result.outcomes = script.Outcomes();
		result.errors = script.ImGuiErrors();
		if (ImGuiWindow* window = ImGui::FindWindowByName(("Job " + std::to_string(pageNumber)).c_str()))
		{
			result.scrollEnd = window->Scroll.y;
			if (page.inView && !window->DC.ChildWindows.empty())
				result.scrollEnd = window->DC.ChildWindows.back()->Scroll.y;
		}
		std::error_code ignored;
		std::filesystem::remove(file, ignored);
		return result;
	}

	std::string Describe(const Result& result)
	{
		std::string text = result.ran ? "" : "script did not finish; ";
		for (const auto& outcome : result.outcomes)
			text += (outcome.passed ? "ok   " : "FAIL ") + outcome.source + " " + outcome.detail + "\n";
		return text;
	}

	void ExpectAllPassed(const Result& result, std::size_t steps)
	{
		EXPECT_TRUE(result.ran) << Describe(result);
		EXPECT_EQ(result.outcomes.size(), steps + 1)   /* the timeout step */ << Describe(result);
		for (const auto& outcome : result.outcomes)
			EXPECT_TRUE(outcome.passed) << Describe(result);
		EXPECT_TRUE(result.errors.empty());
	}
}

TEST(UiScriptSeek, TextBelowTheViewScrollsDown)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 10 }, { Block::Card, 1 }, { Block::Rows, 120 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"Journal row 119\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_GT(result.scrollMost, 100.0f);   // it scrolled down to read the line
		EXPECT_FLOAT_EQ(result.scrollEnd, 0.0f);   // and an expect puts the page back where it was
	}
}

TEST(UiScriptSeek, ClickScrollsToTheTargetAndLeavesThePageThere)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 100 }, { Block::Hides, 1 } } };
		page.inView = inView;
		bool clicked = false;
		hideHit = -1;
		const Result result = Play(page, "timeout 20\nclick \"Hide\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(hideHit, 0) << Describe(result);   // it is in view only after scrolling
		EXPECT_GT(result.scrollEnd, 50.0f);
	}
}

TEST(UiScriptSeek, TextAboveTheViewScrollsUp)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 4 }, { Block::Rows, 160 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"Journal row 159\"\nexpect text \"Intro line 0\"\n", &clicked);
		ExpectAllPassed(result, 2);
	}
}

TEST(UiScriptSeek, TextInChildWindowAboveTheViewScrollsUp)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 40 }, { Block::Card, 1 }, { Block::Lines, 10 }, { Block::Rows, 150 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"Journal row 149\"\nexpect text \"Commit 1\"\nexpect text \"8f9b77d\"\n", &clicked);
		ExpectAllPassed(result, 3);
	}
}

TEST(UiScriptSeek, TextInChildWindowBelowTheViewScrollsDown)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 60 }, { Block::Card, 1 }, { Block::Rows, 20 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"Commit 1\"\n", &clicked);
		ExpectAllPassed(result, 1);
	}
}

TEST(UiScriptSeek, ButtonInChildWindowBelowTheViewIsClicked)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 70 }, { Block::ButtonCard, 1 }, { Block::Rows, 20 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nclick \"Merge it\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_TRUE(clicked);
	}
}

TEST(UiScriptSeek, ButtonInChildWindowAboveTheViewIsClicked)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 4 }, { Block::ButtonCard, 1 }, { Block::Lines, 30 }, { Block::Rows, 150 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"Journal row 149\"\nclick \"Merge it\"\n", &clicked);
		ExpectAllPassed(result, 2);
		EXPECT_TRUE(clicked);
	}
}

TEST(UiScriptSeek, AgentStyleCommitCardAboveTheViewIsFoundAgain)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 6 }, { Block::AgentCards, 3 }, { Block::Rows, 160 } } };
		page.inView = inView;
		bool clicked = false;
		// Down to the last journal row (steps that read no text in between), then back up to a card header and its button.
		const Result result = Play(page,
			"timeout 20\nexpect text \"Journal row 159\"\nexpect item \"Refresh\"\nexpect text \"Commit 1\"\nexpect text \"Commit 3\"\nexpect item \"Accept 2\"\n"
			"expect text \"Journal row 159\"\nclick \"Accept 1\"\nexpect text \"Commit 1\"\n", &clicked);
		ExpectAllPassed(result, 8);
	}
}

TEST(UiScriptSeek, TextClippedAwayInViewDoesNotHideTheRealOneAbove)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		// At the bottom of the page a cell that cannot show its "Commit 1"; the card with the real one is far above.
		Page page{ { { Block::Lines, 6 }, { Block::AgentCards, 3 }, { Block::Rows, 160 }, { Block::NarrowCell, 3 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"tail 2\"\nexpect text \"Commit 1\"\n", &clicked);
		ExpectAllPassed(result, 2);
	}
}

TEST(UiScriptSeek, SameLabelButtonsPickTheOneDrawnLast)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 2 }, { Block::Hides, 6 }, { Block::Lines, 4 } } };
		page.inView = inView;
		bool clicked = false;
		hideHit = -1;
		const Result result = Play(page, "timeout 20\nclick \"Hide\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(hideHit, 5) << Describe(result);   // as it always was: the frozen scripts mean the last one on the page
		EXPECT_NE(result.outcomes.back().detail.find("aimed at \"Hide\""), std::string::npos) << Describe(result);
	}
}

TEST(UiScriptSeek, SameLabelButtonBelowTheViewDoesNotWinOverAVisibleOne)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 3 }, { Block::Hides, 2 }, { Block::Lines, 90 }, { Block::Hides, 3 } } };
		page.inView = inView;
		bool clicked = false;
		hideHit = -1;
		const Result result = Play(page, "timeout 20\nclick \"Hide\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(hideHit, 1) << Describe(result);   // the last one in view; the three below the view are not looked at
		EXPECT_FLOAT_EQ(result.scrollEnd, 0.0f);
	}
}

TEST(UiScriptSeek, ANamedExactRowWinsOverAPartialOneBothInView)
{
	for (const bool exactFirst : { false, true })
	{
		SCOPED_TRACE(exactFirst ? "exact row drawn first" : "partial row drawn first");
		Page page{ { { Block::Lines, 3 }, { exactFirst ? Block::ExactRow : Block::PartialRow, 1 }, { exactFirst ? Block::PartialRow : Block::ExactRow, 1 } } };
		bool clicked = false;
		branchHit = 0;
		const Result result = Play(page, "timeout 20\nclick \"bugfix/1174-empty\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(branchHit, 2) << Describe(result);
	}
}

TEST(UiScriptSeek, ANamedExactRowBelowTheViewWinsOverAPartialOneInView)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 3 }, { Block::PartialRow, 1 }, { Block::Lines, 90 }, { Block::ExactRow, 1 } } };
		page.inView = inView;
		bool clicked = false;
		branchHit = 0;
		const Result result = Play(page, "timeout 30\nclick \"bugfix/1174-empty\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(branchHit, 2) << Describe(result);
	}
}

TEST(UiScriptSeek, APartialMatchIsStillTheFallbackWhenNothingIsNamedExactly)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 3 }, { Block::PartialRow, 1 }, { Block::Lines, 90 } } };
		page.inView = inView;
		bool clicked = false;
		branchHit = 0;
		const Result result = Play(page, "timeout 30\nclick \"bugfix/1174-empty\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(branchHit, 1) << Describe(result);
	}
}

TEST(UiScriptSeek, SameLabelOnThePageAndInAPopupPicksThePopupEvenRightAfterItOpened)
{
	Page page{ { { Block::Lines, 3 } } };
	bool clicked = false;
	saveHit = 0;
	extra = Extra::Popup;
	const Result result = Play(page, "timeout 20\nclick \"Save\"\n", &clicked);
	extra = Extra::None;
	ExpectAllPassed(result, 1);
	EXPECT_EQ(saveHit, 2) << Describe(result);
}

TEST(UiScriptSeek, SameLabelInTwoOrdinaryWindowsPicksTheOneDrawnLast)
{
	Page page{ { { Block::Lines, 3 } } };
	bool clicked = false;
	saveHit = 0;
	extra = Extra::SecondWindow;   // "Other panel" is begun after the page: drawn last, though lower on the screen
	const Result result = Play(page, "timeout 20\nclick \"Save\"\n", &clicked);
	extra = Extra::None;
	ExpectAllPassed(result, 1);
	EXPECT_EQ(saveHit, 2) << Describe(result);
}

TEST(UiScriptSeek, SameLabelInARailDrawnFirstAndAPageDrawnAfterPicksThePageEvenIfTheRailIsInFront)
{
	Page page{ { { Block::Lines, 3 } } };
	bool clicked = false;
	saveHit = 0;
	extra = Extra::RailFirst;
	const Result result = Play(page, "timeout 20\nclick \"Home\"\n", &clicked);
	extra = Extra::None;
	ExpectAllPassed(result, 1);
	EXPECT_EQ(saveHit, 1) << Describe(result);
}

TEST(UiScriptSeek, AWindowDrawnEarlierButNotThisFrameNeverCovers)
{
	Page page{ { { Block::Lines, 3 } } };
	bool clicked = false;
	extra = Extra::Ghost;   // "Ghost" covers the whole screen for a few frames, then is no longer begun
	const Result result = Play(page, "timeout 20\nexpect item \"Refresh\"\nclick \"Refresh\"\n", &clicked);
	extra = Extra::None;
	ExpectAllPassed(result, 2);
}

TEST(UiScriptSeek, SwitchingBetweenTwoFullSizePlacesLeavesTheCurrentOneUncovered)
{
	Page page;
	bool clicked = false;
	saveHit = 0;
	extra = Extra::Places;
	const Result result = Play(page, "timeout 20\nexpect item \"Beta\"\nclick \"Beta\"\n", &clicked);
	extra = Extra::None;
	ExpectAllPassed(result, 2);
	EXPECT_EQ(saveHit, 2) << Describe(result);
}

TEST(UiScriptSeek, TableCellTextBelowTheFoldOfAChildIsFound)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 40 }, { Block::JournalTable, 80 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"git.diff.79\"\nexpect text \"git.diff.0\"\n", &clicked);
		ExpectAllPassed(result, 2);
		EXPECT_GT(result.scrollMost, 100.0f);   // it scrolled down to read the cell
		EXPECT_FLOAT_EQ(result.scrollEnd, 0.0f);   // and the expect put the page back
	}
}

TEST(UiScriptSeek, TableButtonInALowerRowOfAChildIsClicked)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a scrolling view" : "page window scrolls");
		Page page{ { { Block::Lines, 40 }, { Block::JournalTable, 80 } } };
		page.inView = inView;
		bool clicked = false;
		openedRow = -1;
		const Result result = Play(page, "timeout 20\nclick \"Open step 77\"\n", &clicked);
		ExpectAllPassed(result, 1);
		EXPECT_EQ(openedRow, 77) << Describe(result);
	}
}

TEST(UiScriptSeek, TableCellTextInAnUnscrolledRegionIsFound)
{
	for (const bool inView : { false, true })
	{
		SCOPED_TRACE(inView ? "in a view" : "page window");
		Page page{ { { Block::Lines, 2 }, { Block::JournalTable, 6 } } };
		page.inView = inView;
		bool clicked = false;
		const Result result = Play(page, "timeout 20\nexpect text \"git.diff.5\"\nexpect item \"Open step 5\"\n", &clicked);
		ExpectAllPassed(result, 2);
		EXPECT_FLOAT_EQ(result.scrollMost, 0.0f);   // in view already: nothing scrolls
	}
}

TEST(UiScriptWords, OldFlowAndChainWordsReadAsPlaybook)
{
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("chains"), "playbooks");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("new chain"), "new playbook");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("run chain##runchain"), "run playbook##runplaybook");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("flows"), "playbooks");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("new flow"), "new playbook");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("flow or chain"), "playbook or playbook");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("playbooks"), "");
	EXPECT_EQ(RedSquirrelUiScript::PlaybookWords("home"), "");
}

namespace
{
	ThreadCheckViolation DatabaseViolation(std::uint64_t count)
	{
		ThreadCheckViolation violation;
		violation.what = "database";
		violation.role = "UI thread";
		violation.area = "Window";
		violation.file = "RedSquirrelDatabase.cpp";
		violation.line = 51;
		violation.count = count;
		return violation;
	}

}

TEST(UiScriptTimings, TheSlowestStepsComeLongestFirstAndSkipStepsWithoutTime)
{
	std::vector<RedSquirrelUiScript::Outcome> outcomes;
	const double seconds[] = { 0.5, 5.0, 0.0, 2.0, 2.0, 1.0, 0.25 };
	for (int index = 0; index < 7; ++index)
	{
		RedSquirrelUiScript::Outcome outcome;
		outcome.line = index + 1;
		outcome.source = "step " + std::to_string(index + 1);
		outcome.seconds = seconds[index];
		outcomes.push_back(outcome);
	}
	const auto slowest = RedSquirrelUiScript::SlowestSteps(outcomes, 5);
	ASSERT_EQ(slowest.size(), 5u);
	EXPECT_EQ(slowest[0].line, 2);
	EXPECT_EQ(slowest[1].line, 4);   // a tie keeps the earlier line first
	EXPECT_EQ(slowest[2].line, 5);
	EXPECT_EQ(slowest[3].line, 6);
	EXPECT_EQ(slowest[4].line, 1);
	EXPECT_EQ(RedSquirrelUiScript::SlowestSteps(outcomes, 10).size(), 6u);   // the step without time is not listed
}

TEST(UiScriptTimings, TheSummaryIsOneLineWithTheWallTimeAndTheSlowSteps)
{
	const std::vector<RedSquirrelUiScript::SlowStep> slowest = { { 14, "wait 5", 5.0 }, { 3, "click \"A|B\"", 1.26 } };
	const std::string line = RedSquirrelUiScript::TimingSummary(12.34, slowest);
	EXPECT_EQ(line, "Time: 12.3 s. Slowest: line 14 `wait 5` 5.0 s; line 3 `click \"A/B\"` 1.3 s");
	EXPECT_EQ(line.find('\n'), std::string::npos);
	EXPECT_EQ(RedSquirrelUiScript::TimingSummary(0.0, {}), "Time: not measured.");
	EXPECT_NE(RedSquirrelUiScript::TimingSummary(1.0, { { 1, std::string(80, 'x'), 1.0 } }).find("..."), std::string::npos);
}

TEST(UiScriptTimings, TheReportCarriesTheTimingKeysAndLine)
{
	RedSquirrelUiScript script;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_timing_report";
	script.SetShotsFolder(folder);
	const std::filesystem::path report = script.WriteReport();
	const auto readFile = [](const std::filesystem::path& file)
	{
		std::ifstream in(file);
		return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	};
	EXPECT_NE(readFile(report).find("Time: not measured."), std::string::npos);
	const std::string json = readFile(folder / "report.json");
	EXPECT_NE(json.find("\"wall_seconds\""), std::string::npos);
	EXPECT_NE(json.find("\"slowest_steps\""), std::string::npos);
	std::error_code ignored;
	std::filesystem::remove_all(folder, ignored);
}

TEST(UiScriptThreadChecks, ACleanRunHasNoThreadCheckFailure)
{
	RedSquirrelUiScript script;
	script.NoteThreadChecks({}, false);
	EXPECT_FALSE(script.ThreadCheckFailed());
	EXPECT_EQ(script.Failed(), 0);
}

TEST(UiScriptThreadChecks, ALogLineMakesTheRunFailWithTheFirstLineAndTheCount)
{
	RedSquirrelUiScript script;
	script.NoteThreadChecks({ DatabaseViolation(3), DatabaseViolation(2) }, false);
	EXPECT_TRUE(script.ThreadCheckFailed());
	EXPECT_EQ(script.Failed(), 1);
	EXPECT_EQ(script.ThreadCheckCount(), 5u);
	EXPECT_EQ(script.ThreadCheckFirstLine(), "thread-check: database on UI thread in Window at RedSquirrelDatabase.cpp:51");
}

TEST(UiScriptThreadChecks, TheWarnValveShowsTheRowButDoesNotFail)
{
	RedSquirrelUiScript script;
	script.NoteThreadChecks({ DatabaseViolation(1) }, true);
	EXPECT_FALSE(script.ThreadCheckFailed());
	EXPECT_EQ(script.Failed(), 0);
	EXPECT_EQ(script.ThreadCheckCount(), 1u);
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_threadcheck_warn";
	script.SetShotsFolder(folder);
	const std::filesystem::path report = script.WriteReport();
	std::ifstream in(report);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	EXPECT_NE(text.find("| `thread-check` | warn |"), std::string::npos);
	EXPECT_EQ(text.find("**FAIL**"), std::string::npos);
	std::error_code ignored;
	std::filesystem::remove_all(folder, ignored);
}

TEST(UiScriptThreadChecks, AFailingRunWritesAFailRowIntoTheReport)
{
	RedSquirrelUiScript script;
	script.NoteThreadChecks({ DatabaseViolation(4) }, false);
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_threadcheck_fail";
	script.SetShotsFolder(folder);
	const std::filesystem::path report = script.WriteReport();
	std::ifstream in(report);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	EXPECT_NE(text.find("| `thread-check` | **FAIL** |"), std::string::npos);
	EXPECT_NE(text.find("(4 times, 1 distinct)"), std::string::npos);
	EXPECT_NE(text.find("1 failed"), std::string::npos);
	std::error_code ignored;
	std::filesystem::remove_all(folder, ignored);
}

TEST(UiScriptReportStub, AStartedScriptLeavesANotFinishedReportThatTheRealReportReplaces)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_report_stub";
	std::error_code ignored;
	std::filesystem::remove_all(folder, ignored);
	std::filesystem::create_directories(folder, ignored);
	const std::filesystem::path scriptFile = folder / "stub.rsui";
	std::ofstream(scriptFile) << "wait 1\nexpect text \"Home\"\n";
	RedSquirrelUiScript script;
	std::string error;
	ASSERT_TRUE(script.Load(scriptFile, error)) << error;
	script.SetShotsFolder(folder / "shots");
	script.WriteStartedStub();
	const auto readFile = [](const std::filesystem::path& file)
	{
		std::ifstream in(file);
		return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	};
	const std::string stubMarkdown = readFile(folder / "shots" / "report.md");
	const std::string stubJson = readFile(folder / "shots" / "report.json");
	EXPECT_NE(stubMarkdown.find("started, not finished"), std::string::npos);
	EXPECT_NE(stubMarkdown.find("0 passed, 1 failed"), std::string::npos);
	EXPECT_NE(stubMarkdown.find("2 steps"), std::string::npos);
	EXPECT_NE(stubJson.find("\"state\": \"started\""), std::string::npos);
	script.WriteReport();   // the end of a run: both files are replaced
	EXPECT_EQ(readFile(folder / "shots" / "report.md").find("started, not finished"), std::string::npos);
	EXPECT_EQ(readFile(folder / "shots" / "report.json").find("\"state\""), std::string::npos);
	std::filesystem::remove_all(folder, ignored);
}
