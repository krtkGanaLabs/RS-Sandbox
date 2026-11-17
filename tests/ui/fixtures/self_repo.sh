#!/bin/bash
# self_repo.sh <folder>: RedSquirrel's own repository at a fixed commit, for the self walk (tests/ui/selfwalk.rsui).
# <folder>/self-repo is a `git clone --local` (no network) of the repository this script is run from (its common git folder), on a
# branch "main" at the commit below with the remote removed, so the shots are the same on every run, the tree is clean and the
# branch has no ahead count. The Atlas pages are tracked under .redsquirrel/atlas/ in that commit.
set -euo pipefail
commit="${SELF_WALK_COMMIT:-a3b8f63}"
folder="${1:-}"
[ -n "$folder" ] || { echo "usage: self_repo.sh <folder>" >&2; exit 2; }
mkdir -p "$folder"; folder="$(cd "$folder" && pwd)"
common="$(cd "$(git rev-parse --git-common-dir)" && pwd)"
main="$(dirname "$common")"
rm -rf "$folder/self-repo"
git clone -q --local --no-checkout "$common" "$folder/self-repo"
cd "$folder/self-repo"
git checkout -q -B main "$commit"
git remote remove origin
git config user.name "Self Walk"; git config user.email "selfwalk@example.com"
echo "self-repo at $(git rev-parse --short HEAD), $(git rev-list --count HEAD) commits"
