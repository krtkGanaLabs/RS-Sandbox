---
source: RSCore/Storage/RedSquirrelDatabase.cpp
sha256: 67e0260d2b0030445c09e9653b7c9db30c1f216eec7fe8612d0033ac04f29632
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelDatabase.cpp
**In one line:** Thin SQLite wrapper: connections, prepared statements, transactions, and the write queue that keeps writes off the UI thread.

## How it works
- `Connection` opens the file with `SQLITE_OPEN_FULLMUTEX`, sets a busy handler, and turns on WAL, `synchronous=NORMAL` and `foreign_keys=ON`.
- A read-only `Connection` sets `query_only`.
- `Statement` wraps `sqlite3_stmt`, binds values, and steps or runs it. `Statement::Check` turns errors into `DatabaseError`.
- `Transaction` runs `BEGIN IMMEDIATE` and rolls back in its destructor unless committed.
- `WriteParts` splits a long write into transactions of about 150 ms. At each boundary it commits, runs `PRAGMA wal_checkpoint(PASSIVE)`, and lets queued work run.
- `Database` keeps one `Connection` per thread (`ForThisThread`) and a separate writer connection (`WriterConnection`). `Writer` returns the `DbWriter`.
- `WriteAsync` and `RunBlocking` send work to the writer thread. `ForApp` and `ForIndex` pick the split side.

## Who uses it
- `RSCore/RSCore.cpp` -> opens the `Database` objects and links app and index sides.
- `RSCore/Storage/RedSquirrelDatabaseFiles.cpp` -> applies migrations to the app connection.
- `RSCore/Storage/RedSquirrelGraphStore.cpp` -> uses `Database::ForIndex`, `WriteChunked` and `Write`.
- `RSCore/Storage/RedSquirrelMigrations.cpp` -> runs SQL through `Connection` and `Transaction`.

## Watch out for
- `Statement` checks `AssertNotUiThread`, so database calls must not run on the UI thread.
- Use `SetBusyBudgetForThisThread` on the UI thread. It makes a busy database return "busy" quickly instead of freezing a frame.
- A `Connection` belongs to one thread. Do not share it between threads.
- The WAL and checkpoint settings in `Connection` work together; change them with care.
