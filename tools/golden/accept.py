"""Accepts golden screenshots of a UI test run.

    python tools/golden/accept.py <run folder>\\shots <name> [<name> ...]
    python tools/golden/accept.py <run folder>\\shots --all
    python tools/golden/accept.py <uitest folder> --run 2516 --scripts home,flowedit --summary

The last form re-takes the goldens of several scripts from one finished suite run in one go: for each script it takes <uitest folder>\\<run>-<script>\\shots
(--run defaults to the newest run that has the script), accepts every changed or new picture of it and prints a short summary first
(per script: changed with the percent of pixels, new, removed). "removed" is a golden picture the finished script no longer takes; it is only
reported, never deleted. --summary alone, with a shots folder or with --scripts and --dry-run, prints the summary and copies nothing.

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


def taken_pictures(report):
    """The names of the `expect screenshot "name"` steps of a run, or None when the script did not reach all its steps."""
    steps = report.get("steps", [])
    if any(step.get("detail") == "not reached" for step in steps):
        return None
    names = set()
    for step in steps:
        words = str(step.get("step", "")).split()
        if len(words) >= 3 and words[0] == "expect" and words[1] == "screenshot":
            names.add(words[2].strip('"')[:-4] if words[2].strip('"').endswith(".png") else words[2].strip('"'))
    return names


def summarize(report, script, golden_root):
    """One script's picture changes: {"changed": [(name, percent)], "new": [name], "error": [name], "removed": [name] or None}."""
    summary = {"changed": [], "new": [], "error": [], "removed": None}
    for change in report.get("screenshots_changed", []):
        status = change.get("status", "")
        if status == "changed":
            summary["changed"].append((change["name"], float(change.get("percent", 0.0))))
        elif status == "new":
            summary["new"].append(change["name"])
        else:
            summary["error"].append(change["name"])
    taken = taken_pictures(report)
    folder = golden_root / script
    if taken is not None and folder.is_dir():
        summary["removed"] = sorted(path.stem for path in folder.glob("*.png") if path.stem not in taken)
    return summary


def print_summary(summaries):
    print("%-18s %-22s %-4s %-7s %s" % ("script", "changed (max diff)", "new", "removed", "error"))
    for script, summary in summaries:
        changed = summary["changed"]
        worst = ("%d (%.2f%%)" % (len(changed), max(percent for _, percent in changed))) if changed else "0"
        removed = "?" if summary["removed"] is None else str(len(summary["removed"]))
        print("%-18s %-22s %-4d %-7s %d" % (script, worst, len(summary["new"]), removed, len(summary["error"])))
        for name, percent in changed:
            print("    changed  %s  %.2f%%" % (name, percent))
        for name in summary["new"]:
            print("    new      %s" % name)
        for name in summary["removed"] or []:
            print("    removed  %s  (golden kept; no step takes it any more)" % name)
        for name in summary["error"]:
            print("    error    %s" % name)


def find_run_shots(root, run, script):
    """<root>/<run>-<script>/shots; without --run the newest run (highest leading number) that has the script."""
    if run:
        candidate = root / ("%s-%s" % (run, script)) / "shots"
        return candidate if candidate.is_dir() else None
    runs = []
    for folder in root.glob("*-" + script):
        prefix = folder.name[:-len(script) - 1]
        if prefix.isdigit() and (folder / "shots" / "report.json").is_file():
            runs.append((int(prefix), folder / "shots"))
    return max(runs)[1] if runs else None


def retake_scripts(args):
    root = pathlib.Path(args.run_folder)
    golden_root = pathlib.Path(args.golden_dir) if args.golden_dir else GOLDEN
    scripts = [name.strip() for name in args.scripts.split(",") if name.strip()]
    if not scripts or args.names or args.all or args.list:
        sys.exit("accept: --scripts takes the script names only (it accepts every changed or new picture of them)")
    found = []
    for script in scripts:
        shots = find_run_shots(root, args.run, script)
        if shots is None:
            sys.exit("accept: no finished run of %s under %s%s" % (script, root, (" for run " + args.run) if args.run else ""))
        found.append((script, shots, load_report(shots)))
    summaries = [(script, summarize(report, script, golden_root)) for script, _, report in found]
    if args.summary or args.dry_run:
        print_summary(summaries)
    if args.dry_run:
        return 0
    total = 0
    for script, shots, report in found:
        changes = listing(shots, report, script)
        accepted = []
        for change in changes:
            source = shots / (change["name"] + ".png")
            if not source.is_file():
                sys.exit("accept: %s is missing" % source)
            target = golden_root / script / (change["name"] + ".png")
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            accepted.append(change["name"])
            print("accepted %s/%s -> %s" % (script, change["name"], target))
        (shots / "accepted.json").write_text(json.dumps({"script": script, "accepted": accepted, "left": []}, indent=2), encoding="utf-8")
        total += len(accepted)
    print("accept: %d picture(s) re-taken for %d script(s)" % (total, len(found)))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description="Copy accepted screenshots of a run into tests/ui/golden/<script>/.")
    parser.add_argument("run_folder", help="the shots folder of a run (holds report.json)")
    parser.add_argument("names", nargs="*", help="picture names (with or without .png)")
    parser.add_argument("--all", action="store_true", help="accept every changed picture of the run")
    parser.add_argument("--list", action="store_true", help="only write changes.json, copy nothing")
    parser.add_argument("--scripts", default=None, help="comma list of scripts: re-take every changed or new picture of each from the run folder (<uitest>/<run>-<script>/shots)")
    parser.add_argument("--run", default=None, help="with --scripts: the run id (the number before the script name); default the newest run that has the script")
    parser.add_argument("--summary", action="store_true", help="print per script what changed (percent), is new or removed")
    parser.add_argument("--dry-run", action="store_true", help="with --scripts: print the summary, copy nothing")
    parser.add_argument("--golden-dir", default=None, help="golden root instead of tests/ui/golden (for tests)")
    args = parser.parse_args(argv)

    if args.scripts:
        return retake_scripts(args)

    shots = pathlib.Path(args.run_folder)
    report = load_report(shots)
    script = script_name(report)
    golden_root = pathlib.Path(args.golden_dir) if args.golden_dir else GOLDEN
    if args.summary:
        print_summary([(script, summarize(report, script, golden_root))])
        if not args.names and not args.all and not args.list:
            return 0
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
