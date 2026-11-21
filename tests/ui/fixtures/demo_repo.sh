#!/bin/bash
# demo_repo.sh <target_dir>: ONE synthetic, deterministic, offline repository for all RedSquirrel click scripts.
#   <target_dir>/focus-demo   the working clone (feature/replay-demo checked out)
#   <target_dir>/origin.git   the bare server snapshot (origin); one commit ahead of what the clone fetched earlier
# See tests/ui/fixtures/DEMO_FIXTURE.md for what is in it. No network, no randomness: every commit has a fixed author and date,
# so the hashes are the same on every run. Runs in Git Bash on Windows and in Linux bash. DEMO_DIRTY=tracked also leaves a
# modified tracked file in the working tree (default: untracked files only, so "Update branch" is not blocked).
set -e
target="$1"
[ -n "$target" ] || { echo "usage: demo_repo.sh <target_dir>" >&2; exit 2; }
mkdir -p "$target"
target="$(cd "$target" && pwd)"
repo="$target/focus-demo"
origin="$target/origin.git"
rm -rf "$repo" "$origin"
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 GIT_TERMINAL_PROMPT=0

# Invented people (the same names as in demo_ado).
AM="Alex Morgan|alex.morgan@example.local"
SR="Sam Rivera|sam.rivera@example.local"
JL="Jordan Lee|jordan.lee@example.local"
PN="Priya Nair|priya.nair@example.local"
RC="Robin Chen|robin.chen@example.local"

w() { mkdir -p "$(dirname "$1")"; cat > "$1"; }
# c <person> <date> <message...>: commit everything that changed, with a fixed author, committer and date.
c()
{
	local who="$1" when="$2"; shift 2
	GIT_AUTHOR_NAME="${who%%|*}" GIT_AUTHOR_EMAIL="${who##*|}" GIT_COMMITTER_NAME="${who%%|*}" GIT_COMMITTER_EMAIL="${who##*|}" \
	GIT_AUTHOR_DATE="$when" GIT_COMMITTER_DATE="$when" git commit -q -a "$@"
}
ca() { git add -A; c "$@"; }

mkdir -p "$repo"
cd "$repo"
git init -q -b master
git config user.name "Alex Morgan"
git config user.email "alex.morgan@example.local"
git config core.autocrlf false
git config core.safecrlf false
git config commit.gpgsign false
git config gc.auto 0

# ---------------------------------------------------------------- master: the history (36 commits, 19 Oct - 18 Nov 2026)
w README.md <<'EOF'
# Axis Control

A small machine-control code base: an axis that moves a drive, a path planner and some I/O devices.

