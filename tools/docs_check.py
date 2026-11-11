#!/usr/bin/env python3
"""Check docs: every relative Markdown link exists, every cited commit hash is in gitlog_short.txt.

Hashes are checked in the pages written for this refresh (STATUS, phase1, decisions, engineering/*, changes/releases).
Usage: docs_check.py [gitlog_short.txt]
"""
import os, re, sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
DOCS = os.path.join(ROOT, "docs")
LOG = sys.argv[1] if len(sys.argv) > 1 else "/tmp/claude-0/docsin/gitlog_short.txt"
known = {l.split("|")[0] for l in open(LOG, encoding="utf-8") if "|" in l}
HASH_PAGES = ("STATUS.md", "phase1/README.md", "decisions/README.md", "changes/releases.md",
              "engineering/architecture.md", "engineering/places-and-features.md",
              "engineering/conventions-and-style.md", "engineering/build-test-release.md", "README.md")
LINK = re.compile(r"\[[^\]]*\]\(([^)\s]+)\)")
HASH = re.compile(r"\b(?=[0-9a-f]{7}\b)(?=[0-9a-f]*\d)(?=[0-9a-f]*[a-f])[0-9a-f]{7}\b")
bad = 0
for root, _, files in os.walk(DOCS):
    for name in files:
        if not name.endswith(".md"):
            continue
        path = os.path.join(root, name)
        rel = os.path.relpath(path, DOCS).replace(os.sep, "/")
        text = open(path, encoding="utf-8").read()
        no_code = re.sub(r"```.*?```", "", text, flags=re.S)
        for target in LINK.findall(no_code):
            if re.match(r"[a-z]+:", target) or target.startswith("#"):
                continue
            f = target.split("#")[0]
            if f and not os.path.exists(os.path.normpath(os.path.join(root, f))):
                print("BROKEN LINK %s -> %s" % (rel, target)); bad += 1
        if rel in HASH_PAGES:
            for h in sorted(set(HASH.findall(no_code))):
                if h not in known:
                    print("UNKNOWN HASH %s in %s" % (h, rel)); bad += 1
print("problems: %d" % bad)
sys.exit(1 if bad else 0)
