-- Documents as first-class index entries.
--
-- Until now `files` held C and C++ only, and `read_file` treats the index as an
-- allowlist. The consequence was that a repository's own README, design notes
-- and CMakeLists.txt could not be opened by the viewer, could not be grepped by
-- text search, and could not be cited by the agent - so "how do I build this"
-- was answered from source files while the answer sat in a file the tool had
-- decided not to look at.
--
-- Two things change. Document files become `files` rows, which is enough on its
-- own for the viewer, the read tool and the literal scan. Their headings become
-- `symbols` rows, which puts them in the existing `symbols_fts` index at no
-- extra storage cost and makes a section sliceable exactly like a function body.
--
-- This table adds the third piece: prose search. `symbols_fts` indexes heading
-- text, so it finds "Building on Windows" but not a paragraph three lines below
-- it that names the toolchain. That paragraph is the answer more often than the
-- heading is.
--
-- NOTE ON RETENTION. This is the first table that stores document TEXT rather
-- than ranges into files on disk, which is a deliberate reversal of the rule
-- stated in 0001_init.sql. The reasoning there was about duplication, and it
-- still applies: this database lives in the user data directory, outside the
-- repository, so text in here is no longer governed by the repository's own
-- access controls and outlives the checkout. Inference is local and there is no
-- outward network, so the exposure is a second copy at rest rather than a leak.
-- It is bounded (documents only, never source code), it is addressable by
-- `redsquirrel purge --docs`, and it is listed in docs/DATA-RETENTION.md.
--
-- An FTS5 table cannot carry a foreign key, so deletes are explicit: the
-- pipeline replaces rows per file_id on re-index, and purge deletes wholesale.
CREATE VIRTUAL TABLE doc_chunks USING fts5(
    heading,                 -- the section title, weighted by being its own column
    body,                    -- the prose under it, down to the next heading
    repo_id    UNINDEXED,
    file_id    UNINDEXED,
    rel_path   UNINDEXED,
    start_line UNINDEXED,
    end_line   UNINDEXED,
    tokenize = 'unicode61 remove_diacritics 2'
);
