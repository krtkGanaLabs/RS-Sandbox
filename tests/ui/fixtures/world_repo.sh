#!/bin/bash
# world_repo.sh <folder> [source folder]: the demo repository with history, for the world click scripts and the demos.
# Code base: the files listed in world_files.txt, copied from the source folder (default <folder>/llama.cpp) with their folders.
# <folder>/origin.git is the bare server, <folder>/world-demo the clone:
#   story/2101-retrigger checked out with 3 own commits; story/2102-valve-cmd conflicts with master in demo/Valve.cpp;
#   bugfix/2103-empty has no own commit; story/2104-shortest-path and feature/2105-timing-log have one or two;
#   origin/master is one squash commit ("Merged PR 2100") ahead of the local master.
# Deliberate slips, each marked with a "// demo: <rule>" comment: 2 naming (+1 on story/2110), 1 unlocked thread lambda, 1 thread never joined,
# 1 guidelines rule (raw new/delete).
# Bigger world: the invented machine code base of world_src/ (6 modules + tests, made by gen_world_src.py) lands in src/ with
# ~25 commits by Alex Morgan, Sam Lee and Robin Chen over 60 days (fixed dates, so the hashes are the same on every run);
# bugfix/2108-log-rotation is squashed into master as "Merged PR 2108"; story/2106-sensor-debounce and feature/2107-config-reload
# are the new open branches. story/2110-soft-limit (Sam Lee, 4 commits, 14-16 Nov) adds soft limits to the axis controller: read from
# the config, refuse a move past a limit, a test for the edge case, and the fix that compares after the backlash offset; one more
# "// demo: naming" slip (a one-letter name) in it. The recorded Azure DevOps replies of PRs 2106-2108 and 2110 are in world_ado (gen_world_ado.py).
set -euo pipefail
folder="${1:-}"
[ -n "$folder" ] || { echo "usage: world_repo.sh <folder> [source folder]" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$folder"; folder="$(cd "$folder" && pwd)"
source="${2:-$folder/llama.cpp}"
[ -d "$source" ] || { echo "source folder not found: $source" >&2; exit 2; }
# commit <who> <date> <git commit arguments>: fixed author, committer and date, so the history is the same on every run.
commit()
{
  local who="$1" date="$2" name email
  shift 2
  case "$who" in
    alex) name="Alex Morgan"; email="alex.morgan@example.com";;
    sam) name="Sam Lee"; email="sam.lee@example.com";;
    robin) name="Robin Chen"; email="robin.chen@example.com";;
    *) echo "unknown author $who" >&2; return 2;;
  esac
  GIT_AUTHOR_NAME="$name" GIT_AUTHOR_EMAIL="$email" GIT_AUTHOR_DATE="$date" \
  GIT_COMMITTER_NAME="$name" GIT_COMMITTER_EMAIL="$email" GIT_COMMITTER_DATE="$date" git commit -q "$@"
}
# add_module <module> <class>...: copies the header and source of the classes from world_src into src/<module>.
add_module()
{
  local module="$1" name
  shift
  mkdir -p "src/$module"
  for name in "$@"; do cp "$here/world_src/$module/$name".* "src/$module/"; done
  git add "src/$module"
}
origin="$folder/origin.git"; repo="$folder/world-demo"; work="$folder/.world-work"
rm -rf "$origin" "$repo" "$work"
git init -q --bare -b master "$origin"
mkdir -p "$work"; cd "$work"
git init -q -b master
git config user.name "Fixture"; git config user.email "fixture@example.com"
# No line-ending conversion anywhere (a Windows git defaults to core.autocrlf=true, which makes the checkout CRLF and every file "uncommitted"):
# the repository's own settings and info/attributes win over the user's global ones, and nothing is added to the history.
git config core.autocrlf false; git config core.safecrlf false
printf '* -text\n' > .git/info/attributes
while read -r file; do
  [ -f "$source/$file" ] || continue
  mkdir -p "$(dirname "$file")"; cp "$source/$file" "$file"
