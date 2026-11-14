#!/usr/bin/env python3
"""Prints the build-queue request lines for one tier of the click-script suite.

    python tools/queue/suite_requests.py fast|merge|full|nightly [--suite tests/ui/suite.json]

Reads tests/ui/suite.json. A tier runs its own scripts and those of the tiers below it (fast < merge < full < nightly).
Lines, in order:
    buildtest
    test * suite=RedSquirrelTests
    test * suite=RedSquirrelGearRecorderTests
    uitestset <maker> a,b,c limit=<longest limit of the set>      one line per maker (focus, replay, git, guidelines, llama)
    uitest <name> limit=<seconds>                                 each world script alone (it needs its own world, not a shared set)
    uitest hangprobe work=hang limit=<seconds>                    nightly only: a probe for freezes, not a pass/fail walk
The unit tests come first, so a script list that drifted from the manifest fails before any app starts.
Exit code 2 when the tier is unknown or the manifest is unusable.
"""
import argparse
import json
import os
import sys

TIERS = ["fast", "merge", "full", "nightly"]
MAKER_ORDER = ["focus", "replay", "git", "guidelines", "llama"]
SINGLE_MAKERS = {"world"}
HANG_PROBES = {"hangprobe"}


def request_lines(scripts, tier):
    wanted = TIERS[: TIERS.index(tier) + 1]
    chosen = [s for s in scripts if s["tier"] in wanted]
    lines = ["buildtest", "test * suite=RedSquirrelTests", "test * suite=RedSquirrelGearRecorderTests"]
    for maker in MAKER_ORDER:
        group = sorted((s for s in chosen if s["maker"] == maker and s["name"] not in HANG_PROBES), key=lambda s: s["name"])
        if group:
            lines.append("uitestset %s %s limit=%d" % (maker, ",".join(s["name"] for s in group), max(int(s["limit"]) for s in group)))
    for script in sorted((s for s in chosen if s["maker"] in SINGLE_MAKERS), key=lambda s: s["name"]):
        lines.append("uitest %s limit=%d" % (script["name"], int(script["limit"])))
    for script in sorted((s for s in chosen if s["name"] in HANG_PROBES), key=lambda s: s["name"]):
        lines.append("uitest %s work=hang limit=%d" % (script["name"], int(script["limit"])))
    return lines


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tier", choices=TIERS)
    parser.add_argument("--suite", default=os.path.join(here, "..", "..", "tests", "ui", "suite.json"))
    args = parser.parse_args()
    try:
        with open(args.suite, encoding="utf-8") as handle:
            scripts = json.load(handle)["scripts"]
        for script in scripts:
            if script["tier"] not in TIERS:
                raise ValueError("%s: unknown tier %r" % (script["name"], script["tier"]))
    except (OSError, ValueError, KeyError) as problem:
        print("suite_requests: %s" % problem, file=sys.stderr)
        return 2
    print("\n".join(request_lines(scripts, args.tier)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
