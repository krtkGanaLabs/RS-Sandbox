#!/usr/bin/env bash
# Builds the golden repository of the packet evaluation from a Ruckig release zip.
#   bash tests/eval/golden/build_golden_repo.sh <ruckig-x.y.z.zip> <out-dir>
# Makes <out-dir>/repo (git), <out-dir>/meta (answer keys, recorded Azure DevOps replies, packet plan). Same zip, same commit ids.
# A cached tar of the result is kept in <out-dir>/.cache per builder version; --no-cache builds again.
# A target of the Ruckig source that is not found stops the build with "TARGET MISSING ..." (see golden_build.py, the case table).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
if [ $# -lt 2 ]; then
	echo "usage: build_golden_repo.sh <ruckig-zip> <out-dir> [--no-cache]" >&2
	exit 1
fi
python=python3
command -v python3 >/dev/null 2>&1 || python=python
exec "$python" "$here/golden_build.py" "$@"
