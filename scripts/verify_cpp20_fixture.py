#!/usr/bin/env python3
"""Verify hybrid parser/resolver coverage against the MSVC C++20 fixture."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "src"))

from cairn.domain.ids import RepoId, file_id  # noqa: E402
from cairn.ingest.ignore import IgnoreRules, language_for  # noqa: E402
from cairn.ingest.parsers.libclang_cpp import HybridCppParser  # noqa: E402
from cairn.ingest.resolver import Resolver  # noqa: E402
from cairn.config import IndexSettings  # noqa: E402


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", required=True)
    parser.add_argument("--minimum-symbol-ratio", type=float, default=0.70)
    parser.add_argument("--minimum-call-ratio", type=float, default=0.45)
    args = parser.parse_args()

    root = Path(args.repo).resolve()
    truth = json.loads((root / "cairn-ground-truth.json").read_text(encoding="utf-8"))
    settings = IndexSettings()
    rules = IgnoreRules(settings.include_globs, settings.exclude_dirs, settings.exclude_globs)
    backend = HybridCppParser(root=root)
    repo_id = RepoId("cpp20-fixture")
    parsed = {}
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        rel_path = path.relative_to(root).as_posix()
        if any(rules.skip_dir(part) for part in Path(rel_path).parts[:-1]):
            continue
        if not rules.accept_file(rel_path):
            continue
        parsed[rel_path] = backend.parse(rel_path, path.read_bytes(), language_for(path))

    file_ids = {rel_path: file_id(repo_id, rel_path) for rel_path in parsed}
    resolver = Resolver(repo_id)
    index = resolver.build_index(parsed, file_ids)
    graph = resolver.resolve(parsed, index)
    qname_by_id = {
        record.id: record.qualified_name
        for records in index.by_qname.values()
        for record in records
    }
    symbols = set(index.by_qname)
    calls = {
        (qname_by_id.get(edge["caller_key"], ""), qname_by_id.get(edge["callee_key"], ""))
        for edge in graph.calls
    }
    inherits = {
        (qname_by_id.get(edge["derived_key"], ""), qname_by_id.get(edge["base_key"], ""))
        for edge in graph.inherits
    }
    expected_symbols = set(truth["expected_symbols"])
    expected_calls = {tuple(item) for item in truth["expected_calls"]}
    expected_inherits = {tuple(item) for item in truth["expected_inheritance"]}
    matched_symbols = expected_symbols & symbols
    matched_calls = expected_calls & calls
    matched_inherits = expected_inherits & inherits
    backends: dict[str, int] = {}
    for item in parsed.values():
        backends[item.backend] = backends.get(item.backend, 0) + 1

    report = {
        "files": len(parsed),
        "symbols": len(symbols),
        "calls": len(calls),
        "unresolved_calls": graph.unresolved_calls,
        "backends": backends,
        "expected": {
            "symbols": f"{len(matched_symbols)}/{len(expected_symbols)}",
            "calls": f"{len(matched_calls)}/{len(expected_calls)}",
            "inheritance": f"{len(matched_inherits)}/{len(expected_inherits)}",
        },
        "missing_symbols": sorted(expected_symbols - symbols),
        "missing_calls": sorted(expected_calls - calls),
        "missing_inheritance": sorted(expected_inherits - inherits),
    }
    print(json.dumps(report, indent=2))
    symbol_ratio = len(matched_symbols) / max(1, len(expected_symbols))
    call_ratio = len(matched_calls) / max(1, len(expected_calls))
    if symbol_ratio < args.minimum_symbol_ratio or call_ratio < args.minimum_call_ratio:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
