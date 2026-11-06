"""Filesystem walk producing SourceFile records.

Hashing every candidate file is what makes re-indexing incremental: the scanner
is the only component that touches the working tree during indexing, and its
output tells the pipeline exactly which files changed.
"""

from __future__ import annotations

import hashlib
import os
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

from redsquirrel.domain.ids import RepoId, file_id
from redsquirrel.domain.models import Language, ParseStatus, SourceFile
from redsquirrel.ingest.ignore import IgnoreRules, language_for
from redsquirrel.logging import get_logger

log = get_logger(__name__)


@dataclass(slots=True)
class ScanResult:
    files: list[SourceFile]
    skipped_too_large: int = 0
    skipped_unreadable: int = 0


def sha256_file(path: Path, chunk: int = 1 << 20) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        while block := fh.read(chunk):
            h.update(block)
    return h.hexdigest()


class RepositoryScanner:
    def __init__(self, rules: IgnoreRules, max_file_bytes: int = 2_000_000) -> None:
        self.rules = rules
        self.max_file_bytes = max_file_bytes

    def scan(self, repo_id_: RepoId, root: Path) -> ScanResult:
        result = ScanResult(files=[])
        for path in self._walk(root):
            # Case is preserved: this path is used to open the file again.
            # Case-insensitive identity is handled by file_id(), which
            # normalises internally, so lookups still work either way.
            rel = str(path.relative_to(root)).replace("\\", "/")
            if not self.rules.accept_file(rel):
                continue
            try:
                stat = path.stat()
                if stat.st_size > self.max_file_bytes:
                    result.skipped_too_large += 1
                    continue
                digest = sha256_file(path)
            except OSError as exc:
                log.warning("unreadable file %s: %s", rel, exc)
                result.skipped_unreadable += 1
                continue
            result.files.append(
                SourceFile(
                    id=file_id(repo_id_, rel),
                    repo_id=repo_id_,
                    rel_path=rel,
                    language=language_for(path),
                    size_bytes=stat.st_size,
                    sha256=digest,
                    mtime_ns=stat.st_mtime_ns,
                    parse_status=ParseStatus.PENDING,
                )
            )
        return result

    def _walk(self, root: Path) -> Iterator[Path]:
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if not self.rules.skip_dir(d)]
            for name in filenames:
                yield Path(dirpath) / name


def read_source(path: Path) -> bytes:
    """Read raw bytes. Decoding is the parser's problem: MSVC codebases commonly
    contain UTF-8-with-BOM and legacy code pages in comments, and a decode error
    should degrade one file rather than abort the run."""
    return path.read_bytes()


def decode_source(data: bytes) -> str:
    for encoding in ("utf-8-sig", "utf-8", "cp1252", "latin-1"):
        try:
            return data.decode(encoding)
        except UnicodeDecodeError:
            continue
    return data.decode("utf-8", errors="replace")
