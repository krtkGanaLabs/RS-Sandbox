#!/usr/bin/env python3
"""What "partial parse" actually costs.

The pipeline records one bit per file: ``root_node.has_error``. On a real
codebase most files set it, which tells you nothing — a single unparseable
macro in a 3,000-line file looks identical to a file the grammar could not read
at all.

This answers the question that bit cannot:

* **Where** are the error regions, and what construct starts them? Grouping the
  first tokens of every ERROR node is usually enough to name the offending
  pattern (``IMGUI_API``, ``template<``, ``operator``...).
* **How much** of each file is inside one? A file that is 0.3% error regions is
  fine; one that is 40% is not being read.
* **Are symbols actually missing?** Extraction is compared against an
  independent, deliberately crude regex scan for definitions. Two parsers that
  disagree are interesting; a tree-sitter count alone proves nothing.

    python scripts/parse_quality.py --repo <path> [--top 25] [--show-misses 15]
"""

from __future__ import annotations

import argparse
import re
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "src"))

from redsquirrel.domain.models import Language  # noqa: E402
from redsquirrel.ingest.ignore import IgnoreRules, language_for  # noqa: E402
from redsquirrel.ingest.parsers.base import get_parser  # noqa: E402
from redsquirrel.config import IndexSettings  # noqa: E402

# An out-of-line definition: `void ns::Class::method(`, `T& Class::make(`.
# Deliberately naive - its value is being wrong in different places than
# tree-sitter is.
_OUT_OF_LINE = re.compile(
    r"^[A-Za-z_][\w:<>,&*\s]*?\b([A-Za-z_]\w*)::([A-Za-z_~]\w*)\s*\(", re.MULTILINE
)
# A free function definition at file scope: `static void Foo(...) {`
_FREE_DEF = re.compile(
    r"^(?:static\s+|inline\s+|constexpr\s+)*[A-Za-z_][\w<>,&*\s]*?\b([A-Za-z_]\w*)\s*\([^;]*\)\s*\{",
    re.MULTILINE,
)


def error_regions(node, source: bytes, out: list) -> None:
    """Collect every ERROR / missing node, depth-first."""
    if node.type == "ERROR" or getattr(node, "is_missing", False):
        text = source[node.start_byte : node.end_byte].decode("utf-8", "replace")
        out.append((node.start_point[0] + 1, node.end_point[0] + 1, text))
        return  # do not descend: the whole region is already accounted for
    for child in node.children:
        error_regions(child, source, out)


def first_token(text: str) -> str:
    stripped = text.strip()
    match = re.match(r"[A-Za-z_]\w*|\S", stripped)
    return match.group(0) if match else "(empty)"


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--show-misses", type=int, default=12)
    args = ap.parse_args()

    settings = IndexSettings()
    rules = IgnoreRules(settings.include_globs, settings.exclude_dirs, settings.exclude_globs)
    root = Path(args.repo)
    parser = get_parser(settings.parser_backend)

    files: list[Path] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        rel = str(path.relative_to(root)).replace("\\", "/")
        if any(rules.skip_dir(part) for part in Path(rel).parts[:-1]):
            continue
        if rules.accept_file(rel):
            files.append(path)

    starters: Counter = Counter()
    clean_density: list[float] = []
    dirty_density: list[float] = []
    worst: list[tuple[float, str, int, int]] = []
    miss_examples: list[tuple[str, str]] = []
    total_missed = 0
    total_regex = 0
    n_clean = n_dirty = 0

    for path in files:
        source = path.read_bytes()
        rel = str(path.relative_to(root)).replace("\\", "/")
        lang = language_for(path)
        if lang is Language.UNKNOWN:
            continue
        parsed = parser.parse(rel, source, lang)

        text = source.decode("utf-8", "replace")
        lines = text.count("\n") + 1
        kb = max(len(source) / 1024.0, 0.001)
        density = len(parsed.symbols) / kb

        regions: list = []
        # Re-parse for the tree; the backend does not hand it back.
        tree = parser._parser.parse(source)  # noqa: SLF001 - diagnostic tool
        error_regions(tree.root_node, source, regions)

        if regions:
            n_dirty += 1
            dirty_density.append(density)
            covered = sum(e - s + 1 for s, e, _ in regions)
            worst.append((100.0 * covered / lines, rel, len(regions), lines))
            for _, _, region_text in regions:
                starters[first_token(region_text)] += 1
        else:
            n_clean += 1
            clean_density.append(density)

        # Independent count of definitions this file plainly contains.
        expected = {m.group(2) for m in _OUT_OF_LINE.finditer(text)}
        expected |= {m.group(1) for m in _FREE_DEF.finditer(text)}
        expected -= {"if", "for", "while", "switch", "return", "sizeof", "catch"}
        found = {s.name for s in parsed.symbols}
        missed = expected - found
        total_regex += len(expected)
        total_missed += len(missed)
        if missed and len(miss_examples) < args.show_misses:
            miss_examples.append((rel, ", ".join(sorted(missed)[:6])))

    def mean(xs: list[float]) -> float:
        return sum(xs) / len(xs) if xs else 0.0

    print(f"\n{len(files)} files parsed from {root}")
    print(f"  clean   {n_clean:>4}      partial {n_dirty:>4}")

    # Comparing mean symbol density between the clean and partial sets is
    # meaningless: the clean set is mostly small headers and the partial set is
    # mostly large implementation files, so the partial set legitimately scores
    # higher. What matters is how much of each file the grammar could not read.
    buckets = [(50.0, "largely unparsed  (>50% of lines)"),
               (10.0, "substantial       (10-50%)"),
               (1.0, "minor             (1-10%)"),
               (0.0, "trivial           (<1%)")]
    print("\n  how much of each file is inside an error region")
    remaining = sorted(worst, reverse=True)
    for threshold, label in buckets:
        group = [w for w in remaining if w[0] >= threshold]
        remaining = [w for w in remaining if w[0] < threshold]
        print(f"    {label:<36} {len(group):>4} files")
    unread = sum(int(pct / 100.0 * lines) for pct, _, _, lines in worst if pct >= 50.0)
    print(f"    lines in largely-unparsed files:     {unread:>4}")

    print(f"\nwhat starts an error region  (top {args.top})")
    for token, count in starters.most_common(args.top):
        print(f"  {count:>6}  {token}")

    print("\nfiles with the largest share of lines inside an error region")
    for pct, rel, count, lines in sorted(worst, reverse=True)[:12]:
        print(f"  {pct:5.1f}%  {rel:<55} {count:>4} regions / {lines:>5} lines")

    print(f"\nindependent regex cross-check")
    print(f"  definitions the regex found:      {total_regex}")
    print(f"  of those, not extracted:          {total_missed}"
          f"  ({100.0 * total_missed / max(total_regex, 1):.1f}%)")
    if miss_examples:
        print("  examples (regex saw these, the parser did not):")
        for rel, names in miss_examples:
            print(f"    {rel:<50} {names}")


if __name__ == "__main__":
    main()
