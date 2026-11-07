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
