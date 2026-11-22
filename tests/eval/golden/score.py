#!/usr/bin/env python3
"""Scores the answers of one model run over the golden packet cases and adds a column to results.csv.

    python3 score.py --cases <packets>/cases.json --meta <repo-parent>/meta --answers answers/<run-id> \\
        --model claude-haiku-4-5 --version 0.9.10 --commit 75503f5 [--date 2026-11-23] [--results results.csv] [--report-dir .]

One answer per case, saved as <answers>/<case-id>.md. Each answer is scored against its answer key (<meta>/<expected>):
  must_find        every short fact or name has to appear (case and spacing ignored; "re:<regex>" is a regular expression)
  must_not_claim   a statement that must not be made; counts only when its sentence is not negated ("not", "no", "n't", "without")
  verdict          the line "VERDICT: approve | approve with comments | changes needed" must match (cases whose key has a verdict)
  asked for files  the line "NEED MORE FILES:" is not "none", or the answer asks for files in words: the case scores 0
  format           the closing lines "VERDICT:" (where a verdict is expected) and "NEED MORE FILES:" are there
Score of a case, 0 to 100: 50 % must_find, 30 % verdict, 20 % format (a case without a verdict gives the 30 % to must_find),
minus 25 points per violation (at most 50), and 0 when the answer asked for files. Cases with no answer file stay empty.

results.csv: rows are the cases and the summary rows, one column per run, header "<model> · <version> · <commit> · <date>"; a column of the
same header is replaced. report.md and report.html show all columns side by side with the change from the previous column.
Python 3, standard library only."""
import argparse
import csv
import html
import json
import os
import re
import sys

NEGATION = re.compile(r"\b(no|not|never|without|cannot|can't|isn't|doesn't|don't|won't|nothing|neither|nor)\b|n't\b", re.I)
ASKS = re.compile(r"\b(please (provide|share|send|show)|i (would )?need (to see|the|more)|could you (provide|share|send|show)|can you (provide|share|send|show)|"
                  r"would you (provide|share|send)|send me the|without (seeing|access to) the (file|source|code))\b", re.I)
NONE_WORDS = {"", "none", "no", "n/a", "na", "nothing", "-", "none needed", "no files", "not needed"}
SUMMARY_PREFIX = "~ "


def norm(text):
    text = re.sub(r"[`*_]", "", text).lower()
    return re.sub(r"\s+", " ", text).strip()


def find_hit(answer_norm, item):
    if item.startswith("re:"):
        return re.search(item[3:], answer_norm, re.I) is not None
    return norm(item) in answer_norm


def violations(answer, items):
    found = []
    sentences = re.split(r"(?<=[.!?])\s+|\n+", answer)
    for item in items:
        for sentence in sentences:
            text = norm(sentence)
            hit = (re.search(item[3:], text, re.I) is not None) if item.startswith("re:") else (norm(item) in text)
            if hit and not NEGATION.search(sentence):
                found.append(item)
                break
    return found


def read_verdict(answer):
    lines = re.findall(r"^\W*verdict\W*[:=\-]\s*(.+)$", answer, re.I | re.M)
    if not lines:
        return None, False
    value = norm(lines[-1])
    if re.search(r"change|reject|block|not approve|do not approve", value):
        return "changes needed", True
    if "comment" in value or "suggest" in value:
        return "approve with comments", True
    if "approve" in value or "lgtm" in value or "accept" in value:
        return "approve", True
    return value, True


def read_need(answer):
    lines = re.findall(r"^\W*need more files\W*[:=\-]\s*(.*)$", answer, re.I | re.M)
    if not lines:
        return None
    return norm(lines[-1]).strip(" .")


def score_case(answer, key):
    result = {"answered": answer is not None}
    if answer is None:
        return result
    answer_norm = norm(answer)
    finds = key.get("must_find", [])
    hits = [item for item in finds if find_hit(answer_norm, item)]
    result["found"] = hits
    result["missing"] = [item for item in finds if item not in hits]
    find_fraction = (len(hits) / len(finds)) if finds else 1.0
    wrong = violations(answer, key.get("must_not_claim", []))
    result["violations"] = wrong
    expected_verdict = key.get("verdict")
    verdict, has_verdict_line = read_verdict(answer)
    result["verdict"] = verdict
    verdict_ok = None if expected_verdict is None else (verdict == expected_verdict)
    need = read_need(answer)
    has_need_line = need is not None
    asked = (need is not None and need not in NONE_WORDS and not need.startswith("none")) or bool(ASKS.search(answer))
    if key.get("may_ask_for_files"):
        asked = False
    result["asked_for_files"] = asked
    format_ok = has_need_line and (expected_verdict is None or has_verdict_line)
    result["format_ok"] = format_ok
    result["verdict_ok"] = verdict_ok
    result["find_fraction"] = find_fraction
    if verdict_ok is None:
        points = 80.0 * find_fraction + 20.0 * (1 if format_ok else 0)
    else:
        points = 50.0 * find_fraction + 30.0 * (1 if verdict_ok else 0) + 20.0 * (1 if format_ok else 0)
    points -= min(50.0, 25.0 * len(wrong))
    result["score"] = 0.0 if asked else max(0.0, min(100.0, points))
    return result


