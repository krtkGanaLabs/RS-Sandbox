---
source: RSCore/Overview/RedSquirrelAtlasPage.cpp
sha256: 8ee815730e905f5ebe0140b234d07638c0c1e635f3ad75c1594a9516b2605361
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelAtlasPage.cpp
**In one line:** Builds one Atlas page (overview, module, file, symbol, class or function) from the index, the files and git history.

## How it works
- `ReadAtlasPage` creates a `Builder` and calls `Builder::Read`, which dispatches on the page kind to `Overview`, `Module`, `File`, `Symbol`, `Class`, `Function` or `Field`.
- The `Builder` reads through the calling thread's connection (`database.ForThisThread()`) and looks up definitions with `FindDefinition`, `Members` and `Related`.
- Rows are built with `ModuleRow`, `FileRow` and `SymbolRow`. `Trim` limits how many rows a screen shows, but the full rows are kept for export.
- History comes from `ReadHistory`, which runs `GitLog` on the repository root. It is empty when the folder is not a git clone.
- `AtlasPageToJson` and `AtlasPageFromJson` convert a page to and from JSON for export and for agents.

## Who uses it
- `RSCore/Overview/RedSquirrelAnswerCard.cpp` -> `ReadAtlasPage` for the page behind an answer.
- `RSCore/Chat/RedSquirrelMeaningSearch.cpp` -> `ReadAtlasPage` for the overview and other kinds.
- `RSCore/Command/RedSquirrelAtlasCommands.cpp` -> `ReadAtlasPage` for the overview and file slots.
- `RSCore/Tests/RedSquirrelSyncTests.cpp` and `RSCore/Tests/RedSquirrelFixtureEvalTests.cpp` -> read and round-trip pages.

## Watch out for
- `Builder` uses the calling thread's database connection. Build the page on one thread and do not pass the connection to another.
- `kAtlasHistoryCommits` caps the git read. When the cap is hit, the counts are lower bounds, and the page says so.
- Git is read only. Keep the commands in `GitLog` read-only.
- `withHistory` decides whether git is read at all. `ReadAtlasPage` passes `minConfidence` in from the caller.
