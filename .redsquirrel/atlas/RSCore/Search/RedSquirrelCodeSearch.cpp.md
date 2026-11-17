---
source: RSCore/Search/RedSquirrelCodeSearch.cpp
sha256: db7c0ace7fa371fe0cfc93d508262c3428269995737a40c0392b4200d09ea65c
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelCodeSearch.cpp
**In one line:** Plain text and regex search over the real files of a folder, run on the task pool, for things the symbol index does not cover.

## How it works
- The code is in namespace `grep`. `SearchQuery` says what to find; `SearchResult` holds `SearchHit`s and counts.
- `CodeSearch::Search` builds a `State`, makes a matcher (`MakeMatcher`), and submits `StartSearch` to the `TaskHub` pool as an interactive job.
- `StartSearch` lists the files (`ListFiles`, honouring ignore rules), skips files the `TrigramIndex` rules out, and scans them in chunks (`RunChunk`, `ScanFile`, `ScanBuffer`).
- `State::Finish` ranks hits (exact case and whole word first, `focusSymbols` next) and applies `maxHits` and `maxBytes`.
- `SearchAndWait` waits on the future. `CodeSearchFor` returns one shared `CodeSearch` per root, so the file list and trigram cache are reused.
- `RenderSearchResult` turns hits into `path:line: text` lines for the model.

## Who uses it
- `RSCore/Retrieval/RedSquirrelContextSeed.cpp` -> `grep::CodeSearchFor` and `SearchAndWait` for plain text matches.
- `RSCore/Search/RedSquirrelCodeGrepTool.cpp` -> `CodeSearchFor(root).SearchAndWait` for the code grep tool.
- `RSCore/Search/RedSquirrelCodeSearchNode.cpp` -> `RunCodeGrep` for the flow node.
- `RSCore/Tests/RedSquirrelCodeSearchTests.cpp` -> tests the search and ranking.

## Watch out for
- `SearchAndWait` and `StartSearch` assert that they are not on the UI thread (`AssertNotUiThread("file")`).
- The `cancel` flag must stay alive until the future is ready.
- `SetEnclosingResolver` is called from pool threads, so the resolver must be thread-safe. `CodeSearch` itself does not touch the database.
- Trigram skipping applies only when the matcher has trigram sequences, which come from a literal needle (`TrigramIndex::SequencesOf`).