## Modules
- src/        axis, drive, shared types, log
- src/planner path planner and motion profile
- src/io      devices (sensor, valve) and the config reader
- tests/      unit tests (gtest style)
EOF
w .gitignore <<'EOF'
build/
out/
*.obj
*.o
*.log
*.user
.vs/
EOF
w CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.20)
project(AxisControl CXX)
set(CMAKE_CXX_STANDARD 20)
file(GLOB CORE_SOURCES src/*.cpp src/planner/*.cpp src/io/*.cpp)
list(FILTER CORE_SOURCES EXCLUDE REGEX "Test\\.cpp$")
add_library(axiscontrol ${CORE_SOURCES})
target_include_directories(axiscontrol PUBLIC src)
EOF
ca "$AM" "2026-10-19T08:00:00+0000" -m "chore(repo): start the axis control project"

w src/Types.h <<'EOF'
#pragma once
#include <algorithm>

struct Limits
{
	double lower = -100.0;
	double upper = 100.0;
};

// Keeps a value inside [lower, upper].
inline double Clamp(double value, double lower, double upper)
{
	return std::min(std::max(value, lower), upper);
}

// Converts a position in user units to encoder counts.
inline double Scale(double value, double countsPerUnit)
{
	return (value * countsPerUnit);
}
EOF
ca "$AM" "2026-10-20T08:10:00+0000" -m "feat(core): add the shared types"

w src/Axis.h <<'EOF'
#pragma once
#include "Types.h"

class Drive;

class Axis
{
public:
	Axis(Drive& drive, double countsPerUnit);
	void Move(double target);
	void Home();
	double Position() const { return mPosition; }

private:
	Drive& mDrive;
	double mCountsPerUnit;
	double mPosition = 0.0;
};
EOF
w src/Axis.cpp <<'EOF'
#include "Axis.h"
#include "Drive.h"

Axis::Axis(Drive& drive, double countsPerUnit)
	: mDrive(drive), mCountsPerUnit(countsPerUnit)
{
}

void Axis::Move(double target)
{
	const Limits limits;
	const double inside = Clamp(target, limits.lower, limits.upper);
	mDrive.MoveTo(Scale(inside, mCountsPerUnit));
	mPosition = inside;
}

void Axis::Home()
{
	mDrive.MoveTo(0.0);
	mPosition = 0.0;
}
EOF
ca "$AM" "2026-10-20T13:40:00+0000" -m "feat(axis): add the axis with a clamped move"

w src/Drive.h <<'EOF'
#pragma once
#include <vector>

class Axis;

class Drive
{
public:
	void MoveTo(double counts);
	void Run(Axis& axis, const std::vector<double>& targets);
	double Counts() const { return mCounts; }
	bool Stopped() const { return mStopped; }
	void Stop() { mStopped = true; }

private:
	double mCounts = 0.0;
	bool mStopped = false;
};
EOF
w src/Drive.cpp <<'EOF'
#include "Drive.h"
#include "Axis.h"

void Drive::MoveTo(double counts)
{
	if (mStopped)
		return;
	mCounts = counts;
}

// Runs a list of targets one after the other.
void Drive::Run(Axis& axis, const std::vector<double>& targets)
{
	for (const double target : targets)
		axis.Move(target);
}
EOF
ca "$SR" "2026-10-21T09:00:00+0000" -m "feat(drive): add the drive"

w src/AxisTest.cpp <<'EOF'
#include <gtest/gtest.h>
#include "Axis.h"
#include "Drive.h"

TEST(AxisMove, ClampsTheTarget)
{
	Drive drive;
	Axis axis(drive, 10.0);
	axis.Move(500.0);
	EXPECT_EQ(axis.Position(), 100.0);
	EXPECT_EQ(drive.Counts(), 1000.0);
}

TEST(AxisMove, HomeGoesToZero)
{
	Drive drive;
	Axis axis(drive, 10.0);
	axis.Move(20.0);
	axis.Home();
	EXPECT_EQ(axis.Position(), 0.0);
}
EOF
w tests/AxisTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "Axis.h"
#include "Drive.h"

TEST(Axis, RetriggerKeepsTarget)
{
	Drive drive;
	Axis axis(drive, 1.0);
	axis.Move(40.0);
	axis.Move(60.0);
	// a new move replaces the target
	EXPECT_EQ(axis.Position(), 60.0);
}

TEST(Axis, ScaleUsesTheCounts)
{
	EXPECT_EQ(Scale(2.0, 5.0), 10.0);
}
EOF
ca "$AM" "2026-10-21T15:20:00+0000" -m "test(axis): add the first axis tests"

cat >> CMakeLists.txt <<'EOF'

enable_testing()
file(GLOB TEST_SOURCES src/*Test.cpp tests/*.cpp)
add_executable(axistests ${TEST_SOURCES})
target_link_libraries(axistests axiscontrol gtest gtest_main)
add_test(NAME axistests COMMAND axistests)
EOF
c "$SR" "2026-10-22T10:30:00+0000" -m "chore(build): add the unit test target"
c_old=$(git rev-parse HEAD~3)   # for story/1031-old

w src/Log.h <<'EOF'
#pragma once

void Log(const char* text);
void LogError(const char* text);
EOF
w src/Log.cpp <<'EOF'
#include "Log.h"
#include <cstdio>

void Log(const char* text)
{
	std::printf("[info] %s\n", text);
}

void LogError(const char* text)
{
	std::printf("[error] %s\n", text);
}
EOF
ca "$JL" "2026-10-23T09:15:00+0000" -m "feat(log): add a small log"

w src/io/Device.h <<'EOF'
#pragma once
#include <string>

// Base class of everything that is wired to the machine.
class Device
{
public:
	explicit Device(std::string name) : mName(std::move(name)) {}
	virtual ~Device() = default;
	virtual bool Ready() const = 0;
	virtual void Update() = 0;
	const std::string& Name() const { return mName; }

private:
	std::string mName;
};
EOF
ca "$JL" "2026-10-26T08:45:00+0000" -m "feat(io): add the device base class"

w src/io/Sensor.h <<'EOF'
#pragma once
#include "Device.h"

class Sensor : public Device
{
public:
	explicit Sensor(std::string name) : Device(std::move(name)) {}
	bool Ready() const override { return mReady; }
	void Update() override;
	void Feed(int raw) { mRaw = raw; }
	int Level() const { return mLevel; }

private:
	bool mReady = false;
	int mRaw = 0;
	int mLevel = 0;
};
EOF
w src/io/Sensor.cpp <<'EOF'
#include "Sensor.h"

void Sensor::Update()
{
	mLevel = mRaw;
	mReady = true;
}
EOF
ca "$JL" "2026-10-27T09:30:00+0000" -m "feat(io): add the sensor"

w src/io/Valve.h <<'EOF'
#pragma once
#include "Device.h"

class Valve : public Device
{
public:
	explicit Valve(std::string name) : Device(std::move(name)) {}
	bool Ready() const override { return true; }
	void Update() override;
	bool Open() const { return mOpen; }
	void Command(bool open) { mWanted = open; }

private:
	bool mOpen = false;
	bool mWanted = false;
};
EOF
w src/io/Valve.cpp <<'EOF'
#include "Valve.h"

void Valve::Update()
{
	mOpen = mWanted;
}
EOF
ca "$JL" "2026-10-27T14:05:00+0000" -m "feat(io): add the valve"

w tests/IoTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "io/Sensor.h"
#include "io/Valve.h"

TEST(Io, ReadsBackSmall)
{
	Sensor sensor("part-present");
	sensor.Feed(3);
	sensor.Update();
	EXPECT_EQ(sensor.Level(), 3);
}

TEST(Io, ValveFollowsTheCommand)
{
	Valve valve("vacuum");
	valve.Command(true);
	valve.Update();
	EXPECT_TRUE(valve.Open());
}
EOF
ca "$JL" "2026-10-28T10:00:00+0000" -m "test(io): add the device tests"

w src/Path.h <<'EOF'
#pragma once

// Cost of the cheapest way from one stop to another.
int ShortestPath(int from, int to);
EOF
w src/planner/PathPlanner.h <<'EOF'
#pragma once
#include <vector>

class PathPlanner
{
public:
	void AddStop(int stop) { mStops.push_back(stop); }
	int Length() const;
	const std::vector<int>& Stops() const { return mStops; }

private:
	std::vector<int> mStops;
};
EOF
w src/planner/PathPlanner.cpp <<'EOF'
#include "PathPlanner.h"
#include "Path.h"

int PathPlanner::Length() const
{
	int total = 0;
	for (std::size_t index = 1; index < mStops.size(); ++index)
		total += ShortestPath(mStops[index - 1], mStops[index]);
	return total;
}

int ShortestPath(int from, int to)
{
	return (to > from ? to - from : from - to);
}
EOF
ca "$PN" "2026-10-29T09:20:00+0000" -m "feat(planner): add the path planner"
git tag -a v0.1.0 -m "First drop: axis, drive, io and planner" HEAD

w tests/PlannerTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "planner/PathPlanner.h"

TEST(Planner, LengthAddsTheSegments)
{
	PathPlanner planner;
	planner.AddStop(0);
	planner.AddStop(5);
	planner.AddStop(2);
	EXPECT_EQ(planner.Length(), 8);
}
EOF
ca "$PN" "2026-10-30T11:10:00+0000" -m "test(planner): add the planner tests"

w src/io/ConfigReader.h <<'EOF'
#pragma once
#include <map>
#include <string>

class ConfigReader
{
public:
	bool Load(const std::string& text);
	double Number(const std::string& key, double fallback) const;

private:
	std::map<std::string, std::string> mValues;
};
EOF
w src/io/ConfigReader.cpp <<'EOF'
#include "ConfigReader.h"
#include <sstream>

bool ConfigReader::Load(const std::string& text)
{
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		const std::size_t equals = line.find('=');
		if (equals == std::string::npos)
			continue;
		mValues[line.substr(0, equals)] = line.substr(equals + 1);
	}
	return !mValues.empty();
}

double ConfigReader::Number(const std::string& key, double fallback) const
{
	const auto found = mValues.find(key);
	return (found == mValues.end() ? fallback : std::stod(found->second));
}
EOF
ca "$RC" "2026-10-30T15:45:00+0000" -m "feat(config): add the config reader"

w .env <<'EOF'
# Local settings for the sample machine. Values are made up.
MACHINE_HOST=127.0.0.1
SERVICE_TOKEN=demo-not-a-real-token
EOF
ca "$AM" "2026-11-02T08:30:00+0000" -m "chore(env): add the local sample settings"

w .redsquirrel/rules.json <<'EOF'
{
  "$schema": "rs-schema/rules.schema.json",
  "version": 1,
  "rules": [
    { "id": "goto", "severity": "error", "source": { "doc": "Example style guide", "section": "3.2", "url": "https://wiki.example.invalid/style#jumps" } },
    { "id": "no-unsafe-copy", "title": "No unsafe string copy", "kind": "banned-api", "names": ["strcpy", "sprintf"], "files": "src/*.cpp",
      "replacement": "std::string or std::snprintf", "source": { "doc": "Example style guide", "section": "4.1" } },
    { "id": "commit-format", "title": "Commit format", "kind": "pr", "check": "commit-subject", "severity": "error",
      "source": { "doc": "Example process page", "section": "2.1", "url": "https://wiki.example.invalid/process#commits" } }
  ],
  "guidelines": [
    { "id": "G-NAM-01", "title": "Names say what they hold", "text": "No single letters outside short loops.", "tags": ["naming"],
      "source": { "doc": "Example style guide", "section": "3.1" } },
    { "id": "G-THR-01", "title": "Join every thread", "text": "A thread is joined before its owner goes away.", "tags": ["threading"],
      "source": { "doc": "Example style guide", "section": "5.2" } },
    { "id": "G-ERR-01", "title": "Say why an error happened", "text": "A message names what failed and what to do next.", "tags": ["errors", "ui"] }
  ]
}
EOF
ca "$AM" "2026-11-02T09:10:00+0000" -m "chore(rules): add the team rules and guideline cards"

w src/Calc.h <<'EOF'
#pragma once

void Calc();
EOF
w src/Calc.cpp <<'EOF'
#include "Calc.h"

void Erase()
{
}

void Calc()
{
	Erase();
}
EOF
ca "$SR" "2026-11-03T09:05:00+0000" -m "feat(calc): add the display calculator"

w src/planner/Profile.h <<'EOF'
#pragma once

// A trapezoid motion profile: ramp up, hold, ramp down.
struct Profile
{
	double rampTime = 0.1;
	double holdTime = 0.0;
	double Duration() const { return (rampTime * 2.0 + holdTime); }
};
EOF
w src/planner/Profile.cpp <<'EOF'
#include "Profile.h"

Profile MakeProfile(double distance, double speed)
{
	Profile profile;
	profile.holdTime = (speed > 0.0 ? distance / speed : 0.0);
	return profile;
}
EOF
ca "$PN" "2026-11-04T10:25:00+0000" -m "feat(planner): add the motion profile"

cat >> README.md <<'EOF'

## Layout of the tests
Unit tests sit next to the code (src/*Test.cpp) or in tests/. They use the gtest macros `TEST(Suite, Name)`.
EOF
c "$AM" "2026-11-05T08:50:00+0000" -m "docs(readme): describe the tests"

# The replay sample: a tiny axis project the replay click script works on (feature/replay-demo starts here).
w samples/replay-axis/src/Axis.cpp <<'EOF'
void Move(int target)
{
	Drive(target);
}

void Home()
{
	Drive(0);
}
EOF
w samples/replay-axis/src/Axis.h <<'EOF'
#pragma once
void Move(int target);
void Home();
EOF
w samples/replay-axis/generated/Ids.h <<'EOF'
#define AXIS_ID 1
EOF
w samples/replay-axis/README.md <<'EOF'
# Axis

Moves the axis.
EOF
ca "$AM" "2026-11-05T13:00:00+0000" -m "chore(samples): add the replay sample"
replay_base=$(git rev-parse HEAD)

w src/Drive.cpp <<'EOF'
#include "Drive.h"
#include "Axis.h"

void Drive::MoveTo(double counts)
{
	if (mStopped)
		return;
	mCounts = counts;
}

// Runs a list of targets one after the other; stops when the drive was stopped.
void Drive::Run(Axis& axis, const std::vector<double>& targets)
{
	for (const double target : targets)
	{
		if (mStopped)
			return;
		axis.Move(target);
	}
}
EOF
c "$SR" "2026-11-06T09:40:00+0000" -m "fix(drive): stop the run when the drive was stopped"

w src/io/ConfigReader.cpp <<'EOF'
#include "ConfigReader.h"
#include <sstream>

namespace
{
	void ParseLine(const std::string& line, std::map<std::string, std::string>& values)
	{
		const std::size_t equals = line.find('=');
		if (equals == std::string::npos)
			return;
		values[line.substr(0, equals)] = line.substr(equals + 1);
	}
}

bool ConfigReader::Load(const std::string& text)
{
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
		ParseLine(line, mValues);
	return !mValues.empty();
}

double ConfigReader::Number(const std::string& key, double fallback) const
{
	const auto found = mValues.find(key);
	return (found == mValues.end() ? fallback : std::stod(found->second));
}
EOF
c "$RC" "2026-11-06T14:30:00+0000" -m "refactor(config): split the line parsing from the loading"

cat > src/planner/Profile.cpp <<'EOF'
#include "Profile.h"

Profile MakeProfile(double distance, double speed)
{
	Profile profile;
	profile.rampTime = (speed > 50.0 ? 0.2 : 0.1);
	profile.holdTime = (speed > 0.0 ? distance / speed : 0.0);
	return profile;
}
EOF
c "$PN" "2026-11-09T09:00:00+0000" -m "feat(planner): use a longer ramp for fast moves"

w src/io/Sensor.cpp <<'EOF'
#include "Sensor.h"

void Sensor::Update()
{
	if (!mReady)
	{
		// The first reading after power-up is not stable yet.
		mReady = true;
		return;
	}
	mLevel = mRaw;
}
EOF
c "$JL" "2026-11-09T15:10:00+0000" -m "fix(io): skip the unstable first sensor reading"

w src/Types.h <<'EOF'
#pragma once
#include <algorithm>

struct Limits
{
	double lower = -100.0;
	double upper = 100.0;
};

// Keeps a value inside [lower, upper].
inline double Clamp(double value, double lower, double upper)
{
	return std::min(std::max(value, lower), upper);
}

// Converts a position in user units to encoder counts.
inline double Scale(double value, double countsPerUnit)
{
	return (value * countsPerUnit);
}

// True when a value is inside [lower, upper].
inline bool Inside(double value, const Limits& limits)
{
	return (value >= limits.lower && value <= limits.upper);
}
EOF
ca "$AM" "2026-11-10T08:20:00+0000" -m "refactor(core): add Inside next to Clamp"
git tag -a v0.2.0 -m "Second drop: config reader, profile, sample" HEAD
fork_story=$(git rev-parse HEAD)

# The server side of the replay sample (the same patch as the branch's first commit, a squashed PR, a README change).
cat > samples/replay-axis/src/Axis.cpp <<'EOF'
void Move(int target)
{
	Drive(Clamp(target));
}

void Home()
{
	Drive(0);
}
EOF
c "$AM" "2026-11-10T10:00:00+0000" -m "fix(axis): clamp targets (picked from the branch)"
cat > samples/replay-axis/src/Axis.cpp <<'EOF'
void Move(int target)
{
	Drive(Clamp(target));
}

void Home()
{
	Drive(0, HomeSpeed());
}
EOF
printf '#define AXIS_ID 1\n#define AXIS_LIMIT 2\n' > samples/replay-axis/generated/Ids.h
c "$AM" "2026-11-10T11:00:00+0000" -m "Merged PR 12: home speed and limits" -m "* feat(axis): add the home speed
* feat(axis): add the limits"
printf '# Axis\n\nMoves the axis within its limits.\n' > samples/replay-axis/README.md
c "$AM" "2026-11-10T12:00:00+0000" -m "docs(samples): describe the limits"

w src/planner/PathPlanner.cpp <<'EOF'
#include "PathPlanner.h"
#include "Path.h"

int PathPlanner::Length() const
{
	if (mStops.size() < 2)
		return 0;
	int total = 0;
	for (std::size_t index = 1; index < mStops.size(); ++index)
		total += ShortestPath(mStops[index - 1], mStops[index]);
	return total;
}

int ShortestPath(int from, int to)
{
	return (to > from ? to - from : from - to);
}
EOF
c "$PN" "2026-11-11T09:30:00+0000" -m "fix(planner): handle a path with fewer than two stops"

w tests/DriveTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "Axis.h"
#include "Drive.h"

TEST(Drive, RunMovesThroughTheTargets)
{
	Drive drive;
	Axis axis(drive, 1.0);
	drive.Run(axis, { 10.0, 20.0, 30.0 });
	EXPECT_EQ(axis.Position(), 30.0);
}

TEST(Drive, StoppedDriveDoesNotMove)
{
	Drive drive;
	Axis axis(drive, 1.0);
	drive.Stop();
	drive.Run(axis, { 10.0 });
	EXPECT_EQ(drive.Counts(), 0.0);
}
EOF
ca "$SR" "2026-11-12T10:15:00+0000" -m "test(drive): add the drive tests"

cat >> CMakeLists.txt <<'EOF'

if(MSVC)
	target_compile_options(axiscontrol PRIVATE /W4)
else()
	target_compile_options(axiscontrol PRIVATE -Wall -Wextra)
endif()
EOF
c "$JL" "2026-11-12T16:00:00+0000" -m "chore(build): turn the compiler warnings on"

w src/Log.cpp <<'EOF'
#include "Log.h"
#include <cstdio>

void Log(const char* text)
{
	std::printf("[info] %s\n", text);
	std::fflush(stdout);
}

void LogError(const char* text)
{
	std::printf("[error] %s\n", text);
	std::fflush(stdout);
}
EOF
c "$JL" "2026-11-13T09:00:00+0000" -m "fix(log): flush after every line"

cat > src/planner/Profile.h <<'EOF'
#pragma once

// A trapezoid motion profile: ramp up, hold, ramp down.
struct Profile
{
	double rampTime = 0.1;
	double holdTime = 0.0;
	double Duration() const { return (rampTime * 2.0 + holdTime); }
};

Profile MakeProfile(double distance, double speed);
EOF
c "$PN" "2026-11-13T14:20:00+0000" -m "fix(planner): declare MakeProfile in the header"

cat >> README.md <<'EOF'

## Build
    cmake -S . -B build
    cmake --build build
    ctest --test-dir build
EOF
c "$AM" "2026-11-16T08:40:00+0000" -m "docs(readme): add the build steps"
fork_valve=$(git rev-parse HEAD)

w src/io/Valve.cpp <<'EOF'
#include "Valve.h"

void Valve::Update()
{
	// A valve that is told twice to open stays open (no chatter).
	if (mWanted == mOpen)
		return;
	mOpen = mWanted;
}
EOF
c "$JL" "2026-11-17T09:20:00+0000" -m "fix(io): do not toggle a valve that already has its state"

w src/Calc.cpp <<'EOF'
#include "Calc.h"

void Calc()
{
}
EOF
git add -A
GIT_AUTHOR_NAME="Robin Chen" GIT_AUTHOR_EMAIL="robin.chen@example.local" GIT_COMMITTER_NAME="Robin Chen" GIT_COMMITTER_EMAIL="robin.chen@example.local" \
GIT_AUTHOR_DATE="2026-11-18T09:00:00+0000" GIT_COMMITTER_DATE="2026-11-18T09:00:00+0000" \
git commit -q -m "Merged PR 1173: Remove Erase button" -m "* refactor(calc): remove the Erase button handler"
M=$(git rev-parse HEAD)   # the server's master when the clone last fetched

# ---------------------------------------------------------------- branches that start before master moved on
br() { git switch -q -c "$1" "$2"; }

# story/1031-old: one old commit.
br story/1031-old "$c_old"
w src/Old.cpp <<'EOF'
int Old()
{
	return 1;
}
EOF
ca "$AM" "2026-10-23T08:00:00+0000" -m "feat(old): add Old"

# story/1145-axis-limits: the PR branch (!1174). Axis::Move gets a limits parameter and refuses a move beyond the hard stop.
br story/1145-axis-limits "$fork_story"
cat > src/Types.h <<'EOF'
#pragma once
#include <algorithm>

struct Limits
{
	double lower = -100.0;
	double upper = 100.0;
	double hardStop = 150.0;   // a target beyond this is refused, not clamped
};

// Keeps a value inside [lower, upper].
inline double Clamp(double value, double lower, double upper)
{
	return std::min(std::max(value, lower), upper);
}

// Converts a position in user units to encoder counts.
inline double Scale(double value, double countsPerUnit)
{
	return (value * countsPerUnit);
}

// True when a value is inside [lower, upper].
inline bool Inside(double value, const Limits& limits)
{
	return (value >= limits.lower && value <= limits.upper);
}
EOF
cat > src/Axis.h <<'EOF'
#pragma once
#include "Types.h"

class Drive;

class Axis
{
public:
	Axis(Drive& drive, double countsPerUnit);
	void Move(double target, const Limits& limits);
	void Home();
	double Position() const { return mPosition; }

private:
	Drive& mDrive;
	double mCountsPerUnit;
	double mPosition = 0.0;
};
EOF
cat > src/Axis.cpp <<'EOF'
#include "Axis.h"
#include "Drive.h"

Axis::Axis(Drive& drive, double countsPerUnit)
	: mDrive(drive), mCountsPerUnit(countsPerUnit)
{
}

void Axis::Move(double target, const Limits& limits)
{
	const double inside = Clamp(target, limits.lower, limits.upper);
	mDrive.MoveTo(Scale(inside, mCountsPerUnit));
	mPosition = inside;
}

void Axis::Home()
{
	mDrive.MoveTo(0.0);
	mPosition = 0.0;
}
EOF
sed 's/axis.Move(target);/axis.Move(target, Limits());/' src/Drive.cpp > src/Drive.tmp && mv src/Drive.tmp src/Drive.cpp
sed -e 's/axis.Move(500.0);/axis.Move(500.0, Limits());/' -e 's/axis.Move(20.0);/axis.Move(20.0, Limits());/' src/AxisTest.cpp > src/AxisTest.tmp && mv src/AxisTest.tmp src/AxisTest.cpp
sed -e 's/axis.Move(40.0);/axis.Move(40.0, Limits());/' -e 's/axis.Move(60.0);/axis.Move(60.0, Limits());/' tests/AxisTests.cpp > tests/AxisTests.tmp && mv tests/AxisTests.tmp tests/AxisTests.cpp
ca "$AM" "2026-11-16T10:00:00+0000" -m "feat(axis): pass the limits to Axis::Move"
cat >> src/AxisTest.cpp <<'EOF'

TEST(AxisMove, ClampsToTheGivenLimits)
{
	Drive drive;
	Axis axis(drive, 1.0);
	Limits limits;
	limits.upper = 50.0;
	axis.Move(80.0, limits);
	EXPECT_EQ(axis.Position(), 50.0);
}
EOF
ca "$AM" "2026-11-16T15:30:00+0000" -m "test(axis): clamp to the given limits"
cat > src/Axis.cpp <<'EOF'
#include "Axis.h"
#include "Drive.h"
#include "Log.h"

Axis::Axis(Drive& drive, double countsPerUnit)
	: mDrive(drive), mCountsPerUnit(countsPerUnit)
{
}

void Axis::Move(double target, const Limits& limits)
{
	if (target < -limits.hardStop || target > limits.hardStop)
	{
		LogError("Move refused: the target is beyond the hard stop");
		return;
	}
	const double inside = Clamp(target, limits.lower, limits.upper);
	mDrive.MoveTo(Scale(inside, mCountsPerUnit));
	mPosition = inside;
}

void Axis::Home()
{
	mDrive.MoveTo(0.0);
	mPosition = 0.0;
}
EOF
cat >> src/AxisTest.cpp <<'EOF'

TEST(AxisMove, RefusesAMoveBeyondTheHardStop)
{
	Drive drive;
	Axis axis(drive, 1.0);
	axis.Move(200.0, Limits());
	EXPECT_EQ(axis.Position(), 0.0);
}
EOF
ca "$AM" "2026-11-17T09:10:00+0000" -m "fix(axis): refuse a move beyond the hard stop"
story1145=$(git rev-parse HEAD)

# story/1172-planner-profile: !1172, two commits.
br story/1172-planner-profile "$fork_story"
cat > src/planner/Profile.cpp <<'EOF'
#include "Profile.h"
#include <string>

Profile MakeProfile(double distance, double speed)
{
	Profile profile;
	profile.rampTime = (speed > 50.0 ? 0.2 : 0.1);
	profile.holdTime = (speed > 0.0 ? distance / speed : 0.0);
	return profile;
}

// The profile as a line of XML for the motion export.
std::string ProfileToXml(const Profile& profile)
{
	return ("<profile ramp=\"" + std::to_string(profile.rampTime) + "\" hold=\"" + std::to_string(profile.holdTime) + "\"/>");
}
EOF
cat > src/planner/Profile.h <<'EOF'
#pragma once
#include <string>

// A trapezoid motion profile: ramp up, hold, ramp down.
struct Profile
{
	double rampTime = 0.1;
	double holdTime = 0.0;
	double Duration() const { return (rampTime * 2.0 + holdTime); }
};

Profile MakeProfile(double distance, double speed);
std::string ProfileToXml(const Profile& profile);
EOF
ca "$SR" "2026-11-13T10:00:00+0000" -m "feat(planner): export a motion profile as XML"
cat >> tests/PlannerTests.cpp <<'EOF'

TEST(Planner, ProfileXmlHasTheRamp)
{
	Profile profile;
	EXPECT_NE(ProfileToXml(profile).find("ramp="), std::string::npos);
}
EOF
sed -i.bak 's|#include "planner/PathPlanner.h"|#include "planner/PathPlanner.h"\n#include "planner/Profile.h"|' tests/PlannerTests.cpp && rm -f tests/PlannerTests.cpp.bak
ca "$SR" "2026-11-13T16:00:00+0000" -m "test(planner): check the profile XML"

# story/2102-valve-cmd: conflicts with master in src/io/Valve.cpp (master changed the same lines on 17 Nov).
br story/2102-valve-cmd "$fork_valve"
w src/io/Valve.cpp <<'EOF'
#include "Valve.h"

void Valve::Update()
{
	// Only commands the valve supports are applied.
	if (!mWanted && !mOpen)
		return;
	mOpen = mWanted;
}
EOF
ca "$JL" "2026-11-17T11:00:00+0000" -m "feat(io): apply only the commands the valve supports"

# story/2110-soft-limit: 4 commits by Robin Chen.
br story/2110-soft-limit "$fork_story"
w src/SoftLimit.h <<'EOF'
#pragma once

// Stops a move before the mechanical end stop; the backlash shifts the limit.
bool PastSoftLimit(double target, double softLimit, double backlash);
EOF
w src/SoftLimit.cpp <<'EOF'
#include "SoftLimit.h"

bool PastSoftLimit(double target, double softLimit, double backlash)
{
	return (target > softLimit - backlash);
}
EOF
ca "$RC" "2026-11-14T09:00:00+0000" -m "feat(axis): add the soft limit check"
cat >> src/SoftLimit.cpp <<'EOF'

double SoftLimitFromConfig(const ConfigReader& config)
{
	return config.Number("axis.softLimit", 90.0);
}
EOF
sed -i.bak '1a #include "io/ConfigReader.h"' src/SoftLimit.cpp && rm -f src/SoftLimit.cpp.bak
printf '\ndouble SoftLimitFromConfig(const ConfigReader& config);\n' >> src/SoftLimit.h
sed -i.bak '1a #include "io/ConfigReader.h"' src/SoftLimit.h && rm -f src/SoftLimit.h.bak
ca "$RC" "2026-11-14T15:00:00+0000" -m "feat(axis): read the soft limit from the config"
w tests/SoftLimitTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "SoftLimit.h"

TEST(SoftLimit, RefusesPastTheLimit)
{
	EXPECT_TRUE(PastSoftLimit(95.0, 90.0, 0.0));
}

TEST(SoftLimit, TheExactLimitIsAllowed)
{
	EXPECT_FALSE(PastSoftLimit(90.0, 90.0, 0.0));
}
EOF
ca "$RC" "2026-11-15T10:00:00+0000" -m "test(axis): the exact soft limit is allowed"
cat > src/SoftLimit.cpp <<'EOF'
#include "SoftLimit.h"
#include "io/ConfigReader.h"

bool PastSoftLimit(double target, double softLimit, double backlash)
{
	// Compare after the backlash offset, so the exact limit stays allowed.
	return (target + backlash > softLimit);
}

double SoftLimitFromConfig(const ConfigReader& config)
{
	return config.Number("axis.softLimit", 90.0);
}
EOF
ca "$RC" "2026-11-16T09:30:00+0000" -m "fix(axis): compare the soft limit after the backlash offset"

# feature/backend-timing-log: no pull request.
br feature/backend-timing-log "$fork_story"
w src/Timing.h <<'EOF'
#pragma once

// Logs how long a named step took.
void LogTiming(const char* name, double seconds);
EOF
w src/Timing.cpp <<'EOF'
#include "Timing.h"
#include "Log.h"
#include <cstdio>

void LogTiming(const char* name, double seconds)
{
	char text[96];
	std::snprintf(text, sizeof(text), "%s took %.3f s", name, seconds);
	Log(text);
}
EOF
ca "$JL" "2026-11-15T09:00:00+0000" -m "feat(log): log how long a step took"
cat >> src/Timing.cpp <<'EOF'

void LogTimingError(const char* name, double seconds)
{
	char text[96];
	std::snprintf(text, sizeof(text), "%s was slow: %.3f s", name, seconds);
	LogError(text);
}
EOF
ca "$JL" "2026-11-15T14:00:00+0000" -m "feat(log): log a step that was slow as an error"

# guidelines: an orphan history like the guidelines click script expects (main + feature/soft-limit with a rule-breaking commit).
git switch -q --orphan guidelines/main
git rm -rq --cached . 2>/dev/null || true
find . -mindepth 1 -maxdepth 1 ! -name .git -exec rm -rf {} +
mkdir -p src .redsquirrel
git show "$M:.redsquirrel/rules.json" > .redsquirrel/rules.json
cat > src/Axis.cpp <<'EOF'
#include <cstring>

void Copy(char* target, const char* from)
{
	strcpy(target, from);
}
EOF
ca "$AM" "2026-11-04T09:00:00+0000" -m "chore(repo): start the example axis"
br feature/soft-limit guidelines/main
cat > src/Axis.cpp <<'EOF'
#include <cstring>

void Copy(char* target, const char* from)
{
	strcpy(target, from);
}

int SoftLimit(int position, int limit)
{
	if (position > limit)
		goto clamp;
	return position;
clamp:
	char text[32];
	std::sprintf(text, "%d", limit);
	return limit;
}
EOF
c "$AM" "2026-11-04T10:00:00+0000" -m "add a soft limit"

# ---------------------------------------------------------------- the clone state: master behind the server, branches on the server's master
git switch -q master
git branch -q bugfix/1174-empty "$M"

git switch -q -c story/1114-mine "$M"
cat > src/Axis.cpp <<'EOF'
#include "Axis.h"
#include "Drive.h"

Axis::Axis(Drive& drive, double countsPerUnit)
	: mDrive(drive), mCountsPerUnit(countsPerUnit)
{
}

void Axis::Move(double target)
{
	const Limits limits;
	const double inside = Clamp(target, limits.lower, limits.upper);
	mDrive.MoveTo(Scale(inside, mCountsPerUnit));
	mPosition = inside;
}

void Axis::Retrigger(double target)
{
	// A new target while a move runs replaces the old one.
	Move(target);
}

void Axis::Home()
{
	mDrive.MoveTo(0.0);
	mPosition = 0.0;
}
EOF
sed 's/\tvoid Home();/\tvoid Retrigger(double target);\n\tvoid Home();/' src/Axis.h > src/Axis.tmp && mv src/Axis.tmp src/Axis.h
ca "$AM" "2026-11-18T11:00:00+0000" -m "feat(axis): retrigger"
cat >> tests/AxisTests.cpp <<'EOF'

TEST(Axis, Retrigger)
{
	Drive drive;
	Axis axis(drive, 1.0);
	axis.Move(10.0);
	axis.Retrigger(30.0);
	EXPECT_EQ(axis.Position(), 30.0);
}
EOF
ca "$AM" "2026-11-18T12:00:00+0000" -m "test(axis): retrigger"

# story/2101-retrigger: 3 commits (a separate retrigger helper).
br story/2101-retrigger "$M"
w src/Retrigger.h <<'EOF'
#pragma once

// True when a new target should replace the running one.
bool ShouldRetrigger(double running, double requested);
EOF
w src/Retrigger.cpp <<'EOF'
#include "Retrigger.h"

bool ShouldRetrigger(double running, double requested)
{
	return (running != requested);
}
EOF
ca "$AM" "2026-11-18T13:00:00+0000" -m "feat(axis): decide when a move is retriggered"
w tests/RetriggerTests.cpp <<'EOF'
#include <gtest/gtest.h>
#include "Retrigger.h"

TEST(Retrigger, SameTargetIsIgnored)
{
	EXPECT_FALSE(ShouldRetrigger(5.0, 5.0));
}
EOF
ca "$AM" "2026-11-18T13:30:00+0000" -m "test(axis): the same target is not a retrigger"
printf '\n// Targets closer than this are the same target.\nconstexpr double RetriggerTolerance = 0.001;\n' >> src/Retrigger.h
c "$AM" "2026-11-18T14:00:00+0000" -m "feat(axis): add the retrigger tolerance"

# Review branches (tests/ui/prreview.rsui, tests/eval/reviews.json): seeded slips marked "// demo: <rule>" on new branches off the server's master.
rc() { GIT_AUTHOR_NAME="Alex Morgan" GIT_AUTHOR_EMAIL="alex.morgan@example.local" GIT_COMMITTER_NAME="Alex Morgan" GIT_COMMITTER_EMAIL="alex.morgan@example.local" \
	GIT_AUTHOR_DATE="$1" GIT_COMMITTER_DATE="$1" git commit -q "${@:2}"; }
br story/2201-retrigger-review "$M"
printf '\nvoid Retrigger(int target)\n{\n\tint last_target = target; // demo: h-naming-local, locals are camelCase\n\tDrive(last_target);\n}\n' >> src/Axis.cpp
rc "2026-11-10T08:05:00+0000" -am "feat(axis): retrigger the move"
printf '#include <thread>\n#include "Axis.h"\n\nstruct Watcher\n{\n\tint mCount = 0;\n\tvoid Start()\n\t{\n\t\tstd::thread worker([this] { mCount++; }); // demo: thread-unlocked-member, no lock\n\t\tworker.join();\n\t}\n};\n' > src/Watcher.cpp
git add -A && rc "2026-11-10T11:40:00+0000" -m "feat(axis): watch the retrigger"
printf '#pragma once\nstruct retrigger_state { int Count; }; // demo: naming-class, types are PascalCase\n' > src/RetriggerState.h
git add -A && rc "2026-11-11T09:25:00+0000" -m "feat(axis): retrigger state"
br story/2202-search-thread "$M"
printf '#include <thread>\n#include "Path.h"\n\nvoid StartSearch()\n{\n\tstd::thread search([] { ShortestPath(0, 9); }); // demo: thread-never-joined\n}\n' > src/Search.cpp
printf 'int Cost(int from, int to)\n{\n\treturn (to - from) * 2;   // no test calls Cost: allowed h-no-test\n}\n' > src/Path.cpp
git add -A && rc "2026-11-11T10:00:00+0000" -m "feat(path): search in a thread"
br story/2203-timing-log "$M"
printf '#include "Log.h"\n#include <chrono>\n\nvoid LogTimingNote(const char* name)\n{\n\tchar* text = new char[64]; // demo: h-raw-new, guidelines: no raw new/delete\n\tLog(text);\n\tdelete[] text;\n}\n' > src/TimingNote.cpp
git add -A && rc "2026-11-11T15:30:00+0000" -m "feat(log): log the timing"
br story/2204-calc-twice "$M"
printf '\nint Twice(int value)\n{\n\treturn (value * 2);\n}\n' >> src/Calc.cpp
printf '#include "Calc.h"\n\nTEST(Calc, TwiceDoublesTheValue) { EXPECT_EQ(Twice(2), 4); }\n' > tests/CalcTests.cpp
git add -A && rc "2026-11-12T09:00:00+0000" -m "feat(calc): add Twice with its test"
br story/2205-calc-comment "$M"
printf '// Shows the display and clears it.\n' | cat - src/Calc.cpp > src/Calc.tmp && mv src/Calc.tmp src/Calc.cpp
rc "2026-11-12T13:00:00+0000" -am "docs(calc): describe Calc"

# Filler branches (long branch lists).
for index in $(seq 0 29); do git branch -q "story/9${index}-filler" "$M~1"; done

# ---------------------------------------------------------------- feature/replay-demo: made before master moved on (5 own commits)
git switch -q -c feature/replay-demo "$replay_base"
cat > samples/replay-axis/src/Axis.cpp <<'EOF'
void Move(int target)
{
	Drive(Clamp(target));
}

void Home()
{
	Drive(0);
}
EOF
c "$AM" "2026-11-06T08:00:00+0000" -m "feat(axis): clamp the move target"
printf '#pragma once\nvoid Move(int target);\nvoid Home();\nvoid Trace();\n' > samples/replay-axis/src/Axis.h
c "$AM" "2026-11-06T09:00:00+0000" -m "chore(debug): add a trace line"
GIT_AUTHOR_NAME="Alex Morgan" GIT_AUTHOR_EMAIL="alex.morgan@example.local" GIT_COMMITTER_NAME="Alex Morgan" GIT_COMMITTER_EMAIL="alex.morgan@example.local" \
GIT_AUTHOR_DATE="2026-11-06T10:00:00+0000" GIT_COMMITTER_DATE="2026-11-06T10:00:00+0000" git revert --no-edit HEAD > /dev/null
cat > samples/replay-axis/src/Axis.cpp <<'EOF'
void Move(int target)
{
	Drive(Clamp(target));
}

void Home()
{
	Drive(0, HomeSpeed());
}
EOF
c "$AM" "2026-11-06T11:00:00+0000" -m "feat(axis): add the home speed"
printf '# Axis\n\nMoves the axis and homes it at its own speed.\n' > samples/replay-axis/README.md
c "$AM" "2026-11-06T12:00:00+0000" -m "docs: describe the home speed"
git branch backup/feature/replay-demo-old HEAD~2

# ---------------------------------------------------------------- the server: origin.git, one commit ahead of what the clone fetched
git init -q --bare -b master "$origin"
git remote add origin "$origin"
git push -q origin --all
git push -q origin --tags
git branch -q -f master "$M~1"   # the local master is one commit behind origin/master (as when the clone has not merged yet)
# The server moves on after the clone's last fetch: one squashed pull request that the clone does not have.
git switch -q -c server-work "$M"
w docs/CHANGELOG.md <<'EOF2'
# Changelog

## Unreleased
- Planner time is logged per move.
EOF2
ca "$PN" "2026-11-19T09:00:00+0000" -m "Merged PR 1176: Log the planner time" -m "* docs(changelog): note the planner time"
git push -q origin server-work:master
git switch -q feature/replay-demo
git branch -q -D server-work
git update-ref refs/remotes/origin/master "$M"   # what the clone knows from its last fetch
git branch -q --set-upstream-to=origin/master master
git branch -q --set-upstream-to=origin/story/1145-axis-limits story/1145-axis-limits
git branch -q --set-upstream-to=origin/story/1114-mine story/1114-mine

# ---------------------------------------------------------------- the working tree: feature/replay-demo, a few uncommitted changes
printf 'notes: check the home speed with the real drive\n' > NOTES.txt
mkdir -p scratch
printf 'x,y\n0,0\n5,10\n' > scratch/trace.csv
if [ "$DEMO_DIRTY" = "tracked" ]; then printf '\nTODO: describe the replay sample.\n' >> README.md; fi

commits=$(git rev-list --all | wc -l | tr -d ' ')
branches=$(git for-each-ref refs/heads | wc -l | tr -d ' ')
echo "demo repo: $commits commits, $branches branches"
