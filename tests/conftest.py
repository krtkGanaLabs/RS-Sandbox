from __future__ import annotations

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from redsquirrel.storage.engine import Database  # noqa: E402
from redsquirrel.storage.migrator import migrate  # noqa: E402


@pytest.fixture()
def db(tmp_path: Path) -> Database:
    database = Database(tmp_path / "test.db")
    migrate(database)
    return database


@pytest.fixture()
def sample_repo(tmp_path: Path) -> Path:
    root = tmp_path / "repo"
    (root / "core").mkdir(parents=True)
    (root / "core" / "session.h").write_text(
        """#pragma once
namespace net {

class Transport {
public:
    virtual void send(int bytes);
};

class SessionManager : public Transport {
public:
    void reconnect();
    void send(int bytes) override;
private:
    int attempts_;
};

}  // namespace net
""",
        encoding="utf-8",
    )
    (root / "core" / "session.cpp").write_text(
        """#include "core/session.h"

namespace net {

void SessionManager::reconnect() {
    attempts_ = 0;
    send(0);
}

void SessionManager::send(int bytes) {
    Transport::send(bytes);
}

}  // namespace net
""",
        encoding="utf-8",
    )
    return root
