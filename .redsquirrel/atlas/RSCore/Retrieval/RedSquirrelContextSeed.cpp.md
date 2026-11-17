---
source: RSCore/Retrieval/RedSquirrelContextSeed.cpp
sha256: 7e40918334a7cf6c416a4e660ae679f09962d37bed66ffc96dd5b553c10a06aa
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelContextSeed.cpp
**In one line:** Builds the starting context for a question from local search, the call graph, pins and the working set, before the model is asked.

## How it works
- `BuildContextSeed` takes a `SeedSources` (search, graph, files, symbols, settings, optional atlas) and a `SeedRequest` (repository, root, question, pins, working set).
- It runs a symbol search (`kSearchHits` hits), takes the top few symbols as seeds, and asks the graph for facts around them.
- It hands these to `ContextBuilder::Build` with the seed token budget, which returns the chunks and facts.
- Extra parts are added as text: the overview from `Overview`, the working set, and `ShapedAnswers` (call-graph answers for "who calls" or "what does X call" questions).
- `GrepSection` adds plain text matches for quoted strings and code-like names the index does not know. It runs only if `askUseGrep` is on, and it stops after `kGrepTime`.
- The result is `ContextSeed`: one text block plus the list of files it used.

## Who uses it
- `RSCore/Chat/RedSquirrelChatService.cpp` -> calls `BuildContextSeed` to build the seed for a chat request.
- `RSCore/Cli/RedSquirrelCliMain.cpp` -> calls `BuildContextSeed` for the command-line question path.
- `RSCore/Tests/RedSquirrelRetrievalTests.cpp` -> checks the seed output.
- `RSCore/Tests/RedSquirrelFixtureEvalTests.cpp` -> uses the seed text in evaluation.

## Watch out for
- The model is told these are candidates to check, not facts. Keep that wording if you change the text.
- `GrepSection` calls `grep::CodeSearchFor` and waits on the result, so it must not run on the UI thread.
- Token budgets are split: the seed budget is shared by everything above, and pinned files get half of it.
