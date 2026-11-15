#!/usr/bin/env python3
"""Mutation sweep: find what the unit tests do not catch.

Applies ONE mutation at a time to a source file, rebuilds only the test target (incremental), runs a gtest filter
with a timeout, and records killed / survived / compile-error. The file is always restored (try/finally, signal
handlers, atexit, and `git checkout --` after every mutant). Results go to tools/mutation/results/<date>.md.

Mutation operators (regex based; comments and string/char literals are masked out first):
  eq      ==  <->  !=
  rel     <  ->  <=,  <=  ->  <,  >  ->  >=,  >=  ->  >
  logic   &&  <->  ||
  ret     return true;  <->  return false;
  const   integer constant  +1 / -1
  guard   remove a `return ...;` (the early return of an unbraced `if (...) return ...;` guard)
  swap    swap the first two arguments of a call when both are plain identifiers/members
          (when the types differ the mutant fails to compile and is reported as compile-error)

Usage:
  sweep.py --spec RSCore/Git/RedSquirrelGitStatus.cpp='*Git*' --spec RSCore/Flow/RedSquirrelFlowGraph.cpp='*Flow*' \
           --budget 40 --seed 7 --build-dir /tmp/claude-0/kscale/build
  sweep.py --list --spec FILE=x          # count candidates per operator only
  sweep.py --only-line 120 --spec ...    # re-run just the mutants on one source line (prove a new test kills them)

Tests that already fail on the unmutated tree are found by a baseline run and excluded from the filter, so they
cannot "kill" every mutant. The budget is split evenly across the specs; mutants that do not compile are replaced by
further candidates (up to 3x the share), so the kill rate is over mutants that really ran.
"""
import argparse
import atexit
import datetime
import os
import random
import re
import signal
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))


# ---------------------------------------------------------------- masking / candidate discovery

def mask(text):
    """Replace comments and string/char literals by spaces (same length, newlines kept)."""
    out = list(text)
    i, n = 0, len(text)

    def blank(a, b):
        for k in range(a, b):
            if text[k] != "\n":
                out[k] = " "

    while i < n:
        c = text[i]
        two = text[i:i + 2]
        if two == "//":
            j = text.find("\n", i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
        elif two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            blank(i, j)
            i = j
        elif c == "R" and text[i:i + 2] == 'R"' and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            m = re.match(r'R"([^(\s]{0,16})\(', text[i:])
            if m:
                end = text.find(")" + m.group(1) + '"', i)
                j = n if end < 0 else end + len(m.group(1)) + 2
                blank(i, j)
                i = j
            else:
                i += 1
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            if c == "'" and j - i > 6:   # a digit separator (1'000), not a char literal
                i += 1
                continue
            blank(i, j)
            i = j
        else:
            i += 1
    return "".join(out)


def line_of(text, pos):
    return text.count("\n", 0, pos) + 1


def find_candidates(text):
    """Return a list of dicts: kind, start, end, repl (replacement text for text[start:end])."""
    m = mask(text)
    cands = []

    def add(kind, s, e, repl):
        cands.append({"kind": kind, "start": s, "end": e, "repl": repl})

    pp = set()   # preprocessor lines are not mutated
    for mm in re.finditer(r"^[ \t]*#[^\n]*", m, re.M):
        pp.update(range(mm.start(), mm.end()))

    for mm in re.finditer(r"(?<![=!<>+\-*/%&|^])(==|!=)(?!=)", m):
        if mm.start() not in pp:
            add("eq", mm.start(), mm.end(), "!=" if mm.group(1) == "==" else "==")
    # relational operators only with spaces on both sides and an operand-looking left side (not templates / streams)
    for mm in re.finditer(r"(?<=[\w\)\]]) (<=|>=|<|>) (?=[\w\(\-!*&])", m):
        op = mm.group(1)
        s = mm.start(1)
        if s not in pp:
            add("rel", s, s + len(op), {"<": "<=", "<=": "<", ">": ">=", ">=": ">"}[op])
    for mm in re.finditer(r"(&&|\|\|)", m):
        if mm.start() not in pp:
            add("logic", mm.start(), mm.end(), "||" if mm.group(1) == "&&" else "&&")
    for mm in re.finditer(r"\breturn\s+(true|false)\s*;", m):
        add("ret", mm.start(1), mm.end(1), "false" if mm.group(1) == "true" else "true")
    for mm in re.finditer(r"(?<![\w.'\"])(\d+)(?![\w.'])", m):
        s, e = mm.start(1), mm.end(1)
        if s in pp or m[s - 1:s] in ("x", "X"):
            continue
        v = int(mm.group(1))
        for d in (1, -1):
            if v + d >= 0:
                add("const", s, e, str(v + d))
    for mm in re.finditer(r"\breturn\b[^;{}]*;", m):
        pre = m[max(0, mm.start() - 400):mm.start()]
        if re.search(r"\bif\s*\([^{};]*\)\s*$", pre):
            add("guard", mm.start(), mm.end(), ";")
    skip = {"if", "while", "for", "switch", "return", "sizeof", "static_cast", "defined"}
    for mm in re.finditer(r"\b([A-Za-z_]\w*)\(\s*([A-Za-z_][\w.]*)(\s*,\s*)([A-Za-z_][\w.]*)\s*[,)]", m):
        if mm.group(1) in skip or mm.group(2) == mm.group(4):
            continue
        add("swap", mm.start(2), mm.end(4), mm.group(4) + mm.group(3) + mm.group(2))
    return cands


# ---------------------------------------------------------------- build / test

def run(cmd, timeout, cwd=None):
    try:
        p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, text=True,
                           errors="replace")
        return p.returncode, p.stdout, False
    except subprocess.TimeoutExpired as e:
        out = e.stdout if isinstance(e.stdout, str) else ""
        return -1, out, True


