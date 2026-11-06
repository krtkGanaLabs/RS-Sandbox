-- V1 application schema.
--
-- Deliberately holds NODES (files, symbols) but NOT EDGES. CALLS / INHERITS /
-- INCLUDES arrive in migration 0002, keyed to these same rows.
--
-- Source text is also NOT stored: the repository is on disk already, and copying
-- proprietary code into a second location is a security liability with no
-- retrieval benefit. Symbol ranges are enough to slice files on demand.

CREATE TABLE repositories (
    id              TEXT PRIMARY KEY,
    name            TEXT NOT NULL,
    root_path       TEXT NOT NULL UNIQUE,
    parser_backend  TEXT NOT NULL DEFAULT 'treesitter',
    created_at      TEXT NOT NULL,
    last_indexed_at TEXT
);

CREATE TABLE files (
    id           TEXT PRIMARY KEY,
    repo_id      TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    rel_path     TEXT NOT NULL,
    language     TEXT NOT NULL,
    size_bytes   INTEGER NOT NULL,
    sha256       TEXT NOT NULL,
    mtime_ns     INTEGER NOT NULL,
    parse_status TEXT NOT NULL DEFAULT 'pending',
    parse_error  TEXT,
    indexed_at   TEXT,
    UNIQUE (repo_id, rel_path)
);
CREATE INDEX idx_files_repo_status ON files(repo_id, parse_status);

CREATE TABLE symbols (
    id                TEXT PRIMARY KEY,
    repo_id           TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    file_id           TEXT NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    kind              TEXT NOT NULL,
    name              TEXT NOT NULL,
    qualified_name    TEXT NOT NULL,
    start_line        INTEGER NOT NULL,
    end_line          INTEGER NOT NULL,
    signature         TEXT,
    parent_symbol_id  TEXT REFERENCES symbols(id) ON DELETE SET NULL,
    is_definition     INTEGER NOT NULL DEFAULT 1
);
CREATE INDEX idx_symbols_file ON symbols(file_id);
CREATE INDEX idx_symbols_qname ON symbols(repo_id, qualified_name);
CREATE INDEX idx_symbols_name ON symbols(repo_id, name);

-- Lexical symbol search. Contentless FTS mirrored from `symbols` by trigger:
-- keeps one copy of the text and cannot drift.
CREATE VIRTUAL TABLE symbols_fts USING fts5(
    name, qualified_name, signature,
    content='symbols', content_rowid='rowid', tokenize='unicode61'
);
CREATE TRIGGER symbols_fts_ai AFTER INSERT ON symbols BEGIN
    INSERT INTO symbols_fts(rowid, name, qualified_name, signature)
    VALUES (new.rowid, new.name, new.qualified_name, new.signature);
END;
CREATE TRIGGER symbols_fts_ad AFTER DELETE ON symbols BEGIN
    INSERT INTO symbols_fts(symbols_fts, rowid, name, qualified_name, signature)
    VALUES ('delete', old.rowid, old.name, old.qualified_name, old.signature);
END;
CREATE TRIGGER symbols_fts_au AFTER UPDATE ON symbols BEGIN
    INSERT INTO symbols_fts(symbols_fts, rowid, name, qualified_name, signature)
    VALUES ('delete', old.rowid, old.name, old.qualified_name, old.signature);
    INSERT INTO symbols_fts(rowid, name, qualified_name, signature)
    VALUES (new.rowid, new.name, new.qualified_name, new.signature);
END;

CREATE TABLE conversations (
    id         TEXT PRIMARY KEY,
    repo_id    TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    title      TEXT NOT NULL,
    created_at TEXT NOT NULL,
    updated_at TEXT NOT NULL
);
CREATE INDEX idx_conversations_repo ON conversations(repo_id, updated_at DESC);

CREATE TABLE messages (
    id              TEXT PRIMARY KEY,
    conversation_id TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
    role            TEXT NOT NULL,
    content         TEXT NOT NULL,
    created_at      TEXT NOT NULL,
    trace_id        TEXT
);
CREATE INDEX idx_messages_conv ON messages(conversation_id, created_at);

CREATE TABLE pinned_context (
    conversation_id TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
    file_id         TEXT NOT NULL REFERENCES files(id) ON DELETE CASCADE,
    added_at        TEXT NOT NULL,
    PRIMARY KEY (conversation_id, file_id)
);

CREATE TABLE index_runs (
    id             TEXT PRIMARY KEY,
    repo_id        TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    status         TEXT NOT NULL,
    backend        TEXT NOT NULL,
    started_at     TEXT NOT NULL,
    finished_at    TEXT,
    files_total    INTEGER NOT NULL DEFAULT 0,
    files_parsed   INTEGER NOT NULL DEFAULT 0,
    files_failed   INTEGER NOT NULL DEFAULT 0,
    symbols_written INTEGER NOT NULL DEFAULT 0,
    edges_written  INTEGER NOT NULL DEFAULT 0,
    error          TEXT
);
CREATE INDEX idx_index_runs_repo ON index_runs(repo_id, started_at DESC);

CREATE TABLE change_proposals (
    id                 TEXT PRIMARY KEY,
    repo_id            TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    conversation_id    TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,
    message_id         TEXT,
    summary            TEXT NOT NULL,
    rationale          TEXT NOT NULL DEFAULT '',
    status             TEXT NOT NULL DEFAULT 'draft',
    created_at         TEXT NOT NULL,
    decided_at         TEXT,
    applied_backup_dir TEXT
);
CREATE INDEX idx_proposals_conv ON change_proposals(conversation_id, created_at DESC);

CREATE TABLE proposal_files (
    proposal_id   TEXT NOT NULL REFERENCES change_proposals(id) ON DELETE CASCADE,
    rel_path      TEXT NOT NULL,
    original_text TEXT NOT NULL,
    proposed_text TEXT NOT NULL,
    base_sha256   TEXT NOT NULL,
    unified_diff  TEXT NOT NULL DEFAULT '',
    lines_added   INTEGER NOT NULL DEFAULT 0,
    lines_removed INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (proposal_id, rel_path)
);

-- Observability: one row per agent run, one per tool/node step.
CREATE TABLE traces (
    id              TEXT PRIMARY KEY,
    conversation_id TEXT,
    repo_id         TEXT,
    question        TEXT NOT NULL DEFAULT '',
    started_at      TEXT NOT NULL,
    finished_at     TEXT,
    status          TEXT NOT NULL DEFAULT 'running',
    intent          TEXT,
    context_tokens  INTEGER NOT NULL DEFAULT 0,
    error           TEXT
);
CREATE TABLE trace_steps (
    id          TEXT PRIMARY KEY,
    trace_id    TEXT NOT NULL REFERENCES traces(id) ON DELETE CASCADE,
    seq         INTEGER NOT NULL,
    kind        TEXT NOT NULL,           -- 'node' | 'tool' | 'llm'
    name        TEXT NOT NULL,
    started_at  TEXT NOT NULL,
    duration_ms INTEGER,
    input_json  TEXT,
    output_json TEXT,
    error       TEXT
);
CREATE INDEX idx_trace_steps ON trace_steps(trace_id, seq);

CREATE TABLE app_config (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);
