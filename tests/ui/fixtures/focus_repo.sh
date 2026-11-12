#!/bin/bash
# focus_repo.sh <folder>: a repository shaped like the real one, for the focus click scripts.
#   origin/master is one squash commit ("Merged PR 1173") ahead of the local master;
#   story/1114-mine is checked out with 2 own commits; bugfix/1174-empty has none; story/1031-old has 1;
#   30 filler branches. The repository is <folder>/focus-demo.
set -e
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
for index in $(seq 0 29); do git branch -q "story/9${index}-filler" master; done
git branch -q -f master master~1
echo "$repo"
