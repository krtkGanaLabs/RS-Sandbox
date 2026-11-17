---
source: RSCore/Storage/RedSquirrelGraphStore.cpp
sha256: 7afcd6feb53d47f2a24b6e4188bd59373762e334f9edc588379ab25404abd5ef
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelGraphStore.cpp
**In one line:** Writes and reads the call/reference graph (edges and symbol references) for a repository in the index database.

## How it works
- `GraphStore` wraps the index `Database` (via `database.ForIndex()`).
- `SyncEdges` and `SyncReferences` compare the new rows with the stored ones and write only the difference, so a small change touches few rows.
- `SyncGraph` and `SyncGraphFiles` do the same per file group (keyed by file id). Both take a `cancelled` callback; `SyncGraph` also takes `progress`.
- Writes run through `database.WriteChunked` and `database.Write`, so they are split into parts and the writer can yield to others.
- `SyncEdges` reads the stored rows on the calling thread's own connection.
- The stored `resolverVersion` records which resolver made the rows; `ForgetResolverVersion` clears it.

## Who uses it
- `RSCore/RSCore.cpp` -> creates the `GraphStore` and exposes it as `Graph()` in `RSCore/RSCore.h`.
- `RSCore/Index/RedSquirrelIndexPipeline.h`
- `RSCore/Index/RedSquirrelResolver.h` -> includes `GraphStore`
- `RSCore/Tests/RedSquirrelSyncTests.cpp` -> calls `core.Graph()` to check sync results.

## Watch out for
- Sync compares against what is stored. Changing how a key or fingerprint is built changes what counts as "changed" for every repository.
- `cancelled()` is checked between rows. A cancelled sync stops partway, so callers must not assume the graph is complete.
- Writes are chunked. Keep each part short so other writers are not blocked for long.
