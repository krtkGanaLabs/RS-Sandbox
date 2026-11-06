"""Logging setup. Console + a rotating file under the data dir.

Nothing here ships logs anywhere; on a proprietary codebase the log itself is
sensitive, so file paths and snippets stay on the machine that produced them.
"""

from __future__ import annotations

import logging
import logging.handlers
from pathlib import Path

_CONFIGURED = False


def configure_logging(level: str = "INFO", data_dir: Path | None = None) -> None:
    global _CONFIGURED
    if _CONFIGURED:
        return
    fmt = "%(asctime)s %(levelname)-7s %(name)-28s %(message)s"
    root = logging.getLogger()
    root.setLevel(level.upper())

    console = logging.StreamHandler()
    console.setFormatter(logging.Formatter(fmt))
    root.addHandler(console)

    if data_dir is not None:
        data_dir.mkdir(parents=True, exist_ok=True)
        fileh = logging.handlers.RotatingFileHandler(
            data_dir / "redsquirrel.log", maxBytes=8_000_000, backupCount=3, encoding="utf-8"
        )
        fileh.setFormatter(logging.Formatter(fmt))
        root.addHandler(fileh)

    _CONFIGURED = True


def get_logger(name: str) -> logging.Logger:
    return logging.getLogger(name)
