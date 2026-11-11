#!/usr/bin/env python3
"""Writes a DRAFT rules.json with one guideline card per rule-like bullet of Markdown pages.

    python3 tools/guidelines_draft.py docs/style.md docs/process.md [--out .redsquirrel/rules.draft.json]
        [--doc "Style guide"] [--url https://wiki.example.invalid/style] [--prefix G]

Headings are the sections: a card's source is {doc, section, url}, where section is the heading's number when it has
one ("3.2 Naming" gives "3.2") and the heading's text otherwise; doc is the page's first # heading unless --doc names it. A bullet is rule-like when it says what to do or not
to do ("must", "should", "never", "avoid", "prefer", or it starts with a verb such as "Use" or "Keep").

The draft never invents checks: every card is `checkable: false` with an empty `checks` list, and `rules` is empty.
A person reads the draft, fixes the ids, titles and tags, writes the checks that can be automated, and saves it as
.redsquirrel/rules.json (see docs/rules/Guidelines.md). Nothing is sent anywhere.
"""
import argparse
import json
import pathlib
import re
import sys

MODAL = re.compile(r"\b(must|must not|shall|should|should not|never|always|avoid|prefer|do not|don't|required|forbidden|not allowed|only)\b",
                   re.IGNORECASE)
IMPERATIVE = {"use", "keep", "name", "write", "add", "put", "return", "make", "check", "wrap", "mark", "give", "split", "prefer", "avoid",
              "pass", "log", "lock", "join", "test", "document", "link", "start", "end", "limit", "declare", "include", "own", "free"}
HEADING = re.compile(r"^(#{1,6})\s+(.*?)\s*#*\s*$")
BULLET = re.compile(r"^(\s*)([-*+]|\d+[.)])\s+(.*)$")
NUMBERED_HEADING = re.compile(r"^(\d+(?:\.\d+)*)\.?\s+(.*)$")

# Words in a heading or a bullet that suggest a tag. A card keeps at most three tags; the person adjusts them.
TAG_WORDS = [
    ("naming", ("name", "naming", "identifier", "prefix", "suffix", "case")),
    ("threading", ("thread", "mutex", "lock", "atomic", "concurren", "async", "race")),
    ("ui", ("ui", "button", "dialog", "window", "widget", "label", "screen")),
    ("process", ("commit", "branch", "pull request", "review", "work item", "merge", "process")),
    ("testing", ("test", "mock", "coverage")),
    ("errors", ("error", "exception", "catch", "fail", "log")),
    ("memory", ("memory", "pointer", "new", "delete", "owner", "lifetime")),
    ("includes", ("include", "header")),
    ("style", ("format", "brace", "indent", "comment", "style")),
]


def slug(text):
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")


def tags_for(heading, bullet):
    found = []
    for words in (heading.lower(), bullet.lower()):   # the heading's tags come first
        for tag, keys in TAG_WORDS:
            if tag not in found and any(re.search(r"\b" + re.escape(key), words) for key in keys):
                found.append(tag)
    if not found and heading:
        found.append(slug(heading)[:24] or "general")
    return found[:3] or ["general"]


def rule_like(text):
    words = text.split()
    if not words:
        return False
    first = re.sub(r"[^a-z']", "", words[0].lower())
    return bool(MODAL.search(text)) or first in IMPERATIVE


def clean(text):
    # Markdown emphasis and links read as plain text on a card.
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)
    text = re.sub(r"(\*\*|__|\*|_)(.+?)\1", r"\2", text)
    return " ".join(text.split())


def title_of(text):
    sentence = re.split(r"(?<=[.!?])\s", text, maxsplit=1)[0].rstrip(".")
    return (sentence[:77] + "...") if len(sentence) > 80 else sentence


def code_of(heading):
    letters = re.sub(r"[^A-Za-z]", "", heading).upper()
    return (letters[:3] or "GEN").ljust(3, "X")


FENCE = re.compile(r"^\s{0,3}(`{3,}|~{3,})")


def page_lines(path):
    """The page's lines without a YAML front matter block (--- ... --- or ... at the very top). A byte order mark and
    bytes that are not UTF-8 never stop the draft."""
    lines = pathlib.Path(path).read_text(encoding="utf-8-sig", errors="replace").splitlines()
    if lines and lines[0].strip() == "---":
        for index in range(1, len(lines)):
            if lines[index].strip() in ("---", "..."):
                return lines[index + 1:]
    return lines