done < "$here/world_files.txt"
mkdir -p demo
printf '#pragma once\nvoid Move(int target);\nvoid Home();\n' > demo/Axis.h
printf '#include "Axis.h"\n\nvoid Move(int target)\n{\n\tDrive(target);\n}\n\nvoid Home()\n{\n\tDrive(0);\n}\n' > demo/Axis.cpp
printf '#pragma once\nvoid OpenValve(int id);\n' > demo/Valve.h
printf '#include "Valve.h"\n\nvoid OpenValve(int id)\n{\n\tSendCommand(id, "open");\n}\n' > demo/Valve.cpp
printf '#pragma once\nint ShortestPath(int from, int to);\n' > demo/Path.h
printf '#include "Path.h"\n\nint ShortestPath(int from, int to)\n{\n\treturn from < to ? to - from : from - to;\n}\n' > demo/Path.cpp
printf '# World demo\n\nA code base with the demo story branches.\n' > README.md
git add . && commit alex "2026-09-14T09:00:00+02:00" -m "chore: import the code base"
printf '#pragma once\nvoid Log(const char* text);\n' > demo/Log.h
git add . && commit sam "2026-09-15T10:20:00+02:00" -m "feat(log): add the log header"

# The machine code base: modules one after the other.
add_module common Logger Config
commit sam "2026-09-17T11:05:00+02:00" -m "feat(common): add the logger and the config"
add_module common WorkQueue Timer Units
commit robin "2026-09-21T14:30:00+02:00" -m "feat(common): add work queue, timer and units"
add_module motion Limits Profile
commit alex "2026-09-25T09:45:00+02:00" -m "feat(motion): add limits and the speed profile"
add_module motion AxisController
commit alex "2026-09-29T16:10:00+02:00" -m "feat(motion): add the axis controller"
add_module motion Homing MultiAxis
commit sam "2026-10-02T13:25:00+02:00" -m "feat(motion): add homing and the axis group"
sed -i 's/mCruiseSpeed = 40.0/mCruiseSpeed = 30.0/' src/motion/Profile.h
commit alex "2026-10-05T08:50:00+02:00" -a -m "fix(motion): lower the default cruise speed"
add_module io DigitalOutput Sensor
commit robin "2026-10-07T10:15:00+02:00" -m "feat(io): add digital output and sensor"
add_module io ValveDriver ValveCommand
commit robin "2026-10-09T15:40:00+02:00" -m "feat(io): add the valve driver and its commands"
add_module io Gripper
commit sam "2026-10-12T11:55:00+02:00" -m "feat(io): add the vacuum gripper"
add_module process StepResult Step Recipe
commit alex "2026-10-14T09:30:00+02:00" -m "feat(process): add steps and recipes"
add_module process ProcessFlow CycleRunner
commit alex "2026-10-16T14:05:00+02:00" -m "feat(process): add the process flow and the cycle runner"
add_module planning Grid Route Collision
commit sam "2026-10-19T10:35:00+02:00" -m "feat(planning): add grid, route and collision checks"
add_module planning PathPlanner
commit sam "2026-10-21T16:20:00+02:00" -m "feat(planning): add the path planner"
add_module ui StatusPanel AxisPanel FlowPanel
commit robin "2026-10-23T13:10:00+02:00" -m "feat(ui): add the status, axis and flow panels"
mkdir -p src/tests
cp "$here/world_src/tests/motion_test.cpp" "$here/world_src/tests/process_test.cpp" src/tests/
git add src/tests
commit alex "2026-10-26T09:20:00+02:00" -m "test(motion): add tests for motion and process"
cp "$here/world_src/tests/io_test.cpp" "$here/world_src/tests/planning_test.cpp" "$here/world_src/tests/common_test.cpp" src/tests/
git add src/tests
commit robin "2026-10-28T15:50:00+02:00" -m "test(io): add tests for io, planning and common"
cp "$here/world_src/CMakeLists.txt" src/CMakeLists.txt
git add src/CMakeLists.txt
commit sam "2026-10-29T11:00:00+02:00" -m "chore(build): one CMake target per module"
sed -i 's/mDebounce = 0.02/mDebounce = 0.01/' src/io/Sensor.h
commit robin "2026-10-30T10:05:00+01:00" -a -m "fix(io): shorter default debounce"
sed -i 's/mTimeout = 10.0/mTimeout = 15.0/' src/motion/Homing.h
commit alex "2026-10-31T14:45:00+01:00" -a -m "fix(motion): give the homing more time"

