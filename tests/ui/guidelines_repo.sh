#!/bin/bash
# Makes the invented repository guidelines.rsui runs on: a team rules file with code rules, pull request rules and three
# guideline cards, a main branch and a feature branch whose commit breaks the commit format.
#   bash tests/ui/guidelines_repo.sh <empty folder>
set -e
repo="$1"
[ -n "$repo" ] || { echo "usage: guidelines_repo.sh <folder>"; exit 2; }
rm -rf "$repo"
mkdir -p "$repo/src" "$repo/.redsquirrel"
cd "$repo"
git init -q -b main
git config user.name "Example"
git config user.email "example@example.invalid"
cat > .redsquirrel/rules.json <<'EOF'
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
cat > src/Axis.cpp <<'EOF'
#include <cstring>

void Copy(char* target, const char* from)
{
	strcpy(target, from);
}
EOF
git add .
git commit -q -m "chore(repo): start the example axis"
git checkout -q -b feature/soft-limit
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
git commit -q -am "add a soft limit"
echo "$repo"
