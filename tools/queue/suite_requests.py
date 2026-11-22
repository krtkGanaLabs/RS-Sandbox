#!/usr/bin/env python3
"""Prints the build-queue request lines for one tier of the click-script suite.

    python tools/queue/suite_requests.py fast|merge|full|nightly [--suite tests/ui/suite.json]

Reads tests/ui/suite.json. A tier runs its own scripts and those of the tiers below it (fast < merge < full < nightly).
Lines, in order:
    buildtest
    test * suite=RedSquirrelTests
    test * suite=RedSquirrelGearRecorderTests
    uitestset <maker> a,b,c limit=<longest limit of the set>      one line per maker (focus, replay, git, guidelines, llama)
    uitestset <maker> <name> limit=<seconds>                      each world script alone, with its maker (world, self): it needs its own world, not a shared set
    uitest hangprobe work=hang limit=<seconds>                    nightly only: a probe for freezes, not a pass/fail walk
The unit tests come first, so a script list that drifted from the manifest fails before any app starts.
With --notes, the nightly tier also prints the nightly extras (steps that are not click scripts, such as the scale run) as '#' comment
lines: what the Windows queue is to run once its action exists. Without --notes the output stays pure request lines.
Exit code 2 when the tier is unknown or the manifest is unusable.
"""
import argparse
import json
import os
import sys

TIERS = ["fast", "merge", "full", "nightly"]
# Tiers of their own: never part of another tier. "link" needs a build with the APACE link, so an OFF build never runs it.
# "scale" holds the scripts that need a big repository; they take long, so the other tiers leave them out.
OWN_TIERS = ["link", "scale"]
MAKER_ORDER = ["focus", "replay", "git", "guidelines", "llama"]
SINGLE_MAKERS = {"world", "self"}
HANG_PROBES = {"hangprobe"}

# Nightly extras: not click scripts, so not in suite.json. The queue has no action for them yet (that needs the PC visit, see
# docs/testing/windows-suite.md, "Scale run"); until then this entry is the one place that says how they run.
NIGHTLY_EXTRAS = [
    {
        "name": "scale",
        "limit": 5400,
        "steps": [
            "python tests/scale/gen_scale_repo.py %SCALE_REPO% --files 5000 --modules 40 --seed 1",
            "set REDSQUIRREL_SCALE_REPO=%SCALE_REPO%",
            "test * exe=RSScaleTests",
            "delete %SCALE_REPO%",
        ],
        "result": "tests/scale/results/<date>-<machine>.json; a step >20% slower than the windows entry of tests/scale/baseline.json is a FAIL",
    },
]


def request_lines(scripts, tier):
    wanted = [tier] if tier in OWN_TIERS else TIERS[: TIERS.index(tier) + 1]
    chosen = [s for s in scripts if s["tier"] in wanted]
    lines = ["buildtest", "test * suite=RedSquirrelTests", "test * suite=RedSquirrelGearRecorderTests"]
    for maker in MAKER_ORDER:
        group = sorted((s for s in chosen if s["maker"] == maker and s["name"] not in HANG_PROBES), key=lambda s: s["name"])
        if group:
            lines.append("uitestset %s %s limit=%d" % (maker, ",".join(s["name"] for s in group), max(int(s["limit"]) for s in group)))
    for script in sorted((s for s in chosen if s["maker"] in SINGLE_MAKERS), key=lambda s: s["name"]):
        lines.append("uitestset %s %s limit=%d" % (script["maker"], script["name"], int(script["limit"])))   # the queue wants the maker on every line
    for script in sorted((s for s in chosen if s["name"] in HANG_PROBES), key=lambda s: s["name"]):
        lines.append("uitest %s work=hang limit=%d" % (script["name"], int(script["limit"])))
    return lines


def extra_lines(tier):
    if tier != "nightly":
        return []
    lines = []
    for extra in NIGHTLY_EXTRAS:
        lines.append("# nightly extra %s (limit=%d, no queue action yet):" % (extra["name"], extra["limit"]))
        lines.extend("#   " + step for step in extra["steps"])
        lines.append("#   -> " + extra["result"])
    return lines


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tier", choices=TIERS + OWN_TIERS)
    parser.add_argument("--notes", action="store_true", help="also print the nightly extras as comment lines")
    parser.add_argument("--suite", default=os.path.join(here, "..", "..", "tests", "ui", "suite.json"))
    args = parser.parse_args()
    try:
        with open(args.suite, encoding="utf-8") as handle:
            scripts = json.load(handle)["scripts"]
        for script in scripts:
            if script["tier"] not in TIERS + OWN_TIERS:
                raise ValueError("%s: unknown tier %r" % (script["name"], script["tier"]))
    except (OSError, ValueError, KeyError) as problem:
        print("suite_requests: %s" % problem, file=sys.stderr)
        return 2
    lines = request_lines(scripts, args.tier)
    if args.notes:
        lines += extra_lines(args.tier)
    print("\n".join(lines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
