#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

#include "RedSquirrelUiBackground.h"
#include "RedSquirrelWorkState.h"

using namespace redsquirrel;

namespace
{
	// A folder of its own under the temp folder, and the work state pointed at it for the length of one test.
	struct WorkFolder
	{
		std::filesystem::path folder;

		explicit WorkFolder(const std::string& name)
			: folder(std::filesystem::temp_directory_path() / ("redsquirrel_workstate_" + name))
		{
			std::error_code ignored;
			std::filesystem::remove_all(folder, ignored);
		}

		~WorkFolder()
		{
			WorkState::Instance().Open({});
			std::error_code ignored;
			std::filesystem::remove_all(folder, ignored);
		}

		std::string Text() const
		{
			std::ifstream stream(folder / "work.json", std::ios::binary);
			std::stringstream text;
			text << stream.rdbuf();
			return text.str();
		}
	};

	// Holds the background worker until the test lets it go, so a write handed to it cannot have run yet.
	struct WorkerGate
	{
		std::mutex lock;
		std::condition_variable changed;
		bool open = false;
		bool started = false;

		WorkerGate()
		{
			UiBackground::Instance().Post([this]
			{
				std::unique_lock<std::mutex> guard(lock);
				started = true;
				changed.notify_all();
				changed.wait(guard, [this] { return open; });
			});
			std::unique_lock<std::mutex> guard(lock);
			changed.wait(guard, [this] { return started; });
		}

		void Open()
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				open = true;
			}
			changed.notify_all();
		}
	};
}

TEST(WorkStateBackgroundSave, SaveIfDueReturnsBeforeTheFileIsWritten)
{
	WorkFolder work("background");
	WorkState& state = WorkState::Instance();
	state.Open(work.folder);
	state.Touch({ "symbol:SearchAndWait", "page", "SearchAndWait", "class or function", 0 });
	WorkerGate gate;
	state.SaveIfDue();   // the first save is due at once; the worker is held, so this returning means it did not wait for the write
	EXPECT_FALSE(std::filesystem::exists(work.folder / "work.json"));
	gate.Open();
	WorkState::WaitForBackgroundWrites();
	EXPECT_NE(work.Text().find("SearchAndWait"), std::string::npos);
}

TEST(WorkStateBackgroundSave, ANewerWriteIsNotOverwrittenByAnOlderOneStillQueued)
{
	WorkFolder work("newest");
	WorkState& state = WorkState::Instance();
	state.Open(work.folder);
	state.Touch({ "symbol:Older", "page", "Older", "", 0 });
	WorkerGate gate;
	state.SaveIfDue();   // queued behind the gate
	state.Touch({ "symbol:Newer", "page", "Newer", "", 0 });
	state.SaveNow();     // written at once, before the queued copy
	gate.Open();
	WorkState::WaitForBackgroundWrites();
	const std::string text = work.Text();
	EXPECT_NE(text.find("Newer"), std::string::npos);
}

TEST(WorkStateBackgroundSave, AFailedBackgroundWriteMakesTheStateDueAgain)
{
	WorkFolder work("failed");
	std::filesystem::create_directories(work.folder);
	{
		std::ofstream blocker(work.folder / "blocked", std::ios::binary);
		blocker << "a file where a folder is needed";
	}
	WorkState& state = WorkState::Instance();
	state.Open(work.folder / "blocked" / "Autosave");   // cannot be created below a file
	state.Touch({ "symbol:Kept", "page", "Kept", "", 0 });
	state.SaveIfDue();
	WorkState::WaitForBackgroundWrites();
	state.SaveIfDue();   // learns the write failed
	EXPECT_EQ(state.LastSaved().rfind("saving...", 0), 0u);
}

TEST(UiBackground, ShutdownFinishesQueuedJobsAndMayBeCalledAgain)
{
	UiBackground background;
	int ran = 0;
	background.Post([&ran] { ++ran; });
	background.Post([&ran] { ++ran; });
	background.Shutdown();
	background.Shutdown();
	EXPECT_EQ(ran, 2);   // what was posted before the shutdown has run
	background.Post([&ran] { ++ran; });   // dropped: no worker may start again while statics are being destroyed
	background.Shutdown();
	EXPECT_EQ(ran, 2);
}

TEST(UiBackground, AResultWithAStaleTokenIsDropped)
{
	UiBackground background;
	UiTokenSource source;
	int shown = 0;
	background.ToUi(source.Capture(), [&shown] { ++shown; });
	source.Bump();   // the page was left, or a newer request started
	background.ToUi(source.Capture(), [&shown] { shown += 10; });
	background.PumpUi();
	EXPECT_EQ(shown, 10);   // only the result of the newer request ran
}

TEST(UiBackground, AResultWithACurrentTokenRunsOnceAndAfterTheSourceIsGone)
{
	UiBackground background;
	int shown = 0;
	{
		UiTokenSource source;
		background.ToUi(source.Capture(), [&shown] { ++shown; });
	}
	background.PumpUi();
	background.PumpUi();
	EXPECT_EQ(shown, 1);
}
