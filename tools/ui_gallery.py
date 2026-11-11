#!/usr/bin/env python3
"""Writes gallery.html: one card per screenshot of a click script.

    python3 tools/ui_gallery.py tests/ui/tour.rsui out/ui-shots-tour [gallery.html]

The card holds the place, the one-line `# comment` right above the `screenshot` step, and the picture. A step that
failed (report.json in the shots folder) is marked. The picture is linked by its file name, so keep gallery.html
next to the PNGs (the default).
"""
import html
import json
import pathlib
import re
import sys


def read_script(path):
    """[(name, comment lines above it)] for every screenshot step, in order."""
    shots = []
    comments = []
    for raw in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#"):
            comments.append(line.lstrip("#").strip())
            continue
        match = re.match(r'screenshot\s+"?([^"\s]+)"?', line)
        if match:
            shots.append((match.group(1), comments))
        comments = []   # a comment belongs to the step right below it
    return shots


def split_comment(text, fallback):
    """'PR, My PRs, Packet: what it shows' -> place 'PR', trail 'PR > My PRs > Packet', sentence."""
    head, colon, rest = text.partition(":")
    if not colon or len(head) > 60:
        return fallback, fallback, text
    parts = [part.strip() for part in head.split(",")]
    return parts[0], " > ".join(parts), rest.strip()


def build(script, shots_folder, output):
    shots_folder = pathlib.Path(shots_folder)
    failed = {}
    report = shots_folder / "report.json"
    if report.exists():
        data = json.loads(report.read_text(encoding="utf-8"))
        for outcome in data if isinstance(data, list) else data.get("outcomes", data.get("steps", [])):
            if not outcome.get("passed", True) and outcome.get("screenshot"):
                failed[outcome["screenshot"]] = outcome.get("detail", "")
    cards = []
    missing = []
    for name, comments in read_script(script):
        file = name if name.endswith(".png") else name + ".png"
        if not (shots_folder / file).exists():
            missing.append(file)
            continue
        comment = comments[-1] if comments else name
        place, trail, sentence = split_comment(comment, name)
        note = ""
        if file in failed:
            note = '<p class="fail">The step failed here: %s</p>' % html.escape(failed[file])
        cards.append(
            '<figure class="card"><figcaption><span class="place">%s</span><span class="trail">%s</span>'
            '<p>%s</p>%s</figcaption><a href="%s"><img loading="lazy" src="%s" alt="%s"></a></figure>'
            % (html.escape(place), html.escape(trail), html.escape(sentence), note, html.escape(file), html.escape(file), html.escape(comment)))
    page = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>RedSquirrel UI gallery</title>
<style>
:root { --bg:#f6f4f1; --card:#fff; --ink:#1d1b19; --muted:#6d655d; --line:#ddd6cd; --accent:#b4531f; --bad:#b3261e; }
@media (prefers-color-scheme: dark) { :root { --bg:#161412; --card:#201d1a; --ink:#f0ebe5; --muted:#a39a90; --line:#38322c; --accent:#e58a54; --bad:#ff8a80; } }
body { margin:0; background:var(--bg); color:var(--ink); font:15px/1.45 system-ui, sans-serif; }
header { padding:24px 16px 8px; max-width:1200px; margin:0 auto; }
h1 { font-size:22px; margin:0 0 4px; } header p { margin:0; color:var(--muted); }
main { max-width:1200px; margin:0 auto; padding:8px 16px 48px; display:grid; gap:20px; grid-template-columns:repeat(auto-fill, minmax(min(100%, 520px), 1fr)); }
.card { margin:0; background:var(--card); border:1px solid var(--line); border-radius:10px; overflow:hidden; }
figcaption { padding:12px 14px 10px; }
.place { display:inline-block; font-weight:600; color:var(--accent); margin-right:8px; }
.trail { color:var(--muted); font-size:13px; }
figcaption p { margin:6px 0 0; }
.fail { color:var(--bad); font-weight:600; }
img { display:block; width:100%; height:auto; border-top:1px solid var(--line); }
</style></head><body>
<header><h1>RedSquirrel UI gallery</h1><p>@COUNT@ screens from @SCRIPT@.@MISSING@</p></header>
<main>
@CARDS@
</main></body></html>
"""
    page = (page.replace("@COUNT@", str(len(cards))).replace("@SCRIPT@", html.escape(pathlib.Path(script).name))
        .replace("@MISSING@", (" Missing pictures: " + html.escape(", ".join(missing)) + ".") if missing else "").replace("@CARDS@", "\n".join(cards)))
    output = pathlib.Path(output) if output else shots_folder / "gallery.html"
    output.write_text(page, encoding="utf-8")
    return output, len(cards), missing


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    path, count, absent = build(sys.argv[1], sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)
    print("%s: %d cards%s" % (path, count, ", missing: " + ", ".join(absent) if absent else ""))
