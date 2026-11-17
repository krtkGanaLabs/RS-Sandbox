#!/bin/bash
# self_repo.sh <folder>: RedSquirrel's own repository at a fixed commit, for the self walk (tests/ui/selfwalk.rsui).
# <folder>/self-repo is a `git clone --local` (no network) of the repository this script is run from (its common git folder), checked
# out detached-free on a branch "selfwalk" at the commit below, so the shots are the same on every run. The pages the helpers wrote to
# _beta_zips/atlas_pages/ (if the folder exists) are copied to .redsquirrel/atlas/, where they will be committed later.
set -euo pipefail
commit="${SELF_WALK_COMMIT:-1480135}"
folder="${1:-}"
[ -n "$folder" ] || { echo "usage: self_repo.sh <folder>" >&2; exit 2; }
mkdir -p "$folder"; folder="$(cd "$folder" && pwd)"
common="$(cd "$(git rev-parse --git-common-dir)" && pwd)"
main="$(dirname "$common")"
rm -rf "$folder/self-repo"
git clone -q --local --no-checkout "$common" "$folder/self-repo"
cd "$folder/self-repo"
git checkout -q -b selfwalk "$commit"
git config user.name "Self Walk"; git config user.email "selfwalk@example.com"
pages="$main/_beta_zips/atlas_pages"
if [ -d "$pages" ]; then
  mkdir -p .redsquirrel/atlas
  cp -r "$pages/." .redsquirrel/atlas/
fi
echo "self-repo at $(git rev-parse --short HEAD), $(git rev-list --count HEAD) commits"
