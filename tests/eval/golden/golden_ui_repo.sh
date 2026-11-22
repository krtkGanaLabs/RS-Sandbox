#!/bin/bash
# golden_ui_repo.sh <folder>: the golden (Ruckig) repository in the shape focus_repo.sh makes for the click scripts.
#   <folder>/focus-demo  the working clone (feature/replay-demo checked out, untracked NOTES.txt and scratch/)
#   <folder>/origin.git  the bare server, one commit ahead of what the clone fetched
#   <folder>/golden_ado  the recorded Azure DevOps replies (setting ado_replay_folder), the counterpart of tests/ui/fixtures/demo_ado
# Made once per version of the Ruckig zip + golden_build.py and unpacked for every run after that: <run root>/golden-repo-cache/golden-ui-<key>.tar
# (the run root is the folder above the one given, like demo-repo-cache of focus_repo.sh). The zip: $RS_GOLDEN_ZIP, or the first
# ruckig-*.zip found by golden_build.py. Same "# fixture: branch <name>" / "# fixture: clean" headers as focus_repo.sh.
# DEMO_DIRTY=tracked also leaves a modified tracked file (README.md).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
folder="${1:-}"
[ -n "$folder" ] || { echo "usage: golden_ui_repo.sh <folder>" >&2; exit 2; }
python=python3; command -v python3 >/dev/null 2>&1 || python=python
mkdir -p "$folder"
if "$python" -c "import sys" >/dev/null 2>&1; then
  "$python" "$here/golden_build.py" --for-ui "$folder" ${RS_GOLDEN_ZIP:+--zip "$RS_GOLDEN_ZIP"}
else
  # No working Python (Git Bash on a PC without it; the Store alias answers but fails): unpack the prebuilt UI repository,
  # $RS_GOLDEN_UI_TAR or the newest _beta_zips/fixtures/golden-ui-<tip>.tar (made here with golden_build.py --for-ui). No DEMO_DIRTY then.
  tarfile="${RS_GOLDEN_UI_TAR:-$(ls "$here"/../../../_beta_zips/fixtures/golden-ui-*.tar 2>/dev/null | tail -1)}"
  [ -f "$tarfile" ] || { echo "golden ui repo: no Python and no prebuilt golden-ui tar" >&2; exit 1; }
  tarfile="$(cd "$(dirname "$tarfile")" && pwd)/$(basename "$tarfile")"   # /d/... not D:/...: tar reads a colon as a host name
  rm -rf "$folder/focus-demo" "$folder/origin.git" "$folder/golden_ado"
  (cd "$folder" && tar --force-local -xf "$tarfile")
  git -C "$folder/focus-demo" remote set-url origin "$(cd "$folder" && pwd)/origin.git"
  echo "golden ui repo: unpacked $(basename "$tarfile")"
fi
script="${RS_UI_SCRIPT:-$(basename "$(dirname "$folder")" | sed 's/^.*[0-9]-//')}"
if [ "$(basename "$(dirname "$folder")")" = fixtures ]; then script="$(basename "$folder")"; fi
file="${RS_UI_DIR:-$here/../../ui}/$script.rsui"
if [ -f "$file" ]; then
  branch="$(sed -n 's/^# fixture: branch \([^ \r]*\).*$/\1/p' "$file" | head -1)"
  if [ -n "$branch" ]; then git -C "$folder/focus-demo" switch -q "$branch"; echo "golden ui repo: on $branch for $script"; fi
  if grep -q '^# fixture: clean' "$file"; then git -C "$folder/focus-demo" clean -fdq; echo "golden ui repo: clean working copy for $script"; fi
fi
