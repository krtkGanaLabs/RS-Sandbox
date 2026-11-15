"""Accepts golden screenshots of a UI test run.

    python tools/golden/accept.py <run folder>\\shots <name> [<name> ...]
    python tools/golden/accept.py <run folder>\\shots --all

The run folder is the shots folder of a script run (...\\uitest\\<run>-<script>\\shots) with its report.json. Only pictures the
report lists under "screenshots_changed" can be accepted: <name>.png is copied to tests/ui/golden/<script>/<name>.png, where <script>
is the script's file name without .rsui. A small JSON listing of what was accepted (and what was left) goes next to the pictures
as accepted.json, and `--list` writes changes.json for a review page without copying anything.

Look at <name>.diff.png (red = different) and <name>.golden.png before accepting. Never accept blindly.
"""
import argparse
import json
import pathlib
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
GOLDEN = ROOT / "tests" / "ui" / "golden"


def load_report(shots):
    report_file = shots / "report.json"
    if not report_file.is_file():
        sys.exit("accept: no report.json in %s (give the shots folder of a run)" % shots)
    with open(report_file, encoding="utf-8") as stream:
        return json.load(stream)


def script_name(report):
    # "script" is the path the app was started with, with either kind of slash.
    name = str(report.get("script", "")).replace("\\", "/").rsplit("/", 1)[-1]
    if name.endswith(".rsui"):
        name = name[:-5]
    if not name:
        sys.exit("accept: report.json names no script")
    return name


def listing(shots, report, script):
    """What a review page shows: every changed picture with its files and where an accept would put it."""
    changes = []
    for change in report.get("screenshots_changed", []):
        name = change["name"]
        changes.append({
            "script": script,
            "name": name,
            "status": change.get("status", ""),
            "percent": change.get("percent", 0.0),
            "detail": change.get("detail", ""),
            "files": [str(shots / file) for file in change.get("files", [])],
            "golden": str((GOLDEN / script / (name + ".png")).relative_to(ROOT)).replace("\\", "/"),
        })
    return changes


def main(argv=None):
    parser = argparse.ArgumentParser(description="Copy accepted screenshots of a run into tests/ui/golden/<script>/.")
    parser.add_argument("run_folder", help="the shots folder of a run (holds report.json)")
    parser.add_argument("names", nargs="*", help="picture names (with or without .png)")
    parser.add_argument("--all", action="store_true", help="accept every changed picture of the run")
    parser.add_argument("--list", action="store_true", help="only write changes.json, copy nothing")
    parser.add_argument("--golden-dir", default=None, help="golden root instead of tests/ui/golden (for tests)")
    args = parser.parse_args(argv)

    shots = pathlib.Path(args.run_folder)
    report = load_report(shots)
    script = script_name(report)
    golden_root = pathlib.Path(args.golden_dir) if args.golden_dir else GOLDEN
    changes = listing(shots, report, script)
    for change in changes:
        change["golden"] = str(golden_root / script / (change["name"] + ".png"))

    if args.list:
        (shots / "changes.json").write_text(json.dumps(changes, indent=2), encoding="utf-8")
        print("accept: %d change(s) listed in %s" % (len(changes), shots / "changes.json"))
        return 0

    if args.all == bool(args.names):
        sys.exit("accept: give picture names, or --all (not both)")
    wanted = [change["name"] for change in changes] if args.all else [name[:-4] if name.endswith(".png") else name for name in args.names]
    known = {change["name"]: change for change in changes}
    unknown = [name for name in wanted if name not in known]
    if unknown:
        sys.exit("accept: not changed in this run: %s (changed: %s)" % (", ".join(unknown), ", ".join(known) or "none"))

    accepted = []
    for name in wanted:
        source = shots / (name + ".png")
        if not source.is_file():
            sys.exit("accept: %s is missing" % source)
        target = pathlib.Path(known[name]["golden"])
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        accepted.append(name)
        print("accepted %s -> %s" % (name, target))
    left = [change for change in changes if change["name"] not in accepted]
    (shots / "accepted.json").write_text(json.dumps({"script": script, "accepted": accepted, "left": left}, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
