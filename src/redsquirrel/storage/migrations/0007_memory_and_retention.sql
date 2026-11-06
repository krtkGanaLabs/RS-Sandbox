-- Conversations idle for longer than the retention window are archived, not deleted.
ALTER TABLE conversations ADD COLUMN archived_at TEXT;

-- Remembered facts, decisions and notes. Written only on an explicit user request.
CREATE TABLE memory (
    id          TEXT PRIMARY KEY,
    scope       TEXT NOT NULL CHECK (scope IN ('repository', 'user')),
    repo_id     TEXT REFERENCES repositories(id) ON DELETE CASCADE,
    kind        TEXT NOT NULL CHECK (kind IN ('fact', 'decision', 'note', 'preference')),
    content     TEXT NOT NULL,
    source_path TEXT,            -- file the entry is about, if any
    source_hash TEXT,            -- that file's sha256 when the entry was written
    created_at  TEXT NOT NULL,
    CHECK ((scope = 'repository') = (repo_id IS NOT NULL))
);
CREATE INDEX idx_memory_scope ON memory(scope, repo_id, created_at DESC);
