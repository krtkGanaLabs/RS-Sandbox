-- Graph edges in SQLite.
--
-- The nodes already exist: `files` and `symbols` ARE the File, Class and
-- Function nodes. Only the
-- relationships were missing, so this migration adds exactly one table.
--
-- That is the whole reason this backend is cheap: collapsing the graph into
-- SQLite removes the two-store consistency problem a separate graph database
-- would create, rather than managing it.

CREATE TABLE graph_edges (
    repo_id    TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    type       TEXT NOT NULL,              -- CONTAINS | CALLS | INHERITS | INCLUDES
    src_id     TEXT NOT NULL,
    dst_id     TEXT NOT NULL,
    line       INTEGER NOT NULL DEFAULT 0,
    confidence REAL    NOT NULL DEFAULT 1.0,
    resolution TEXT,                       -- which resolver rule produced a CALLS edge
    access     TEXT,                       -- public/protected/private for INHERITS
    PRIMARY KEY (type, src_id, dst_id, line)
) WITHOUT ROWID;

-- Traversals go both ways - "what does X call" and "what calls X" are equally
-- common - so both directions are indexed. Type is in the key because every
-- query filters on it.
CREATE INDEX idx_edges_out ON graph_edges(repo_id, type, src_id, confidence DESC);
CREATE INDEX idx_edges_in  ON graph_edges(repo_id, type, dst_id, confidence DESC);

-- Case-insensitive path lookup, matching how file ids are derived.
CREATE INDEX idx_files_lower_path ON files(repo_id, lower(rel_path));
