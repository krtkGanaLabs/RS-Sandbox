-- What the repository IS, computed once at index time and refreshed by hash.
--
-- Every question about the codebase as a whole - "what is this", "how do I
-- build it", "what are the main parts" - was being answered by rebuilding the
-- same context from scratch, per query, from whatever the question happened to
-- match. That is expensive, non-deterministic across two identical questions,
-- and it put the decision about what evidence to gather in a regex.
--
-- Instead the understanding is built once, when the index is built, and stored.
-- Each section records the hash of the inputs it was derived from, so a later
-- run recomputes only the sections whose inputs actually changed - the same
-- contract the file index already uses, applied one level up.
CREATE TABLE repo_profile (
    repo_id     TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    section     TEXT NOT NULL,      -- structure | types | entrypoints | build | docs
    source_hash TEXT NOT NULL,      -- sha256 of the inputs this was derived from
    content     TEXT NOT NULL,      -- rendered, ready to drop into a prompt
    tokens      INTEGER NOT NULL DEFAULT 0,
    updated_at  TEXT NOT NULL,
    PRIMARY KEY (repo_id, section)
) WITHOUT ROWID;

-- Which documents fed the profile, so "where did that come from" is answerable
-- and so a changed file invalidates exactly the sections that used it.
CREATE TABLE repo_profile_source (
    repo_id     TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    section     TEXT NOT NULL,
    rel_path    TEXT NOT NULL,
    sha256      TEXT NOT NULL,
    PRIMARY KEY (repo_id, section, rel_path)
) WITHOUT ROWID;

CREATE INDEX idx_profile_source_repo ON repo_profile_source(repo_id, rel_path);