printf '\nModules under src/: common, motion, process, io, planning, ui and tests; one CMake target per module.\n' >> README.md
commit alex "2026-11-01T09:00:00+01:00" -am "docs: list the modules in the readme"
sed -i 's/"no axis"/"no axis selected"/' src/ui/AxisPanel.cpp
commit robin "2026-11-01T13:30:00+01:00" -am "fix(ui): clearer title without an axis"
sed -i 's/mClearance = 1.0/mClearance = 0.5/' src/planning/Collision.h
commit sam "2026-11-02T10:10:00+01:00" -am "fix(planning): smaller default clearance"
printf '\nTEST(Grid, BlockedCellIsNotFree)\n{\n\tGrid grid;\n\tgrid.Resize(2, 2);\n\tgrid.Block(1, 1);\n\tEXPECT_FALSE(grid.IsFree(1, 1));\n\tEXPECT_TRUE(grid.IsFree(0, 0));\n}\n' >> src/tests/planning_test.cpp
commit sam "2026-11-02T14:00:00+01:00" -am "test(planning): blocked cells are not free"
sed -i 's/mTimeout = 2.0/mTimeout = 3.0/' src/io/ValveCommand.h
commit robin "2026-11-02T16:25:00+01:00" -am "fix(io): wait longer for the closed sensor"

# bugfix/2108-log-rotation: merged into master as a squash commit, the branch stays on the server.
git switch -q -c bugfix/2108-log-rotation master
sed -i 's|^\tint mLevel = 1;|&\n\tstd::size_t mMaxLines = 1000;|; s|^\tvoid SetLevel(int level);|\t// The oldest lines are dropped above this size.\n\tvoid SetMaxLines(std::size_t maxLines);\n&|' src/common/Logger.h
sed -i 's|^\tmLines.push_back(text);|&\n\tif (mLines.size() > mMaxLines)\n\t\tmLines.erase(mLines.begin());|' src/common/Logger.cpp
sed -i '$d' src/common/Logger.cpp
printf '\n// Limits the number of stored lines.\nvoid Logger::SetMaxLines(std::size_t maxLines)\n{\n\tmMaxLines = maxLines;\n}\n}\n' >> src/common/Logger.cpp
commit robin "2026-11-03T09:40:00+01:00" -a -m "fix(common): rotate the log by size"
printf '\nTEST(Logger, DropsTheOldestLines)\n{\n\tLogger log;\n\tlog.SetMaxLines(2);\n\tlog.Info("one");\n\tlog.Info("two");\n\tlog.Info("three");\n\tEXPECT_EQ(log.Count(), 2u);\n}\n' >> src/tests/common_test.cpp
sed -i 's|^#include "../common/Config.h"|#include "../common/Logger.h"\n&|' src/tests/common_test.cpp
commit robin "2026-11-04T10:30:00+01:00" -a -m "test(common): the log keeps its size limit"
git switch -q master
git merge -q --squash bugfix/2108-log-rotation
commit robin "2026-11-05T12:00:00+01:00" -m "Merged PR 2108: rotate the log by size" -m "* fix(common): rotate the log by size
* test(common): the log keeps its size limit"
git remote add origin "$origin"
git push -q origin master
git branch -q base-old master

# Branches that start before the pull request.
git switch -q -c story/2102-valve-cmd master
sed -i 's/SendCommand(id, "open");/SendCommand(id, "open-fast");/' demo/Valve.cpp
commit sam "2026-11-06T09:10:00+01:00" -am "feat(valve): send the fast open command"
git switch -q -c story/2104-shortest-path master
printf 'int Cost(int a, int b);\n' >> demo/Path.h
printf '\nint Cost(int a, int b)\n{\n\treturn ShortestPath(a, b) * 2;\n}\n' >> demo/Path.cpp
git add . && commit sam "2026-11-06T14:20:00+01:00" -m "feat(path): add the path cost"
printf '#include <thread>\n#include "Path.h"\n\nvoid StartSearch()\n{\n\tstd::thread search([] { ShortestPath(0, 9); }); // demo: thread never joined\n}\n' > demo/Search.cpp
git add . && commit sam "2026-11-07T10:00:00+01:00" -m "feat(path): search in a thread"
git switch -q -c feature/2105-timing-log master
printf '#include "Log.h"\n#include <chrono>\n\nvoid LogTiming(const char* name)\n{\n\tchar* text = new char[64]; // demo: guidelines, no raw new/delete\n\tLog(text);\n\tdelete[] text;\n}\n' > demo/Timing.cpp
git add . && commit robin "2026-11-07T15:30:00+01:00" -m "feat(log): log the timing"
git branch -q bugfix/2103-empty master

# The server's master moves: a squashed pull request.
git switch -q master
sed -i 's/SendCommand(id, "open");/SendCommand(id, "open-checked");/' demo/Valve.cpp
printf 'void Retrigger(int target);\n' >> demo/Axis.h
commit sam "2026-11-09T16:00:00+01:00" -am "Merged PR 2100: valve check and retrigger header" -m "* feat(valve): check before opening
* feat(axis): declare Retrigger"
git push -q origin master

