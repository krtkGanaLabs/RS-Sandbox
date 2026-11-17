---
source: RSCore/Storage/RedSquirrelMigrations.cpp
sha256: 0a98189b93484d9607da9b9a2e558b29aff184581f056314f02c0230c4303392
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelMigrations.cpp
**In one line:** Holds the SQL schema history and applies any migrations a database has not seen yet.

## How it works
- The file has one list of migrations for the single-file layout and separate lists for the two split files.
- `AllMigrations` returns the single-file list.
- `ApplyMigrations(Connection&)` creates `schema_migrations` if needed, then runs each migration not yet recorded, in its own `Transaction`, and records its name.
- `ApplyMigrations(Connection&, DatabaseKind)` first applies the single-file history, then runs the one-time split step (`0100_split_index` or `0100_split_app`), which drops the tables that belong to the other side.
- After the split step it applies the kind-specific list (`kIndexMigrations` or `kAppMigrations`).
- Each migration is recorded only after its SQL runs, inside the same transaction.

## Who uses it
- `RSCore/RSCore.cpp` -> calls `ApplyMigrations` for the app and index connections at startup.
- `RSCore/Storage/RedSquirrelDatabaseFiles.cpp` -> calls `ApplyMigrations(app, DatabaseKind::App)`.
- `RSCore/Tests/RedSquirrelDatabaseSplitTests.cpp` -> tests the split path.
- `RSCore/Tests/RedSquirrelStorageTests.cpp` -> tests the migration path.

## Watch out for
- Migration names are the key. Renaming one makes it run again on existing files.
- Never edit an applied migration. Add a new one instead.
- What is added after the split belongs to one side only: add it to the right list, not to the shared history.
