#!/bin/bash
# focus_repo.sh <folder>: a repository shaped like the real one, for the focus click scripts.
#   origin/master is one squash commit ("Merged PR 1173") ahead of the local master;
#   story/1114-mine is checked out with 2 own commits; bugfix/1174-empty has none; story/1031-old has 1;
#   30 filler branches. The repository is <folder>/focus-demo.
set -e
# For a click run (the queue: target folder "<id>-<script>/fx" or RS_UI_SCRIPT set; the Nightly check: "fixtures/<script>") the demo repository replaces this fixture, under the same
# folder name focus-demo: one repository for almost every click script. The unit tests (review eval, review jobs) keep the small one below.
# The script of a click run, when the caller says or shows it; "# fixture: small" in its header keeps the small repository below
# (prreview: the seeded review findings of tests/eval/reviews.json are lines of the small repository).
script="${RS_UI_SCRIPT:-$(basename "$(dirname "$1")" | sed 's/^.*[0-9]-//')}"
if [ "$(basename "$(dirname "$1")")" = fixtures ]; then script="$(basename "$1")"; fi
file="$(dirname "$0")/../$script.rsui"
small=no; if [ -f "$file" ] && grep -q '^# fixture: small' "$file"; then small=yes; fi
# "# fixture: golden" in its header: the golden (Ruckig) repository of tests/eval/golden instead of the demo one, for a click run
# (same focus-demo / origin.git layout, its recorded Azure DevOps replies in golden_ado beside them).
if [ "$small" = no ] && [ -f "$file" ] && grep -q '^# fixture: golden' "$file" && { [ -n "$RS_UI_SCRIPT" ] || [ "$(basename "$1")" = fx ] || [ "$(basename "$(dirname "$1")")" = fixtures ]; }; then
  exec bash "$(dirname "$0")/../../eval/golden/golden_ui_repo.sh" "$1"
fi
if [ "$small" = no ] && [ -f "$(dirname "$0")/demo_repo.sh" ] && { [ -n "$RS_UI_SCRIPT" ] || [ "$(basename "$1")" = fx ] || [ "$(basename "$(dirname "$1")")" = fixtures ]; }; then
  # Made once per version of demo_repo.sh and unpacked for every run after that (Git Bash on Windows needs over half a minute
  # to make it, the hashes are the same every time): <run root>/demo-repo-cache/<hash>.tar beside the run folders.
  cache="$(dirname "$(dirname "$1")")/demo-repo-cache"
  mkdir -p "$cache" "$1"; cache="$(cd "$cache" && pwd)"   # /d/... not D:/...: tar reads a colon as a host name
  key="$(git hash-object "$(dirname "$0")/demo_repo.sh" | cut -c1-12)${DEMO_DIRTY:+-$DEMO_DIRTY}"
  if [ ! -f "$cache/$key.tar" ]; then
    rm -rf "$cache/build"; mkdir -p "$cache/build"
    bash "$(dirname "$0")/demo_repo.sh" "$cache/build"
    (cd "$cache/build" && tar --force-local -cf "../$key.part" focus-demo origin.git)
    mv "$cache/$key.part" "$cache/$key.tar"
    rm -rf "$cache/build"
  fi
  rm -rf "$1/focus-demo" "$1/origin.git"
  (cd "$1" && tar --force-local -xf "$cache/$key.tar")
  git -C "$1/focus-demo" remote set-url origin "$(cd "$1" && pwd)/origin.git"
  echo "demo repo: unpacked $key"
  # A script that works on another branch than feature/replay-demo says so in its header ("# fixture: branch <name>"). The queue
  # names the script in RS_UI_SCRIPT or runs it in a folder "<id>-<script>/fx"; the branch is checked out before the index is made.
  if [ -f "$file" ]; then
    branch="$(sed -n 's/^# fixture: branch \([^ \r]*\).*$/\1/p' "$file" | head -1)"
    if [ -n "$branch" ]; then git -C "$1/focus-demo" switch -q "$branch"; echo "demo repo: on $branch for $script"; fi
    # "# fixture: clean" takes the untracked files away (a script that moves the checked-out branch needs a clean working copy).
    if grep -q '^# fixture: clean' "$file"; then git -C "$1/focus-demo" clean -fdq; echo "demo repo: clean working copy for $script"; fi
  fi
  exit 0
