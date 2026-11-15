#!/bin/bash
# Makes the fixture for tests/ui/replay.rsui: a server repository (origin) and a clone (replay-demo) whose branch
# feature/replay-demo was made before master moved. On master since then: the same patch as the branch's first commit,
# a squashed pull request that holds the branch's fourth commit, and a README change that conflicts with the fifth.
# The branch also has a commit and its revert, and an old local backup branch. Usage: replay_repo.sh <folder>   (the folder is made new)
set -e
# Fixed commit dates: the hashes and dates are the same on every run, so golden screenshots of history stay stable.
export GIT_AUTHOR_DATE="2026-11-01T10:00:00+0100" GIT_COMMITTER_DATE="2026-11-01T10:00:00+0100"
folder="$1"
[ -n "$folder" ] || { echo "usage: replay_repo.sh <folder>" >&2; exit 2; }
rm -rf "$folder"
mkdir -p "$folder/origin"
cd "$folder/origin"
git init -q -b master
git config user.name "Fixture"
git config user.email "fixture@example.com"
mkdir -p src generated
printf 'void Move(int target)\n{\n\tDrive(target);\n}\n\nvoid Home()\n{\n\tDrive(0);\n}\n' > src/Axis.cpp
printf '#pragma once\nvoid Move(int target);\nvoid Home();\n' > src/Axis.h
printf '#define AXIS_ID 1\n' > generated/Ids.h
printf '# Axis\n\nMoves the axis.\n' > README.md
git add . && git commit -q -m "chore: start"

cd "$folder"
git clone -q origin replay-demo
cd replay-demo
git config user.name "Fixture"
git config user.email "fixture@example.com"
git checkout -q -b feature/replay-demo
sed -i 's/\tDrive(target);/\tDrive(Clamp(target));/' src/Axis.cpp && git commit -qam "feat(axis): clamp the move target"
printf '#pragma once\nvoid Move(int target);\nvoid Home();\nvoid Trace();\n' > src/Axis.h && git commit -qam "chore(debug): add a trace line"
git revert --no-edit HEAD > /dev/null
sed -i 's/\tDrive(0);/\tDrive(0, HomeSpeed());/' src/Axis.cpp && git commit -qam "feat(axis): add the home speed"
printf '# Axis\n\nMoves the axis and homes it at its own speed.\n' > README.md && git commit -qam "docs: describe the home speed"
git branch backup/feature/replay-demo-old HEAD~2   # an old backup, for the Git place's Branches page

# master moves on the server.
cd "$folder/origin"
sed -i 's/\tDrive(target);/\tDrive(Clamp(target));/' src/Axis.cpp && git commit -qam "fix(axis): clamp targets (picked from the branch)"
sed -i 's/\tDrive(0);/\tDrive(0, HomeSpeed());/' src/Axis.cpp
printf '#define AXIS_ID 1\n#define AXIS_LIMIT 2\n' > generated/Ids.h
git commit -qam "Merged PR 12: home speed and limits" -m "* feat(axis): add the home speed
* feat(axis): add the limits"
printf '# Axis\n\nMoves the axis within its limits.\n' > README.md && git commit -qam "docs: describe the limits"
echo "fixture ready: $folder/replay-demo on feature/replay-demo"