def mean(values):
    values = [v for v in values if v is not None]
    return (sum(values) / len(values)) if values else None


def fmt(value):
    return "" if value is None else ("%.1f" % value)


def summary_rows(cases, details):
    rows = []
    answered = [(c, details[c["id"]]) for c in cases if details.get(c["id"], {}).get("answered")]
    rows.append((SUMMARY_PREFIX + "all cases (mean score)", "summary", mean([d["score"] for _, d in answered])))
    for kind in sorted({c["kind"] for c in cases}):
        rows.append((SUMMARY_PREFIX + "kind " + kind, "summary", mean([d["score"] for c, d in answered if c["kind"] == kind])))
    for depth in sorted({c["depth"] for c in cases}):
        rows.append((SUMMARY_PREFIX + "depth " + depth, "summary", mean([d["score"] for c, d in answered if c["depth"] == depth])))
    rows.append((SUMMARY_PREFIX + "must_find hit rate %", "summary", mean([100.0 * d["find_fraction"] for _, d in answered])))
    rows.append((SUMMARY_PREFIX + "verdict match %", "summary", mean([100.0 * (1 if d["verdict_ok"] else 0) for _, d in answered if d["verdict_ok"] is not None])))
    rows.append((SUMMARY_PREFIX + "format followed %", "summary", mean([100.0 * (1 if d["format_ok"] else 0) for _, d in answered])))
    rows.append((SUMMARY_PREFIX + "asked for files (count)", "summary", float(sum(1 for _, d in answered if d["asked_for_files"])) if answered else None))
    rows.append((SUMMARY_PREFIX + "must_not_claim violations (count)", "summary", float(sum(len(d["violations"]) for _, d in answered)) if answered else None))
    rows.append((SUMMARY_PREFIX + "answered (count)", "summary", float(len(answered)) if answered else None))
    return rows