def read_bullets(path):
    """[(section, heading text, bullet text)] for every bullet outside code blocks; continuation lines are joined, and
    a nested bullet carries its parent bullet's text as context."""
    items = []
    section = ""
    heading = ""
    fence = None          # the opening fence ("```", "~~~~"), closed only by the same character at least as long
    current = None
    parents = []          # [(indent, text)] of the open bullets above the current one
    for raw in page_lines(path):
        match = FENCE.match(raw)
        if match:
            marker = match.group(1)
            if fence is None:
                fence = marker
            elif marker[0] == fence[0] and len(marker) >= len(fence) and raw.strip() == marker:
                fence = None
            current = None
            continue
        if fence is not None:
            continue
        match = HEADING.match(raw)
        if match:
            current = None
            parents = []
            heading = clean(match.group(2))
            numbered = NUMBERED_HEADING.match(heading)
            section = numbered.group(1) if numbered else heading
            heading = numbered.group(2) if numbered else heading
            continue
        match = BULLET.match(raw)
        if match:
            indent = len(match.group(1).expandtabs(4))
            while parents and parents[-1][0] >= indent:
                parents.pop()
            context = parents[-1][1] if parents else ""
            current = [section, heading, match.group(3).strip(), context]
            items.append(current)
            parents.append((indent, current))
            continue
        if current is not None and raw.strip() and raw.startswith((" ", "\t")):
            current[2] += " " + raw.strip()
        elif not raw.strip():
            current = None
    result = []
    for section, heading, text, context in items:
        parent = clean(context[2]) if context else ""
        result.append((section, heading, clean(text), parent))
    return result


def page_title(path):
    """The page's first level-one heading, else its file name."""
    for raw in page_lines(path):
        match = HEADING.match(raw)
        if match and len(match.group(1)) == 1:
            return clean(match.group(2))
    return pathlib.Path(path).stem.replace("_", " ").replace("-", " ")


def draft(pages, doc, url, prefix):
    cards = []
    counters = {}
    used = set()
    for page in pages:
        page_doc = doc or page_title(page)
        for section, heading, text, parent in read_bullets(page):
            if not rule_like(text):
                continue
            code = code_of(heading or page_doc)
            counters[code] = counters.get(code, 0) + 1
            card_id = "%s-%s-%02d" % (prefix, code, counters[code])
            while card_id in used:
                counters[code] += 1
                card_id = "%s-%s-%02d" % (prefix, code, counters[code])
            used.add(card_id)
            source = {"doc": page_doc, "section": section}
            if url:
                source["url"] = url + ("#" + slug(heading) if heading else "")
            body = text + ("\n\nUnder: " + parent if parent else "")
            cards.append({"id": card_id, "title": title_of(text), "text": body, "tags": tags_for(heading, text + " " + parent), "source": source,
                          "checkable": False, "checks": []})
    return {"$schema": "rs-schema/rules.schema.json", "version": 1, "draft": True, "rules": [], "guidelines": cards}


def main(argv):
    parser = argparse.ArgumentParser(description="Draft guideline cards (rules.json) from Markdown pages; never invents checks.")
    parser.add_argument("pages", nargs="+", help="Markdown files; headings are the sections")
    parser.add_argument("--out", help="the draft to write; default: standard output")
    parser.add_argument("--doc", help="the document name every card cites; default: each page's first # heading, else its file name")
    parser.add_argument("--url", help="a link to the page; the heading is added as #anchor")
    parser.add_argument("--prefix", default="G", help="the first part of every card id (default G: G-NAM-01)")
    options = parser.parse_args(argv)
    if not re.match(r"^[A-Za-z][A-Za-z0-9]*$", options.prefix):
        parser.error("--prefix must be letters and digits, starting with a letter (G, TEAM1): card ids are <prefix>-ABC-01")
    for page in options.pages:
        if not pathlib.Path(page).is_file():
            parser.error("no such file: " + page)
    result = draft(options.pages, options.doc, options.url, options.prefix)
    text = json.dumps(result, indent=2, ensure_ascii=False) + "\n"
    if options.out:
        pathlib.Path(options.out).write_text(text, encoding="utf-8")
        print("%d guideline cards written to %s (draft: fill in checks by hand)" % (len(result["guidelines"]), options.out), file=sys.stderr)
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
