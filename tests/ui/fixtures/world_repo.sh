#!/bin/bash
# world_repo.sh <folder> [source folder]: the demo repository with history, for the world click scripts and the demos.
# Code base: the files listed in world_files.txt, copied from the source folder (default <folder>/llama.cpp) with their folders.
# <folder>/origin.git is the bare server, <folder>/world-demo the clone:
#   story/2101-retrigger checked out with 3 own commits; story/2102-valve-cmd conflicts with master in demo/Valve.cpp;
#   bugfix/2103-empty has no own commit; story/2104-shortest-path and feature/2105-timing-log have one or two;
#   origin/master is one squash commit ("Merged PR 2100") ahead of the local master.
# Deliberate slips, each marked with a "// demo: <rule>" comment: 2 naming, 1 unlocked thread lambda, 1 thread never joined,
# 1 guidelines rule (raw new/delete).
set -e
folder="$1"
[ -n "$folder" ] || { echo "usage: world_repo.sh <folder> [source folder]" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"
mkdir -p "$folder"; folder="$(cd "$folder" && pwd)"
source="${2:-$folder/llama.cpp}"
[ -d "$source" ] || { echo "source folder not found: $source" >&2; exit 2; }
origin="$folder/origin.git"; repo="$folder/world-demo"; work="$folder/.world-work"
rm -rf "$origin" "$repo" "$work"
git init -q --bare -b master "$origin"
mkdir -p "$work"; cd "$work"
git init -q -b master
git config user.name "Fixture"; git config user.email "fixture@example.com"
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
git add . && git commit -q -m "chore: import the code base"
printf '#pragma once\nvoid Log(const char* text);\n' > demo/Log.h
git add . && git commit -q -m "feat(log): add the log header"
git remote add origin "$origin"
git push -q origin master
git branch -q base-old master

# Branches that start before the pull request.
git switch -q -c story/2102-valve-cmd master
sed -i 's/SendCommand(id, "open");/SendCommand(id, "open-fast");/' demo/Valve.cpp
git commit -q -am "feat(valve): send the fast open command"
git switch -q -c story/2104-shortest-path master
printf 'int Cost(int a, int b);\n' >> demo/Path.h
printf '\nint Cost(int a, int b)\n{\n\treturn ShortestPath(a, b) * 2;\n}\n' >> demo/Path.cpp
git add . && git commit -q -m "feat(path): add the path cost"
printf '#include <thread>\n#include "Path.h"\n\nvoid StartSearch()\n{\n\tstd::thread search([] { ShortestPath(0, 9); }); // demo: thread never joined\n}\n' > demo/Search.cpp
git add . && git commit -q -m "feat(path): search in a thread"
git switch -q -c feature/2105-timing-log master
printf '#include "Log.h"\n#include <chrono>\n\nvoid LogTiming(const char* name)\n{\n\tchar* text = new char[64]; // demo: guidelines, no raw new/delete\n\tLog(text);\n\tdelete[] text;\n}\n' > demo/Timing.cpp
git add . && git commit -q -m "feat(log): log the timing"
git branch -q bugfix/2103-empty master

# The server's master moves: a squashed pull request.
git switch -q master
sed -i 's/SendCommand(id, "open");/SendCommand(id, "open-checked");/' demo/Valve.cpp
printf 'void Retrigger(int target);\n' >> demo/Axis.h
git commit -q -am "Merged PR 2100: valve check and retrigger header" -m "* feat(valve): check before opening
* feat(axis): declare Retrigger"
git push -q origin master

# My story branch, on top of the new master, with 3 own commits.
git switch -q -c story/2101-retrigger master
printf '\nvoid Retrigger(int target)\n{\n\tint last_target = target; // demo: naming, locals are camelCase\n\tDrive(last_target);\n}\n' >> demo/Axis.cpp
git commit -q -am "feat(axis): retrigger the move"
printf '#include <thread>\n#include "Axis.h"\n\nstruct Watcher\n{\n\tint mCount = 0;\n\tvoid Start()\n\t{\n\t\tstd::thread worker([this] { mCount++; }); // demo: thread lambda touches members without a lock\n\t\tworker.join();\n\t}\n};\n' > demo/Watcher.cpp
git add . && git commit -q -m "feat(axis): watch the retrigger"
printf '#pragma once\nstruct retrigger_state { int Count; }; // demo: naming, types are PascalCase\n' > demo/RetriggerState.h
git add . && git commit -q -m "test(axis): retrigger state"
for branch in story/2101-retrigger story/2102-valve-cmd story/2104-shortest-path feature/2105-timing-log bugfix/2103-empty; do git push -q origin "$branch"; done
git branch -q -D base-old

cd "$folder"
git clone -q "$origin" world-demo
cd world-demo
git config user.name "Fixture"; git config user.email "fixture@example.com"
for branch in story/2102-valve-cmd story/2104-shortest-path feature/2105-timing-log bugfix/2103-empty; do git branch -q "$branch" "origin/$branch"; done
git switch -q -c story/2101-retrigger origin/story/2101-retrigger
git branch -q -f master origin/master~1
git branch -q --set-upstream-to=origin/master master
# A seeded defect for analysis.rsui, kept out of git and the index so nothing else changes.
mkdir -p analysis-seed && cp "$here/seed/SeededNullRead.cpp" analysis-seed/
echo "analysis-seed/" >> .git/info/exclude
rm -rf "$work"
echo "$repo"
