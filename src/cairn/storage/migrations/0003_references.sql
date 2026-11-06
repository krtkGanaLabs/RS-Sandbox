-- Every place a symbol is mentioned, not only where it is called.
--
-- Deliberately a separate table rather than another `type` in graph_edges.
-- References outnumber call edges by roughly an order of magnitude, and folding
-- them in would grow the indexes every existing traversal shares - making
-- "what calls this" slower in order to make "what references this" possible.
--
-- Only references that resolve to an indexed symbol are stored. A mention of
-- std::vector or a Win32 API resolves to nothing we know about, and listing it
-- would be noise in an answer nobody could act on.

CREATE TABLE symbol_references (
    repo_id       TEXT    NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    symbol_id     TEXT    NOT NULL,          -- what is being referred to
    file_id       TEXT    NOT NULL,          -- where the mention appears
    line          INTEGER NOT NULL,
    kind          TEXT    NOT NULL,          -- call | type | member | inherit | declaration
    enclosing_id  TEXT,                      -- the function it sits inside, if any
    confidence    REAL    NOT NULL DEFAULT 1.0,
    resolution    TEXT,                      -- which resolver rule produced it
    PRIMARY KEY (repo_id, symbol_id, file_id, line, kind)
) WITHOUT ROWID;

-- "Find all references to X" is the whole point, and it must stay a single
-- index seek however large the table gets.
CREATE INDEX idx_refs_symbol ON symbol_references(repo_id, symbol_id, confidence DESC);

-- The reverse direction: everything referenced from one file, used to drop a
-- file's references when it is re-parsed or deleted.
CREATE INDEX idx_refs_file ON symbol_references(repo_id, file_id);
