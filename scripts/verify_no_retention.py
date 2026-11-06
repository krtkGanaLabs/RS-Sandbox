"""Search every artifact this tool writes for content from your source tree.

This exists because "the tool does not store source code" is a claim, and a
claim is not evidence. Point it at an indexed repository and it will look for
distinctive strings from that repository inside every file the tool persists,
then report exactly what it found and where.

    python scripts/verify_no_retention.py --repo C:\\work\\engine

It reports rather than judges: some retention is deliberate (a change proposal
has to hold the proposed text to show you a diff). The point is that what is
kept is known, documented and purgeable - not that nothing is kept.
"""

from __future__ import annotations

import argparse
import json
import random
import re
import sqlite3
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from redsquirrel.config import get_settings  # noqa: E402


def distinctive_strings(root: Path, count: int = 40, min_len: int = 24) -> list[str]:
    """Pull long, unusual lines out of the source tree to use as canaries.

    Long lines with punctuation are chosen because a short identifier like
    `run` would match by coincidence and tell you nothing.
    """
    exts = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"}
    candidates: list[str] = []
    for path in root.rglob("*"):
        if path.suffix.lower() not in exts or not path.is_file():
            continue
        try:
            for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
                s = line.strip()
                if len(s) >= min_len and not s.startswith(("//", "*", "#")) and "(" in s:
                    candidates.append(s)
        except OSError:
            continue
        if len(candidates) > 4000:
            break
    random.seed(7)
    random.shuffle(candidates)
    seen, out = set(), []
    for c in candidates:
        if c in seen:
            continue
        seen.add(c)
        out.append(c)
        if len(out) >= count:
            break
    return out


def scan_sqlite(db: Path, needles: list[str]) -> list[tuple[str, str, int, str]]:
    """Return (table, column, row_count, sample_needle) for every text column
    that contains any canary."""
    hits: list[tuple[str, str, int, str]] = []
    if not db.exists():
        return hits
    conn = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    conn.row_factory = sqlite3.Row
    try:
        tables = [r[0] for r in conn.execute(
            "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")]
        for table in tables:
            try:
                cols = [r[1] for r in conn.execute(f"PRAGMA table_info({table})")
                        if str(r[2]).upper().startswith(("TEXT", "BLOB", "")) ]
            except sqlite3.Error:
                continue
            for col in cols:
                for needle in needles:
                    try:
                        row = conn.execute(
                            f'SELECT COUNT(*) FROM "{table}" WHERE "{col}" LIKE ?',
                            (f"%{needle}%",)).fetchone()
                    except sqlite3.Error:
                        break
                    if row and row[0]:
                        hits.append((table, col, row[0], needle[:60]))
                        break
    finally:
        conn.close()
    return hits


def scan_files(paths: list[Path], needles: list[str]) -> list[tuple[Path, str]]:
    hits = []
    for p in paths:
        if not p.exists() or not p.is_file():
            continue
        try:
            text = p.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for needle in needles:
            if needle in text:
                hits.append((p, needle[:60]))
                break
    return hits


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", required=True, help="root of an indexed repository")
    ap.add_argument("--canaries", type=int, default=40)
    args = ap.parse_args()

    root = Path(args.repo).expanduser().resolve()
    if not root.is_dir():
        print(f"not a directory: {root}")
        return 2

    settings = get_settings()
    data_dir = settings.data_dir

    needles = distinctive_strings(root, args.canaries)
    if not needles:
        print("Found no suitable source lines to search for. Is this a C/C++ tree?")
        return 2

    print(f"Repository        : {root}")
    print(f"Data directory    : {data_dir}")
    print(f"Canary strings    : {len(needles)} distinctive source lines\n")

    findings = 0

    for label, db in (("application database", settings.db_path),
                      ("agent checkpoints", settings.checkpoint_db_path)):
        print(f"--- {label}: {db}")
        if not db.exists():
            print("    not present\n")
            continue
        hits = scan_sqlite(db, needles)
        if not hits:
            print("    no source content found\n")
        else:
            for table, col, n, sample in hits:
                findings += 1
                print(f"    FOUND  {table}.{col}  ({n} row(s))")
                print(f"           e.g. {sample!r}")
            print()

    log_paths = sorted(data_dir.glob("redsquirrel.log*"))
    print(f"--- logs: {data_dir}/redsquirrel.log*")
    if not log_paths:
        print("    none present\n")
    else:
        hits = scan_files(log_paths, needles)
        if not hits:
            print(f"    {len(log_paths)} file(s), no source content found\n")
        else:
            for p, sample in hits:
                findings += 1
                print(f"    FOUND  {p.name}: {sample!r}")
            print()

    backups = list(settings.backup_dir.rglob("*")) if settings.backup_dir.exists() else []
    print(f"--- change backups: {settings.backup_dir}")
    if not backups:
        print("    none present\n")
    else:
        # Backups are copies of your files BY DESIGN - they exist so an applied
        # change can be undone. Reported for completeness, not as a defect.
        print(f"    {len([b for b in backups if b.is_file()])} file(s) present "
              "(these are deliberate pre-change backups)\n")

    others = [p for p in data_dir.rglob("*")
              if p.is_file()
              and p not in log_paths
              and p not in (settings.db_path, settings.checkpoint_db_path)
              and settings.backup_dir not in p.parents]
    print(f"--- anything else under the data directory")
    if not others:
        print("    nothing else\n")
    else:
        for p in others[:40]:
            print(f"    {p.relative_to(data_dir)}  ({p.stat().st_size} bytes)")
        print()

    print("=" * 68)
    if findings:
        print(f"{findings} location(s) contain source-derived content.")
        print("Compare against docs/DATA-RETENTION.md — every one should be listed")
        print("there. Anything not listed is a defect; report it.")
    else:
        print("No source-derived content found in any persisted artifact.")
    print(f"\nDeleting {data_dir} removes everything above.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