def build(args):
    rc, out, to = run(["ninja", "-C", args.build_dir, args.target], args.build_timeout)
    return rc == 0 and not to, out


def run_tests(args, flt):
    exe = os.path.join(args.build_dir, args.target)
    return run([exe, f"--gtest_filter={flt}"], args.timeout, cwd=args.build_dir)


def baseline_failures(args, flt):
    rc, out, to = run_tests(args, flt)
    if to:
        sys.exit(f"baseline run of {flt!r} timed out")
    if rc == 0:
        return []
    return sorted(set(re.findall(r"^\[  FAILED  \] ([\w./]+)\s*$", out, re.M)))


# ---------------------------------------------------------------- restore guarantees

class Restorer:
    def __init__(self):
        self.files = {}   # abs path -> original text

    def track(self, path, text):
        self.files[path] = text

    def restore(self):
        for path, text in self.files.items():
            try:
                with open(path, "w", newline="") as f:
                    f.write(text)
                subprocess.run(["git", "checkout", "--", path], cwd=ROOT, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
            except Exception as e:   # never raise from the restore
                print(f"RESTORE FAILED for {path}: {e}", file=sys.stderr)


RESTORER = Restorer()


def _on_signal(signum, frame):
    RESTORER.restore()
    raise KeyboardInterrupt


# ---------------------------------------------------------------- sampling and running

def sample_evenly(cands, n, rng):
    """One random pick per position bucket (spread over the file); the rest, shuffled, is the reserve."""
    if not cands:
        return [], []
    cands = sorted(cands, key=lambda c: c["start"])
    n = min(n, len(cands))
    picked = []
    for b in range(n):
        lo = b * len(cands) // n
        hi = max(lo + 1, (b + 1) * len(cands) // n)
        picked.append(rng.choice(cands[lo:hi]))
    rest = [c for c in cands if not any(c is p for p in picked)]
    rng.shuffle(rest)
    return picked, rest


def mutate_one(args, path, text, cand, flt):
    with open(path, "w", newline="") as f:
        f.write(text[:cand["start"]] + cand["repl"] + text[cand["end"]:])
    t0 = time.time()
    ok, bout = build(args)
    if not ok:
        err = next((l for l in bout.splitlines() if "error:" in l or "FAILED" in l), "build failed")[:160]
        return "compile-error", err, time.time() - t0
    rc, tout, to = run_tests(args, flt)
    if to:
        return "killed", "timeout (hang)", time.time() - t0
    if rc != 0:
        failed = re.findall(r"^\[  FAILED  \] ([\w./]+)\s*$", tout, re.M)
        return "killed", (failed[0] if failed else f"exit {rc}"), time.time() - t0
    return "survived", "", time.time() - t0


def sweep_file(args, rel, flt, share, rng):
    path = os.path.join(ROOT, rel)
    st = subprocess.run(["git", "status", "--porcelain", "--", rel], cwd=ROOT, stdout=subprocess.PIPE, text=True).stdout
    if st.strip():
        sys.exit(f"{rel} has uncommitted changes; commit or stash first")
    with open(path, newline="") as f:
        text = f.read()
    RESTORER.track(path, text)
    base_fail = baseline_failures(args, flt)
    eff = flt
    if base_fail:
        eff = flt + (":" if "-" in flt else "-") + ":".join(base_fail)
    cands = find_candidates(text)
    if args.only_line:
        picked = [c for c in cands if line_of(text, c["start"]) in args.only_line]
        reserve = []
        share = len(picked)
    else:
        picked, reserve = sample_evenly(cands, share, rng)
    results, ran, tries = [], 0, 0
    queue = list(picked)
    try:
        while queue and ran < share and tries < max(share * 3, 1):
            cand = queue.pop(0)
            tries += 1
            ln = line_of(text, cand["start"])
            src = text.splitlines()[ln - 1].strip()
            orig = text[cand["start"]:cand["end"]]
            status, detail, secs = mutate_one(args, path, text, cand, eff)
            with open(path, "w", newline="") as f:   # restore after every mutant
                f.write(text)
            subprocess.run(["git", "checkout", "--", path], cwd=ROOT, stdout=subprocess.DEVNULL)
            results.append({"line": ln, "src": src, "orig": orig, "repl": cand["repl"], "kind": cand["kind"],
                            "status": status, "detail": detail, "secs": secs})
            print(f"  {rel}:{ln} [{cand['kind']}] {orig!r} -> {cand['repl']!r}: {status} {detail} ({secs:.0f}s)",
                  flush=True)
            if status != "compile-error":
                ran += 1
            if not args.only_line and reserve and (not queue or status == "compile-error") and ran < share:
                queue.append(reserve.pop(0))
    finally:
        with open(path, "w", newline="") as f:
            f.write(text)
        subprocess.run(["git", "checkout", "--", path], cwd=ROOT, stdout=subprocess.DEVNULL)
    return results, base_fail, eff


def write_report(args, per_file, outpath):
    lines = [f"# Mutation sweep {datetime.date.today().isoformat()}", "",
             f"seed {args.seed}, budget {args.budget}, build `{args.build_dir}`, target `{args.target}`, "
             f"per-run timeout {args.timeout}s", "",
             "| file | filter | killed | survived | compile-error | kill rate |", "|---|---|---|---|---|---|"]
    for rel, (flt, res, base_fail, eff) in per_file.items():
        k = sum(r["status"] == "killed" for r in res)
        s = sum(r["status"] == "survived" for r in res)
        c = sum(r["status"] == "compile-error" for r in res)
        rate = f"{100 * k / (k + s):.0f}% ({k}/{k + s})" if k + s else "n/a"
        lines.append(f"| `{rel}` | `{flt}` | {k} | {s} | {c} | {rate} |")
    for rel, (flt, res, base_fail, eff) in per_file.items():
        lines += ["", f"## {rel}", ""]
        if base_fail:
            lines += [f"Baseline failures excluded from the filter: {', '.join(base_fail)}", ""]
        surv = [r for r in res if r["status"] == "survived"]
        if surv:
            lines += ["Survivors (file:line, original -> mutant):", ""]
            for r in surv:
                lines.append(f"- `{rel}:{r['line']}` [{r['kind']}] `{r['orig']}` -> `{r['repl']}` in `{r['src']}`")
        else:
            lines.append("No survivors.")
        ce = [r for r in res if r["status"] == "compile-error"]
        if ce:
            lines += ["", f"Compile errors (not counted): lines {', '.join(str(r['line']) for r in ce)}"]
    os.makedirs(os.path.dirname(outpath), exist_ok=True)
    with open(outpath, "w") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--spec", action="append", required=True, metavar="FILE=GTEST_FILTER",
                    help="source file (repo relative) and the gtest filter that covers it; repeatable")
    ap.add_argument("--budget", type=int, default=40, help="total mutants, split evenly across specs")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--build-dir", default="/tmp/claude-0/kscale/build")
    ap.add_argument("--target", default="RSCoreTests")
    ap.add_argument("--timeout", type=int, default=120, help="seconds for one filtered test run")
    ap.add_argument("--build-timeout", type=int, default=600)
    ap.add_argument("--out", default=None, help="report path (default tools/mutation/results/<date>.md)")
    ap.add_argument("--list", action="store_true", help="only count candidates per operator")
    ap.add_argument("--only-line", type=int, action="append", default=[], help="run every mutant on this source line")
    args = ap.parse_args()

    specs = []
    for s in args.spec:
        rel, _, flt = s.partition("=")
        if not flt:
            ap.error(f"bad --spec {s!r}")
        specs.append((rel, flt))
    if args.list:
        for rel, _ in specs:
            with open(os.path.join(ROOT, rel), newline="") as f:
                cs = find_candidates(f.read())
            kinds = {}
            for c in cs:
                kinds[c["kind"]] = kinds.get(c["kind"], 0) + 1
            print(rel, len(cs), kinds)
        return 0

    atexit.register(RESTORER.restore)
    signal.signal(signal.SIGINT, _on_signal)
    signal.signal(signal.SIGTERM, _on_signal)
    rng = random.Random(args.seed)
    share = max(1, args.budget // len(specs))
    per_file = {}
    outpath = args.out or os.path.join(ROOT, "tools", "mutation", "results", datetime.date.today().isoformat() + ".md")
    try:
        for rel, flt in specs:
            print(f"== {rel} ({flt}), {share} mutants", flush=True)
            res, base_fail, eff = sweep_file(args, rel, flt, share, rng)
            per_file[rel] = (flt, res, base_fail, eff)
            write_report(args, per_file, outpath)   # rewritten after each file so an interrupt keeps partial results
    finally:
        RESTORER.restore()
        ok, _ = build(args)   # leave the build directory matching the restored tree
        print("rebuilt clean tree:", "ok" if ok else "FAILED")
    print("report:", outpath)
    return 0


if __name__ == "__main__":
    sys.exit(main())
