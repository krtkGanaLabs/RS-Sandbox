"""Runs a question set through `rs ask` and scores it.

    python run.py <rs> <repository folder> <cases.json> [report.md]

A case passes when the answer came from one of the expected entries (when it names any), when one of the expected
names is among the card titles or their variants (within the first `top` cards when it gives one), when one of the expected paths is
among the cards' paths, and when it was understood or not as expected.
"""
import json
import subprocess
import sys
from collections import defaultdict


def ask(rs, folder, question):
    run = subprocess.run([rs, "--repo", folder, "--no-index", "--json", "ask", question], capture_output=True, text=True, timeout=60)
    try:
        return json.loads(run.stdout).get("data") or {}
    except json.JSONDecodeError:
        return {"error": run.stdout + run.stderr}


def check(case, answer):
    problems = []
    cards = answer.get("cards", [])
    if "entries" in case and not any(answer.get("entry", "") == entry for entry in case["entries"]):
        problems.append(f"answered by '{answer.get('entry', '')}'")
    if "any_title" in case:
        shown = cards[: case.get("top", len(cards))]
        titles = [card.get("title", "") for card in shown] + [name for card in shown for name in card.get("variants", [])]
        wanted = case["any_title"]
        if not any(t == w or t.endswith("::" + w) or w.endswith("::" + t) for t in titles for w in wanted):
            problems.append("none of " + ", ".join(wanted[:3]) + (f" in the first {case['top']}" if "top" in case else " in the cards"))
    if "any_path" in case:
        paths = [card.get("path", "") for card in cards] + [answer.get("summary", "")]
        if not any(want in path for path in paths for want in case["any_path"]):
            problems.append("no card in " + case["any_path"][0])
    if "understood" in case and answer.get("understood", True) != case["understood"]:
        problems.append("understood" if answer.get("understood", True) else "not understood")
    return problems


def main():
    rs, folder, cases_file = sys.argv[1], sys.argv[2], sys.argv[3]
    cases = json.load(open(cases_file))["cases"]
    totals = defaultdict(lambda: [0, 0])
    lines = []
    for case in cases:
        answer = ask(rs, folder, case["question"])
        problems = check(case, answer)
        totals[case["kind"]][0] += 0 if problems else 1
        totals[case["kind"]][1] += 1
        if problems:
            lines.append(f"| {case['id']} | {case['question']} | {answer.get('entry', '')} | {'; '.join(problems)} |")
    passed = sum(value[0] for value in totals.values())
    report = [f"# {cases_file}: {passed} of {len(cases)} passed\n", "| kind | passed |", "| --- | --- |"]
    report += [f"| {kind} | {value[0]} / {value[1]} |" for kind, value in sorted(totals.items())]
    report += ["", "| case | question | entry | why |", "| --- | --- | --- | --- |"] + lines
    text = "\n".join(report) + "\n"
    if len(sys.argv) > 4:
        open(sys.argv[4], "w").write(text)
    print(text)


if __name__ == "__main__":
    main()
