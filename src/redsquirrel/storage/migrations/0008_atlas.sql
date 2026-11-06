-- The repository atlas: an overview derived from the index after each sync.
-- One JSON document per repository; the model's descriptions and the user's
-- edits are stored next to it later, never inside it.
CREATE TABLE atlas (
    repo_id   TEXT PRIMARY KEY REFERENCES repositories(id) ON DELETE CASCADE,
    data      TEXT NOT NULL,
    built_at  TEXT NOT NULL
);