fi
folder="$1"
[ -n "$folder" ] || { echo "usage: focus_repo.sh <folder>" >&2; exit 2; }
repo="$folder/focus-demo"
rm -rf "$repo"; mkdir -p "$repo/src" "$repo/tests"; cd "$repo"
git init -q -b master
git config user.name "Fixture"; git config user.email "fixture@example.com"
printf 'void Move(int target)\n{\n}\n' > src/Axis.cpp
git add . && git commit -q -m "chore: start"
git switch -q -c story/1031-old
printf 'int Old()\n{\n\treturn 1;\n}\n' > src/Old.cpp
git add . && git commit -q -m "feat(old): add Old"
git switch -q master
printf 'void Calc()\n{\n\tErase();\n}\n' > src/Calc.cpp
git add . && git commit -q -m "Merged PR 1173: Remove Erase button"
git update-ref refs/remotes/origin/master HEAD
git branch -q bugfix/1174-empty origin/master
git switch -q -c story/1114-mine origin/master
printf 'void Move(int target)\n{\n\tRetrigger(target);\n}\n' > src/Axis.cpp
git commit -q -am "feat(axis): retrigger"
printf 'TEST(Axis, Retrigger) {}\n' > tests/AxisTests.cpp
git add . && git commit -q -m "test(axis): retrigger"
# Review branches for tests/ui/prreview.rsui and tests/eval/reviews.json: seeded slips (each marked "// demo: <rule>") on NEW branches off
# origin/master, with fixed dates so the hashes are the same on every run. Nothing above changes; story/1114-mine is checked out again after.
review_commit()
{
  GIT_AUTHOR_DATE="$1" GIT_COMMITTER_DATE="$1" git commit -q "${@:2}"
}
git switch -q -c story/2201-retrigger-review origin/master
printf '\nvoid Retrigger(int target)\n{\n\tint last_target = target; // demo: h-naming-local, locals are camelCase\n\tDrive(last_target);\n}\n' >> src/Axis.cpp
review_commit "2026-11-10T08:05:00+01:00" -am "feat(axis): retrigger the move"
printf '#include <thread>\n#include "Axis.h"\n\nstruct Watcher\n{\n\tint mCount = 0;\n\tvoid Start()\n\t{\n\t\tstd::thread worker([this] { mCount++; }); // demo: thread-unlocked-member, no lock\n\t\tworker.join();\n\t}\n};\n' > src/Watcher.cpp
git add . && review_commit "2026-11-10T11:40:00+01:00" -m "feat(axis): watch the retrigger"
printf '#pragma once\nstruct retrigger_state { int Count; }; // demo: naming-class, types are PascalCase\n' > src/RetriggerState.h
git add . && review_commit "2026-11-11T09:25:00+01:00" -m "feat(axis): retrigger state"
git switch -q -c story/2202-search-thread origin/master
printf '#include <thread>\n#include "Path.h"\n\nvoid StartSearch()\n{\n\tstd::thread search([] { ShortestPath(0, 9); }); // demo: thread-never-joined\n}\n' > src/Search.cpp
printf 'int Cost(int from, int to)\n{\n\treturn (to - from) * 2;   // no test calls Cost: allowed h-no-test\n}\n' > src/Path.cpp
git add . && review_commit "2026-11-11T10:00:00+01:00" -m "feat(path): search in a thread"
git switch -q -c story/2203-timing-log origin/master
printf '#include "Log.h"\n#include <chrono>\n\nvoid LogTiming(const char* name)\n{\n\tchar* text = new char[64]; // demo: h-raw-new, guidelines: no raw new/delete\n\tLog(text);\n\tdelete[] text;\n}\n' > src/Timing.cpp
git add . && review_commit "2026-11-11T15:30:00+01:00" -m "feat(log): log the timing"
git switch -q -c story/2204-calc-twice origin/master
printf '\nint Twice(int value)\n{\n\treturn (value * 2);\n}\n' >> src/Calc.cpp
mkdir -p tests
printf '#include "Calc.h"\n\nTEST(Calc, TwiceDoublesTheValue) { EXPECT_EQ(Twice(2), 4); }\n' > tests/CalcTests.cpp
git add . && review_commit "2026-11-12T09:00:00+01:00" -m "feat(calc): add Twice with its test"
git switch -q -c story/2205-calc-comment origin/master
printf '// Shows the display and clears it.\n' | cat - src/Calc.cpp > src/Calc.tmp && mv src/Calc.tmp src/Calc.cpp
review_commit "2026-11-12T13:00:00+01:00" -am "docs(calc): describe Calc"
git switch -q story/1114-mine
for index in $(seq 0 29); do git branch -q "story/9${index}-filler" master; done
git branch -q -f master master~1
echo "$repo"
