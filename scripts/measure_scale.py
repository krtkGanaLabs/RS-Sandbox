#!/usr/bin/env python3
"""Index a repository and report what it cost and how right it was.

Two kinds of number come out of this:

*Cost* - wall clock, peak resident memory, node and edge counts. These say
whether the tool is usable on a codebase that takes ten minutes to compile.

*Correctness* - precision and recall of CALLS edges against the ground truth
that ``gen_synthetic_repo.py`` wrote when it generated the code. This is the
part that cannot be obtained from a real repository at all, because nobody
knows the right answer for a million call sites. It is the whole reason the
synthetic repo exists.

    python scripts/measure_scale.py --repo /tmp/bigrepo --label before
    python scripts/measure_scale.py --repo /tmp/bigrepo --label after --compare before
"""

from __future__ import annotations

import argparse
import json
import os
import sqlite3
import sys
import tempfile
import time
from collections import Counter, defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "src"))

RESULTS = Path(__file__).resolve().parent.parent / ".scale-results"


def peak_rss_mb() -> float:
    """Peak resident set size, in MB. Linux only; 0.0 elsewhere."""
    try:
        import resource
        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        return peak / 1024.0          # ru_maxrss is KB on Linux
    except Exception:
        return 0.0


def index_repo(repo_path: str, data_dir: str) -> tuple[dict, str, str]:
    os.environ["REDSQUIRREL_DATA_DIR"] = data_dir
    from redsquirrel.services.container import Container

    container = Container()
    repo = container.repository_service.open(os.path.abspath(repo_path), "scale")

    t0 = time.time()
    container.indexing_service.start(repo.id, full=True)
    while True:
        status = container.indexing_service.status(repo.id)
        if not status.get("running"):
            break
        time.sleep(0.25)
    elapsed = time.time() - t0

    db = str(container.settings.db_path)
    container.close()
    return {"seconds": elapsed, "peak_rss_mb": peak_rss_mb()}, repo.id, db


def graph_counts(db: str, repo_id: str) -> dict:
    con = sqlite3.connect(db)
    out: dict = {}
    out["files"] = con.execute(
        "SELECT COUNT(*) FROM files WHERE repo_id=?", (repo_id,)).fetchone()[0]
    out["symbols"] = con.execute(
        "SELECT COUNT(*) FROM symbols WHERE repo_id=?", (repo_id,)).fetchone()[0]
    out["edges"] = dict(con.execute(
        "SELECT type, COUNT(*) FROM graph_edges WHERE repo_id=? GROUP BY type",
        (repo_id,)).fetchall())
    out["resolution"] = dict(con.execute(
        "SELECT COALESCE(resolution,'(none)'), COUNT(*) FROM graph_edges "
        "WHERE repo_id=? AND type='CALLS' GROUP BY 1 ORDER BY 2 DESC",
        (repo_id,)).fetchall())
    con.close()
    return out


def score_against_truth(db: str, repo_id: str, truth_path: Path) -> dict:
    """Precision and recall of CALLS edges, per expected rule.

    A ground-truth call is *recalled* when some CALLS edge exists from the right
    caller at the right line to the right callee. An emitted edge at a
    ground-truth site is *correct* when it names that callee. Sites the
    generator did not record - calls into the standard library, say - are
    excluded from both, since there is no right answer for them.
    """
    truth = json.loads(truth_path.read_text())["calls"]
    con = sqlite3.connect(db)

    # symbol id -> qualified name, and the file each edge starts in
    qname = dict(con.execute(
        "SELECT id, qualified_name FROM symbols WHERE repo_id=?", (repo_id,)).fetchall())

    # Every CALLS edge, keyed by (caller qualified name, line).
    edges: dict[tuple[str, int], list[tuple[str, str, float]]] = defaultdict(list)
    for src, dst, line, res, conf in con.execute(
        "SELECT src_id, dst_id, line, COALESCE(resolution,''), confidence "
        "FROM graph_edges WHERE repo_id=? AND type='CALLS'", (repo_id,)
    ):
        caller = qname.get(src)
        callee = qname.get(dst)
        if caller and callee:
            edges[(caller, line)].append((callee, res, conf))
    con.close()

    by_rule: dict[str, Counter] = defaultdict(Counter)
    totals = Counter()

    for row in truth:
        rule = row["expected_rule"]
        key = (row["caller"], row["line"])
        candidates = edges.get(key, [])
        totals["sites"] += 1
        by_rule[rule]["sites"] += 1

        if not candidates:
            totals["missed"] += 1
            by_rule[rule]["missed"] += 1
            continue

        names = [c[0] for c in candidates]
        if row["callee"] in names:
            totals["found"] += 1
            by_rule[rule]["found"] += 1
            # An edge set of one that is correct is precise; several candidates
            # means the resolver hedged, which is honest but not the same thing.
            if len(names) == 1:
                totals["exact"] += 1
                by_rule[rule]["exact"] += 1
            else:
                totals["hedged"] += 1
                by_rule[rule]["hedged"] += 1
        else:
            totals["wrong"] += 1
            by_rule[rule]["wrong"] += 1

    return {"totals": dict(totals),
            "by_rule": {k: dict(v) for k, v in sorted(by_rule.items())}}


