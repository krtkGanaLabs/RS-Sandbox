#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string_view>
#include <thread>

#include "RedSquirrelLog.h"

using namespace redsquirrel;

// A throw in a log sink or tap must cost that one line, never the writer thread (an escape there ends the process,
// and every later LogFlush would wait for a writer that is gone).
namespace
{
	struct RestoreLog
	{
		~RestoreLog()
		{
			SetLogSink(nullptr);
			SetLogTap(nullptr);
		}
	};
}

TEST(LogWriterSurvival, AThrowingSinkLosesItsLineAndTheNextOnesStillArrive)
{
	const RestoreLog restore;
	std::atomic<int> arrived{ 0 };
	SetLogSink([&](LogLevel, std::string_view message)
	{
		if (message == "sink throws here")
			throw std::runtime_error("sink broke");
		if (message == "before" || message == "after one" || message == "after two")   // other threads log too: count only ours
			++arrived;
	});
	Log(LogLevel::Info, "before");
	Log(LogLevel::Warning, "sink throws here");
	Log(LogLevel::Info, "after one");
	Log(LogLevel::Info, "after two");
	LogFlush();
	EXPECT_EQ(arrived.load(), 3);
}

TEST(LogWriterSurvival, AThrowingTapThatIsNotAnExceptionStillLetsTheSinkAndTheWriterGoOn)
{
	const RestoreLog restore;
	std::atomic<int> sinkLines{ 0 };
	std::atomic<int> tapLines{ 0 };
	const auto ours = [](std::string_view message) { return (message == "tap throws here" || message == "next line"); };   // other threads log too
	SetLogSink([&](LogLevel, std::string_view message) { if (ours(message)) ++sinkLines; });
	SetLogTap([&](LogLevel, std::string_view message)
	{
		if (ours(message))
			++tapLines;
		if (message == "tap throws here")
			throw 42;
	});
	Log(LogLevel::Info, "tap throws here");
	Log(LogLevel::Info, "next line");
	LogFlush();
	EXPECT_EQ(sinkLines.load(), 2);   // the sink got the line the tap threw on
	EXPECT_EQ(tapLines.load(), 2);    // and the tap is still called for the next one
}