# My story branch, on top of the new master, with 3 own commits.
git switch -q -c story/2101-retrigger master
printf '\nvoid Retrigger(int target)\n{\n\tint last_target = target; // demo: naming, locals are camelCase\n\tDrive(last_target);\n}\n' >> demo/Axis.cpp
commit alex "2026-11-10T08:05:00+01:00" -am "feat(axis): retrigger the move"
printf '#include <thread>\n#include "Axis.h"\n\nstruct Watcher\n{\n\tint mCount = 0;\n\tvoid Start()\n\t{\n\t\tstd::thread worker([this] { mCount++; }); // demo: thread lambda touches members without a lock\n\t\tworker.join();\n\t}\n};\n' > demo/Watcher.cpp
git add . && commit alex "2026-11-10T11:40:00+01:00" -m "feat(axis): watch the retrigger"
printf '#pragma once\nstruct retrigger_state { int Count; }; // demo: naming, types are PascalCase\n' > demo/RetriggerState.h
git add . && commit alex "2026-11-11T09:25:00+01:00" -m "test(axis): retrigger state"
# The two newer open branches, on top of the new master.
git switch -q -c story/2106-sensor-debounce master
sed -i 's|^\tdouble mDebounce = 0.01;|&\n\tint mFlickerCount = 0;|; s|^\tdouble Debounce() const;|&\n\t// How many raw changes came too fast and were ignored.\n\tint FlickerCount() const;|' src/io/Sensor.h
commit sam "2026-11-12T09:35:00+01:00" -am "feat(io): count the sensor flicker"
sed -i 's|^\tmRaw = raw;|\tif (!mChanged.Expired(mDebounce))\n\t\t++mFlickerCount;\n&|' src/io/Sensor.cpp
sed -i '$d' src/io/Sensor.cpp
printf '\n// Raw changes that came before the debounce time was over.\nint Sensor::FlickerCount() const\n{\n\treturn mFlickerCount;\n}\n}\n' >> src/io/Sensor.cpp
commit sam "2026-11-12T13:50:00+01:00" -am "feat(io): debounce the part-present sensor"
git switch -q -c feature/2107-config-reload master
sed -i 's|^#include <string>|&\n#include <vector>|; s|^\tbool Parse(const std::string& line);|&\n\t// Replaces all values; the old ones stay when a line is broken.\n\tbool Reload(const std::vector<std::string>\& lines);|' src/common/Config.h
sed -i '$d' src/common/Config.cpp
printf '\n// Replaces all values; the old ones stay when a line is broken.\nbool Config::Reload(const std::vector<std::string>& lines)\n{\n\tConfig fresh;\n\tfor (const std::string& line : lines)\n\t{\n\t\tif (!fresh.Parse(line))\n\t\t\treturn false;\n\t}\n\tmValues = fresh.mValues;\n\treturn true;\n}\n}\n' >> src/common/Config.cpp
commit alex "2026-11-13T08:40:00+01:00" -am "feat(common): reload the config"
printf '\nTEST(Config, ReloadKeepsTheOldValuesOnABrokenLine)\n{\n\tConfig config;\n\tconfig.Parse("speed=1");\n\tEXPECT_FALSE(config.Reload({ "speed=2", "broken" }));\n\tEXPECT_DOUBLE_EQ(config.GetNumber("speed", 0.0), 1.0);\n}\n' >> src/tests/common_test.cpp
commit alex "2026-11-13T09:15:00+01:00" -am "test(common): reload with a broken line"
# story/2110-soft-limit: Sam Lee, 4 commits on the invented axis module (the test of the third commit catches the edge case the fourth fixes).
git switch -q -c story/2110-soft-limit master
sed -i 's|^#include "../common/Logger.h"|&\n#include "../common/Config.h"|; s|^\tvoid Configure(const std::string& name, const Limits& limits, Logger\* log);|&\n\t// Reads <name>.softMin, <name>.softMax and <name>.backlash from the config.\n\tvoid ReadSoftLimits(const Config\& config);|; s|^\tLimits mLimits;|\tdouble mSoftMinimum = -100.0;\n\tdouble mSoftMaximum = 100.0;\n\tdouble mBacklash = 0.0;\n&|' src/motion/AxisController.h
sed -i '$d' src/motion/AxisController.cpp
printf '\n// Reads <name>.softMin, <name>.softMax and <name>.backlash from the config.\nvoid AxisController::ReadSoftLimits(const Config& config)\n{\n\tmSoftMinimum = config.GetNumber(mName + ".softMin", mSoftMinimum);\n\tmSoftMaximum = config.GetNumber(mName + ".softMax", mSoftMaximum);\n\tmBacklash = config.GetNumber(mName + ".backlash", 0.0);\n}\n}\n' >> src/motion/AxisController.cpp
commit sam "2026-11-14T09:05:00+01:00" -am "feat(axis): read soft limits from the axis config"
sed -i 's|^\tbool MoveTo(double target);|&\n\t// True when a move to the target would end past a soft limit.\n\tbool IsPastSoftLimit(double target) const;|' src/motion/AxisController.h
sed -i 's|^\tmTarget = target;|\tif (IsPastSoftLimit(target))\n\t{\n\t\tif (mLog)\n\t\t\tmLog->Error(mName + ": move to " + std::to_string(target) + " refused, past the soft limit");\n\t\treturn false;\n\t}\n&|' src/motion/AxisController.cpp
sed -i '$d' src/motion/AxisController.cpp
printf '\n// True when a move to the target would end past a soft limit.\nbool AxisController::IsPastSoftLimit(double target) const\n{\n\tconst double l = mSoftMaximum; // demo: naming, no one-letter names\n\treturn (target < mSoftMinimum || target > l);\n}\n}\n' >> src/motion/AxisController.cpp
commit sam "2026-11-14T11:20:00+01:00" -am "feat(axis): refuse a move that ends past a soft limit"
printf '\nTEST(AxisController, RefusesAMovePastTheSoftLimit)\n{\n\tConfig config;\n\tconfig.Parse("x.softMax=90");\n\tAxisController axis;\n\taxis.Configure("x", Limits(), nullptr);\n\taxis.ReadSoftLimits(config);\n\taxis.SetHomed(true);\n\tEXPECT_FALSE(axis.MoveTo(95.0));\n\tEXPECT_TRUE(axis.MoveTo(90.0));\n}\n\nTEST(AxisController, SoftLimitCountsTheBacklashOffset)\n{\n\tConfig config;\n\tconfig.Parse("x.softMax=90");\n\tconfig.Parse("x.backlash=0.5");\n\tAxisController axis;\n\taxis.Configure("x", Limits(), nullptr);\n\taxis.ReadSoftLimits(config);\n\taxis.SetHomed(true);\n\tEXPECT_FALSE(axis.MoveTo(89.8));\n\tEXPECT_TRUE(axis.MoveTo(89.5));\n}\n' >> src/tests/motion_test.cpp
commit sam "2026-11-14T15:10:00+01:00" -am "test(axis): soft limit refusal and the exact edge"
sed -i 's|^\treturn (target < mSoftMinimum \|\| target > l);|\tconst double end = target + mBacklash;\n\treturn (end < mSoftMinimum \|\| end > l);|' src/motion/AxisController.cpp
commit sam "2026-11-16T09:40:00+01:00" -am "fix(axis): compare the limit after the backlash offset"
for branch in story/2101-retrigger story/2102-valve-cmd story/2104-shortest-path feature/2105-timing-log bugfix/2103-empty story/2106-sensor-debounce feature/2107-config-reload bugfix/2108-log-rotation story/2110-soft-limit; do git push -q origin "$branch"; done
git branch -q -D base-old

cd "$folder"
git -c core.autocrlf=false clone -q "$origin" world-demo
cd world-demo
git config core.autocrlf false; git config core.safecrlf false
printf '* -text\n' > .git/info/attributes
git config user.name "Alex Morgan"; git config user.email "alex.morgan@example.com"
for branch in story/2102-valve-cmd story/2104-shortest-path feature/2105-timing-log bugfix/2103-empty story/2106-sensor-debounce feature/2107-config-reload bugfix/2108-log-rotation story/2110-soft-limit; do git branch -q "$branch" "origin/$branch"; done
git switch -q -c story/2101-retrigger origin/story/2101-retrigger
git branch -q -f master origin/master~1
git branch -q --set-upstream-to=origin/master master
# A seeded defect for analysis.rsui, kept out of git and the index so nothing else changes.
mkdir -p analysis-seed && cp "$here/seed/SeededNullRead.cpp" analysis-seed/
echo "analysis-seed/" >> .git/info/exclude
rm -rf "$work"
echo "$repo"
