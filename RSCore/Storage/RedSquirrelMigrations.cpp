#include "RedSquirrelMigrations.h"

#include <iterator>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		// Forward only, applied in this order, each in its own transaction. Never edit one that shipped; add a new one.
		const Migration kMigrations[] = {
			{ "0001_init.sql", R"sql(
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
)sql" },
			{ "0002_graph_edges.sql", R"sql(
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
)sql" },
			{ "0003_references.sql", R"sql(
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
)sql" },
			{ "0004_repo_profile.sql", R"sql(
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
)sql" },
			{ "0005_documents.sql", R"sql(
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
)sql" },
			{ "0006_trace_model_provenance.sql", R"sql(
ALTER TABLE traces ADD COLUMN model_provenance_json TEXT NOT NULL DEFAULT '{}';
)sql" },
			{ "0007_memory_and_retention.sql", R"sql(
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
)sql" },
			{ "0008_atlas.sql", R"sql(
-- The repository atlas: an overview derived from the index after each sync.
-- One JSON document per repository; the model's descriptions and the user's
-- edits are stored next to it later, never inside it.
CREATE TABLE atlas (
    repo_id   TEXT PRIMARY KEY REFERENCES repositories(id) ON DELETE CASCADE,
    data      TEXT NOT NULL,
    built_at  TEXT NOT NULL
);
)sql" },
			{ "0009_working_set.sql", R"sql(
-- Files a conversation has actually used (read, cited or edited by the agent).
-- They seed the next question of that conversation. "excluded" keeps a file
-- the person removed from coming back on its own.
CREATE TABLE IF NOT EXISTS working_set (
    conversation_id TEXT NOT NULL,
    rel_path        TEXT NOT NULL,
    source          TEXT NOT NULL,
    excluded        INTEGER NOT NULL DEFAULT 0,
    updated_at      TEXT NOT NULL,
    PRIMARY KEY (conversation_id, rel_path)
);
)sql" },
			{ "0010_file_facts.sql", R"sql(
-- What the parser found in each code file (calls, includes, variables, type mentions),
-- so every index run can resolve the whole repository again without parsing unchanged files.
CREATE TABLE IF NOT EXISTS file_facts (
    file_id        TEXT PRIMARY KEY REFERENCES files(id) ON DELETE CASCADE,
    repo_id        TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    parser_version TEXT NOT NULL,
    facts          TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_file_facts_repo ON file_facts(repo_id);
)sql" },
			{ "0011_flow_runs.sql", R"sql(
-- Runs of agent flows, saved after every step, so a run waiting for approval survives a restart.
CREATE TABLE IF NOT EXISTS flow_runs (
    id              TEXT PRIMARY KEY,
    flow_name       TEXT NOT NULL,
    conversation_id TEXT NOT NULL,
    status          TEXT NOT NULL,
    snapshot        TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_flow_runs_conversation ON flow_runs(conversation_id, updated_at DESC);
)sql" },
			{ "0012_handoffs.sql", R"sql(
-- Where one session (the app, Claude, Copilot) leaves work for the next: what was done, what is
-- open, and the files it was about with their hashes, so the next one sees what changed since.
CREATE TABLE IF NOT EXISTS handoffs (
    id         TEXT PRIMARY KEY,
    repo_id    TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    title      TEXT NOT NULL,
    content    TEXT NOT NULL,
    files      TEXT NOT NULL,   -- JSON: [{"path": ..., "sha256": ...}]
    author     TEXT NOT NULL,   -- who wrote it: "ui", "mcp:claude", ...
    created_at TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_handoffs_repo ON handoffs(repo_id, created_at DESC);
)sql" },
			{ "0013_graph_groups.sql", R"sql(
-- Edges remember the file whose facts produced them, and each file keeps a fingerprint of its edges and
-- references. An index run then rewrites only the files whose fingerprint changed. Edges stored before this
-- have no file; the first run replaces them all once.
ALTER TABLE graph_edges ADD COLUMN file_id TEXT;
CREATE INDEX IF NOT EXISTS idx_edges_file ON graph_edges(file_id);   -- file ids already name their repository
CREATE TABLE IF NOT EXISTS graph_file_hashes (
    repo_id         TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    file_id         TEXT NOT NULL,
    edges_hash      TEXT NOT NULL,
    references_hash TEXT NOT NULL,
    PRIMARY KEY (repo_id, file_id)
) WITHOUT ROWID;
)sql" },
			{ "0014_symbol_parent_index.sql", R"sql(
-- parent_symbol_id has ON DELETE SET NULL, so deleting a symbol looks up its children. Without this index
-- every delete scanned the whole table: re-parsing llama.cpp into an existing index took 8 minutes, not 17 s.
CREATE INDEX IF NOT EXISTS idx_symbols_parent ON symbols(parent_symbol_id);
)sql" },
			{ "0015_ado_cache.sql", R"sql(
-- The last Azure DevOps sync per repository (pull requests, threads, policies, the board's stories) as one
-- JSON copy, so the views, the commands and agents read the same data, also with sync off or offline.
CREATE TABLE IF NOT EXISTS ado_cache (
    repo_id    TEXT PRIMARY KEY REFERENCES repositories(id) ON DELETE CASCADE,
    snapshot   TEXT NOT NULL,
    fetched_at INTEGER NOT NULL   -- seconds since 1970, UTC; 0 when no pass completed yet
);
)sql" },
			{ "0016_library_files.sql", R"sql(
-- Files of the document libraries (folders of specs, such as a synced SharePoint library) and the hash they
-- were indexed at, so a scan reads only what changed. Their sections are in doc_chunks as "@<library>/<path>".
CREATE TABLE IF NOT EXISTS library_files (
    repo_id  TEXT NOT NULL REFERENCES repositories(id) ON DELETE CASCADE,
    library  TEXT NOT NULL,
    rel_path TEXT NOT NULL,   -- "@<library>/<path inside the folder>"
    sha256   TEXT NOT NULL,
    file_id  TEXT NOT NULL,   -- the doc_chunks rows of this file
    PRIMARY KEY (repo_id, library, rel_path)
) WITHOUT ROWID;
)sql" },
			{ "0017_index_info.sql", R"sql(
-- What the index as a whole was written with (index_schema), so a newer build reuses an older index it can read.
CREATE TABLE IF NOT EXISTS index_info (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
) WITHOUT ROWID;
)sql" },
			{ "0018_repository_counts.sql", R"sql(
-- The file and symbol counts the repository list shows, kept on the row: counting 50 000 symbols on a cold or busy
-- database took seconds, and the whole window waits for that list. -1: not counted yet (the list asks for it later).
ALTER TABLE repositories ADD COLUMN file_count   INTEGER NOT NULL DEFAULT -1;
ALTER TABLE repositories ADD COLUMN symbol_count INTEGER NOT NULL DEFAULT -1;
)sql" },
		};
	}
	namespace
	{
		// App tables, parents first. "repositories" lives in both files: app.db is the list, index.db keeps a copy of the
		// rows so its tables keep their foreign keys to it.
		const std::vector<std::string> kAppTables = {
			"repositories", "app_config", "conversations", "messages", "pinned_context", "change_proposals", "proposal_files",
			"traces", "trace_steps", "memory", "flow_runs", "handoffs", "ado_cache" };
		const std::vector<std::string> kIndexTables = {
			"repositories", "files", "symbols", "symbols_fts", "graph_edges", "symbol_references", "repo_profile", "repo_profile_source",
			"doc_chunks", "atlas", "working_set", "file_facts", "graph_file_hashes", "library_files", "index_info", "index_runs" };

		// Children before parents, so every drop finds no row that refers to it.
		const char* kDropAppTablesFromIndex =
			"DROP TABLE IF EXISTS proposal_files;"
			"DROP TABLE IF EXISTS change_proposals;"
			"DROP TABLE IF EXISTS trace_steps;"
			"DROP TABLE IF EXISTS traces;"
			"DROP TABLE IF EXISTS pinned_context;"
			"DROP TABLE IF EXISTS messages;"
			"DROP TABLE IF EXISTS conversations;"
			"DROP TABLE IF EXISTS memory;"
			"DROP TABLE IF EXISTS handoffs;"
			"DROP TABLE IF EXISTS flow_runs;"
			"DROP TABLE IF EXISTS ado_cache;"
			"DROP TABLE IF EXISTS app_config;";

		const char* kDropIndexTablesFromApp =
			// The full-text triggers on symbols write into symbols_fts: drop them first, or the implicit deletes of the drops
			// below fire them after symbols_fts is gone ("no such table: main.symbols_fts").
			"DROP TRIGGER IF EXISTS symbols_fts_ai;"
			"DROP TRIGGER IF EXISTS symbols_fts_ad;"
			"DROP TRIGGER IF EXISTS symbols_fts_au;"
			"DROP TABLE IF EXISTS file_facts;"
			"DROP TABLE IF EXISTS graph_file_hashes;"
			"DROP TABLE IF EXISTS library_files;"
			"DROP TABLE IF EXISTS graph_edges;"
			"DROP TABLE IF EXISTS symbol_references;"
			"DROP TABLE IF EXISTS repo_profile_source;"
			"DROP TABLE IF EXISTS repo_profile;"
			"DROP TABLE IF EXISTS atlas;"
			"DROP TABLE IF EXISTS working_set;"
			"DROP TABLE IF EXISTS index_info;"
			"DROP TABLE IF EXISTS index_runs;"
			"DROP TABLE IF EXISTS doc_chunks;"
			"DROP TABLE IF EXISTS symbols_fts;"
			"DROP TABLE IF EXISTS symbols;"
			"DROP TABLE IF EXISTS files;"
			// The pinned files are named by id only: the files are in the other file now.
			"ALTER TABLE pinned_context RENAME TO pinned_context_old;"
			"CREATE TABLE pinned_context ("
			" conversation_id TEXT NOT NULL REFERENCES conversations(id) ON DELETE CASCADE,"
			" file_id TEXT NOT NULL,"
			" added_at TEXT NOT NULL,"
			" PRIMARY KEY (conversation_id, file_id));"
			"INSERT INTO pinned_context SELECT conversation_id, file_id, added_at FROM pinned_context_old;"
			"DROP TABLE pinned_context_old;";

		// Later changes, one list per file: never edit one that shipped.
		const std::vector<Migration> kIndexMigrations;
		const std::vector<Migration> kAppMigrations;
	}

	const std::vector<std::string>& AppTableNames()
	{
		return kAppTables;
	}

	const std::vector<std::string>& IndexTableNames()
	{
		return kIndexTables;
	}

	const std::vector<Migration>& AllMigrations()
	{
		static const std::vector<Migration> migrations(std::begin(kMigrations), std::end(kMigrations));
		return migrations;
	}

	std::vector<std::string> ApplyMigrations(Connection& connection)
	{
		connection.Execute(
			"CREATE TABLE IF NOT EXISTS schema_migrations ("
			" name TEXT PRIMARY KEY,"
			" applied_at TEXT NOT NULL DEFAULT (datetime('now')))");
		std::vector<std::string> applied;
		for (const Migration& migration : AllMigrations())
		{
			Statement known = connection.Prepare("SELECT 1 FROM schema_migrations WHERE name = ?");
			known.Bind(1, migration.name);
			if (known.Step())
				continue;
			Log(LogLevel::Info, "Applying migration " + std::string(migration.name));
			Transaction transaction(connection);
			connection.Execute(migration.sql);
			connection.Prepare("INSERT INTO schema_migrations(name) VALUES (?)").Bind(1, migration.name).Run();
			transaction.Commit();
			applied.emplace_back(migration.name);
		}
		return applied;
	}

	std::vector<std::string> ApplyMigrations(Connection& connection, DatabaseKind kind)
	{
		std::vector<std::string> applied = ApplyMigrations(connection);   // the single file's history first
		const std::string splitName = (kind == DatabaseKind::Index ? "0100_split_index" : "0100_split_app");
		{
			Statement known = connection.Prepare("SELECT 1 FROM schema_migrations WHERE name = ?");
			known.Bind(1, splitName);
			if (!known.Step())
			{
				Log(LogLevel::Info, "Applying migration " + splitName);
				Transaction transaction(connection);
				connection.Execute(kind == DatabaseKind::Index ? kDropAppTablesFromIndex : kDropIndexTablesFromApp);
				connection.Prepare("INSERT INTO schema_migrations(name) VALUES (?)").Bind(1, splitName).Run();
				transaction.Commit();
				applied.push_back(splitName);
			}
		}
		for (const Migration& migration : (kind == DatabaseKind::Index ? kIndexMigrations : kAppMigrations))
		{
			Statement known = connection.Prepare("SELECT 1 FROM schema_migrations WHERE name = ?");
			known.Bind(1, migration.name);
			if (known.Step())
				continue;
			Log(LogLevel::Info, "Applying migration " + std::string(migration.name));
			Transaction transaction(connection);
			connection.Execute(migration.sql);
			connection.Prepare("INSERT INTO schema_migrations(name) VALUES (?)").Bind(1, migration.name).Run();
			transaction.Commit();
			applied.emplace_back(migration.name);
		}
		return applied;
	}
}
