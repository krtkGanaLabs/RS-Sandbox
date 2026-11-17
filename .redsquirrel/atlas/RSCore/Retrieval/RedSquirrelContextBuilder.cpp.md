---
source: RSCore/Retrieval/RedSquirrelContextBuilder.cpp
sha256: 48c0c91d00101d5968fc5efebec84972e80027570451cb55e8d556de8aec8ef6
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelContextBuilder.cpp
**In one line:** Turns search hits, pinned files and graph symbols into code chunks that fit a token budget.

## How it works
- `ContextBuilder::Build` takes a `RetrievalInput` and makes candidate `CodeChunk`s from three sources: pinned files (`WholeFile`), symbol hits, and graph symbols.
- `Dedupe` removes repeats and merges chunks that sit inside another chunk, keeping the best source and score.
- Chunks are sorted by source rank, then score.
- Pinned chunks use their own budget. Other chunks are added while `bundle.tokens` stays under `settings.contextTokenBudget`.
- An `Exact` chunk that does not fit is cut with `TruncateToTokens` rather than dropped. Each cut is noted in `degradedReasons`.
- Graph facts are sorted by confidence and capped at `maxGraphFacts`. Finally `citations` are listed.
- `ChunkSourceName` gives the text label for each source.

## Who uses it
- `RSCore/Retrieval/RedSquirrelContextSeed.cpp` -> calls `Build` with the seed budget.
- `RSCore/Tests/RedSquirrelRetrievalTests.cpp` -> builds with a tight budget and checks the result.

## Watch out for
- Source order matters: pinned, then exact, then graph, then lexical. Changing `ChunkSource` values changes which chunks win.
- `Dedupe` depends on the line ranges. A chunk that is only partly inside another is kept.
- `TruncateToTokens` relies on `EstimateTokens`. Changing the estimate changes every budget.
