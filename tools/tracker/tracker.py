import subprocess, re, collections, sys, os
repo = sys.argv[1]; out = sys.argv[2]
log = subprocess.run(["git", "-C", repo, "log", "--reverse", "--name-only", "--format=@@%h|%ad|%s", "--date=format:%Y-%m-%d"], capture_output=True, text=True).stdout
commits = []
for block in log.split("@@")[1:]:
    lines = [l for l in block.strip().split("\n") if l]
    h, d, s = lines[0].split("|", 2)
    m = re.match(r"^(\w+)(?:\(([^)]*)\))?!?:\s*(.*)$", s)
    ctype, scope, subject = (m.group(1), m.group(2) or "", m.group(3)) if m else ("other", "", s)
    commits.append(dict(hash=h, date=d, type=ctype, scope=scope, subject=subject, files=lines[1:]))
UI = {"ui", "chat", "atlas", "flows", "memory", "app", "overview", "review", "design"}
def area(c):
    sc = c["scope"]
    if sc in ("rscore", "core", "index", "storage", "retrieval", "resolver", "ingest", "profile", "services", "llm", "agent", "flow", "mcp", "security", "tools", "config"): return "Core and commands"
    if sc in UI: return "Window (ImGui)"
    if sc in ("apace",): return "APACE"
    if sc in ("git",): return "Git tools"
    if c["type"] == "docs" or sc == "docs": return "Documents"
    if sc in ("build", "tests", "test") or c["type"] in ("build", "test", "chore"): return "Build, tests and upkeep"
    return "Other"
def unit(c):
    return "✓" if any(re.search(r"(/Tests?/|Tests\.cpp$|/test_|tests?/|meaning_eval/round)", f) for f in c["files"]) else "—"
def seen(c):
    return "✓" if area(c) == "Window (ImGui)" and c["date"] >= "2026-11-08" else "—"
def hand(c):
    return "n/a" if c["type"] in ("docs", "chore", "test") else "to do"
by_area = collections.OrderedDict()
for c in commits:
    a = by_area.setdefault(area(c), [0, 0, 0, 0]); a[0] += 1; a[1] += unit(c) == "✓"; a[2] += seen(c) == "✓"; a[3] += hand(c) == "to do"
days = collections.OrderedDict()
for c in commits: days.setdefault(c["date"], []).append(c)
themes = {
 "2026-11-06": "Cairn imported as the base; the Python prototype trimmed (tree-sitter only, standard-library records); the C++ core started.",
 "2026-11-07": "RSCore in C++: storage, index, graph, retrieval, flows, commands, providers; Python removed; the ImGui app rewired to the core.",
 "2026-11-08": "The window rebuilt: one reader, Atlas pages, header and side bar, the squirrel; reviews, memory, local models; the APACE variant project and RS Guard findings.",
 "2026-11-09": "Atlas written by a model, prompt and context cards, offline meaning search with three test rounds, linked panels, workspace pill, camera and agent hooks, mode pill and / palette, the layout grid, the hook audit, import into the Atlas.",
}
w = []
w.append("# RedSquirrel tracker\n")
w.append(f"Every commit since the start, {len(commits)} in all, from `{commits[0]['hash']}` ({commits[0]['date']}) to `{commits[-1]['hash']}` ({commits[-1]['date']}). Generated from git by `tools/tracker/tracker.py` (`python tools/tracker/tracker.py . docs/progress/RedSquirrel_Tracker.md`); the Windows column is then filled in by hand, so regenerate before ticking, not after.\n")
w.append("## How to read it\n")
w.append("| Column | Meaning |\n| --- | --- |\n| Unit tests | ✓ when the commit added or changed automated tests (RSCore, UI or the meaning-search sets) |\n| Seen | ✓ for window changes made since the Linux screenshot harness was in use (2026-11-08); it checks each change by eye, so a single miss is possible |\n| Windows by hand | to do: still to check by hand on Windows, ✓ checked, problem: found one, n/a nothing to check (documents, upkeep) |\n")
w.append("## By area\n")
w.append("| Area | Commits | With unit tests | Seen in screenshots | Windows by hand still to do |\n| --- | ---: | ---: | ---: | ---: |")
for a, (n, u, s, h) in by_area.items(): w.append(f"| {a} | {n} | {u} | {s} | {h} |")
tot = [sum(v[i] for v in by_area.values()) for i in range(4)]
w.append(f"| **All** | **{tot[0]}** | **{tot[1]}** | **{tot[2]}** | **{tot[3]}** |\n")
w.append("## By day\n")
w.append("| Day | Commits | What happened |\n| --- | ---: | --- |")
for d, cs in days.items(): w.append(f"| {d} | {len(cs)} | {themes.get(d, '')} |")
w.append("")
for d, cs in days.items():
    w.append(f"## {d}\n")
    if d in themes: w.append(themes[d] + "\n")
    w.append("| # | Commit | Change | Area | Unit tests | Seen | Windows by hand |\n| ---: | --- | --- | --- | :---: | :---: | :---: |")
    for c in cs:
        n = commits.index(c) + 1
        subj = (c["type"] + (f"({c['scope']})" if c["scope"] else "") + ": " + c["subject"]).replace("|", "\\|")
        w.append(f"| {n} | `{c['hash']}` | {subj} | {area(c)} | {unit(c)} | {seen(c)} | {hand(c)} |")
    w.append("")
os.makedirs(os.path.dirname(out), exist_ok=True)
open(out, "w", encoding="utf-8", newline="\n").write("\n".join(w))
print(len(commits), tot)