def pct(n: int, d: int) -> str:
    return f"{100.0 * n / d:5.1f}%" if d else "    - "


def report(result: dict, previous: dict | None) -> None:
    cost, counts, quality = result["cost"], result["counts"], result["quality"]

    print("\ncost")
    print(f"  index time      {cost['seconds']:.1f}s")
    print(f"  peak memory     {cost['peak_rss_mb']:.0f} MB")
    print(f"  files indexed   {counts['files']:,}")
    print(f"  symbols         {counts['symbols']:,}")
    for etype, n in sorted(counts["edges"].items()):
        print(f"  {etype:<15} {n:,}")

    print("\nhow CALLS edges were resolved")
    total_calls = sum(counts["resolution"].values()) or 1
    for rule, n in counts["resolution"].items():
        print(f"  {rule:<20} {n:>9,}  {pct(n, total_calls)}")

    t = quality["totals"]
    sites = t.get("sites", 0)
    print(f"\nagainst ground truth  ({sites:,} known call sites)")
    print(f"  resolved correctly  {t.get('found',0):>9,}  {pct(t.get('found',0), sites)}")
    print(f"    of which exact    {t.get('exact',0):>9,}  {pct(t.get('exact',0), sites)}")
    print(f"    of which hedged   {t.get('hedged',0):>9,}  {pct(t.get('hedged',0), sites)}")
    print(f"  resolved wrongly    {t.get('wrong',0):>9,}  {pct(t.get('wrong',0), sites)}")
    print(f"  not resolved at all {t.get('missed',0):>9,}  {pct(t.get('missed',0), sites)}")

    print("\n  by expected rule       sites     found    exact   wrong  missed")
    for rule, c in quality["by_rule"].items():
        print(f"  {rule:<22}{c.get('sites',0):>6}{c.get('found',0):>10}"
              f"{c.get('exact',0):>9}{c.get('wrong',0):>8}{c.get('missed',0):>8}")

    if previous:
        pt = previous["quality"]["totals"]
        ps = pt.get("sites", 0) or 1
        print("\nchange since the baseline")
        for key, label in (("found", "resolved correctly"), ("exact", "exact"),
                           ("wrong", "resolved wrongly"), ("missed", "not resolved")):
            now = 100.0 * t.get(key, 0) / (sites or 1)
            was = 100.0 * pt.get(key, 0) / ps
            print(f"  {label:<20} {was:5.1f}%  ->  {now:5.1f}%   "
                  f"{now - was:+5.1f} points")
        print(f"  index time           {previous['cost']['seconds']:.1f}s  ->  "
              f"{cost['seconds']:.1f}s")
        print(f"  peak memory          {previous['cost']['peak_rss_mb']:.0f} MB  ->  "
              f"{cost['peak_rss_mb']:.0f} MB")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--label", required=True, help="name to save these results under")
    ap.add_argument("--compare", default=None, help="label of an earlier run")
    args = ap.parse_args()

    RESULTS.mkdir(exist_ok=True)
    data_dir = tempfile.mkdtemp(prefix="redsquirrel-scale-")

    cost, repo_id, db = index_repo(args.repo, data_dir)
    counts = graph_counts(db, repo_id)

    truth_path = Path(args.repo) / "ground_truth.json"
    quality = (score_against_truth(db, repo_id, truth_path)
               if truth_path.exists() else {"totals": {}, "by_rule": {}})

    result = {"cost": cost, "counts": counts, "quality": quality}
    (RESULTS / f"{args.label}.json").write_text(json.dumps(result, indent=2))

    previous = None
    if args.compare:
        p = RESULTS / f"{args.compare}.json"
        if p.exists():
            previous = json.loads(p.read_text())

    report(result, previous)
    print(f"\nsaved to .scale-results/{args.label}.json")


if __name__ == "__main__":
    main()