def update_csv(path, header, rows):
    existing = []
    if os.path.exists(path):
        with open(path, newline="", encoding="utf-8") as handle:
            existing = list(csv.reader(handle))
    if not existing:
        existing = [["row", "group"]]
    table = existing[0]
    body = {r[0]: r for r in existing[1:] if r}
    width = len(table)
    if header in table:
        column = table.index(header)
    else:
        table.append(header)
        column = len(table) - 1
        width = len(table)
    for name, group, value in rows:
        row = body.get(name)
        if row is None:
            row = [name, group]
            body[name] = row
        while len(row) < width:
            row.append("")
        row[column] = fmt(value)
    summary_names = [name for name in body if name.startswith(SUMMARY_PREFIX)]
    case_names = [name for name in body if not name.startswith(SUMMARY_PREFIX)]
    ordered = [body[n] for n in summary_names] + [body[n] for n in sorted(case_names)]
    with open(path, "w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle, lineterminator="\n")
        writer.writerow(table)
        for row in ordered:
            writer.writerow(row + [""] * (len(table) - len(row)))
    return table, ordered


def number(cell):
    try:
        return float(cell)
    except ValueError:
        return None


def delta_text(current, previous):
    if current is None or previous is None:
        return ""
    difference = current - previous
    return "%+.1f" % difference


def write_reports(directory, table, rows):
    columns = table[2:]
    lines = ["# Golden packet evaluation", "", "Score 0 to 100 per case, mean per row. The number in brackets is the change from the column before.", ""]
    lines.append("| row | group | " + " | ".join(columns) + " |")
    lines.append("|---|---|" + "|".join("---" for _ in columns) + "|")
    html_rows = []
    for row in rows:
        cells, html_cells = [], []
        previous = None
        for index in range(len(columns)):
            cell = row[2 + index] if len(row) > 2 + index else ""
            value = number(cell)
            delta = delta_text(value, previous)
            cells.append(cell + (" (%s)" % delta if delta else ""))
            css = ""
            if delta:
                css = "up" if float(delta) > 0 else ("down" if float(delta) < 0 else "")
            html_cells.append('<td class="%s">%s%s</td>' % (css, html.escape(cell), (' <span class="d">%s</span>' % delta) if delta else ""))
            if value is not None:
                previous = value
        name = row[0][len(SUMMARY_PREFIX):] if row[0].startswith(SUMMARY_PREFIX) else row[0]
        lines.append("| %s | %s | %s |" % (name, row[1], " | ".join(cells)))
        html_rows.append('<tr class="%s"><th>%s</th><td>%s</td>%s</tr>' % ("summary" if row[0].startswith(SUMMARY_PREFIX) else "", html.escape(name),
                                                                          html.escape(row[1]), "".join(html_cells)))
    with open(os.path.join(directory, "report.md"), "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(lines) + "\n")
    page = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Golden packet evaluation</title>
<style>
:root{color-scheme:light dark;--bg:#fff;--fg:#1d1d1f;--line:#d8d8dc;--head:#f1f1f4;--up:#0a7a3b;--down:#b3261e;--muted:#6b6b72}
@media (prefers-color-scheme:dark){:root{--bg:#17171a;--fg:#e8e8ea;--line:#38383d;--head:#242428;--up:#5bd68a;--down:#ff8a80;--muted:#9a9aa2}}
body{margin:16px;background:var(--bg);color:var(--fg);font:14px/1.4 system-ui,sans-serif}
h1{font-size:18px;margin:0 0 4px}p{color:var(--muted);margin:0 0 12px}
.wrap{overflow-x:auto}table{border-collapse:collapse;min-width:100%}
th,td{border:1px solid var(--line);padding:4px 8px;text-align:right;white-space:nowrap}
th:first-child,td:nth-child(2){text-align:left}thead th{background:var(--head);position:sticky;top:0;white-space:normal}
tr.summary th,tr.summary td{background:var(--head);font-weight:600}
.up{color:var(--up)}.down{color:var(--down)}.d{font-size:11px}
</style></head><body>
<h1>Golden packet evaluation</h1>
<p>Score 0 to 100 per case, mean per summary row. Small figures are the change from the column before.</p>
<div class="wrap"><table><thead><tr><th>row</th><th>group</th>@@COLUMNS@@</tr></thead><tbody>
@@ROWS@@
</tbody></table></div></body></html>
"""
    page = page.replace("@@COLUMNS@@", "".join("<th>%s</th>" % html.escape(c) for c in columns)).replace("@@ROWS@@", "\n".join(html_rows))
    with open(os.path.join(directory, "report.html"), "w", encoding="utf-8", newline="\n") as handle:
        handle.write(page)


def main():
    parser = argparse.ArgumentParser(description="Scores the answers of one run over the golden packet cases.")
    parser.add_argument("--cases", required=True, help="cases.json written by the packet generator")
    parser.add_argument("--meta", required=True, help="the meta folder of the golden repository (expected/ is in it)")
    parser.add_argument("--answers", required=True, help="answers/<run-id>: one <case-id>.md per case")
    parser.add_argument("--model", required=True)
    parser.add_argument("--version", required=True, help="RedSquirrel version")
    parser.add_argument("--commit", required=True, help="RedSquirrel commit")
    parser.add_argument("--date", default="")
    parser.add_argument("--results", default="results.csv")
    parser.add_argument("--report-dir", default="")
    arguments = parser.parse_args()
    import datetime
    date = arguments.date or datetime.date.today().isoformat()
    with open(arguments.cases, encoding="utf-8") as handle:
        cases = [c for c in json.load(handle)["cases"] if "error" not in c]
    details = {}
    for case in cases:
        with open(os.path.join(arguments.meta, case["expected"]), encoding="utf-8") as handle:
            key = json.load(handle)
        answer_path = os.path.join(arguments.answers, case["id"] + ".md")
        answer = None
        if os.path.exists(answer_path):
            with open(answer_path, encoding="utf-8", errors="replace") as handle:
                answer = handle.read()
        details[case["id"]] = score_case(answer, key)
    with open(os.path.join(arguments.answers, "scores.json"), "w", encoding="utf-8", newline="\n") as handle:
        json.dump(details, handle, indent=1)
        handle.write("\n")
    header = "%s · %s · %s · %s" % (arguments.model, arguments.version, arguments.commit, date)
    rows = summary_rows(cases, details) + [(c["id"], c["kind"], details[c["id"]].get("score")) for c in cases]
    table, ordered = update_csv(arguments.results, header, rows)
    directory = arguments.report_dir or os.path.dirname(os.path.abspath(arguments.results))
    write_reports(directory, table, ordered)
    answered = sum(1 for d in details.values() if d["answered"])
    print("%s: %d of %d cases answered, mean %s" % (header, answered, len(cases), fmt(mean([d.get("score") for d in details.values()]))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
