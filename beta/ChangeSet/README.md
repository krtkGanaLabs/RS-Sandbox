# ChangeSet (beta): a change as symbols, with what each one reaches

`BuildChangeSet(database, repositoryId, root, base, head)` parses both sides of every changed C++ file with RSCore's parser. It writes nothing to the index. It matches the two sides symbol by symbol and gives each change what it reaches in the index. It is the shared core for the PR review and a test side bar, built without a model.

This folder builds on its own against `RSCore/`. Nothing in RSCore or the UI refers to it yet.

## What it adds to `BuildReview`
`BuildReview` reads only head's files and the changed line ranges. ChangeSet compares the two sides:

| Change | Meaning |
|---|---|
| added / removed | the symbol is only on one side. Removed functions are now visible. |
| body changed | same signature, different code. Moving or re-indenting is no change. |
| signature changed | the one remaining overload under a name has new parameters. Both signatures are shown. |
| bases changed | the class derives from something else. |

Overloads stay apart (the key is the name plus the parameters). Fields are compared by their written type.

Each changed symbol gets:
- **callers**, each marked if it is part of the same change;
- **caller paths** (`FindCallerPaths`), and the **tests** at the top of those paths;
- the **class family** and the **overrides** of a changed method;
- the functions its new body **hands to another thread**, with the parser's hand-over names filtered through the index.

## Checks (no model)
- **watch:** a changed signature with callers outside the change.
- **watch:** a removed function the index still calls.
- **watch:** changed bases, with the classes built on them.
- **info:** a changed method that derived classes override.
- **info:** no test reaches a changed function.
- **thread:** a new hand-over to another thread.

## Output
- `ChangeSetToMarkdown`: a table of changes, the checks, **Tests to run** (the test side bar), and the before/after signatures.
- `ChangeSetToJson`: format `rs-changeset/1`, for the UI and agents.
- `TestsForChange`: each test with the changed symbols it reaches, the tests reaching most first.

## Build and test
```
cmake -S beta/ChangeSet -B build/changeset
cmake --build build/changeset --target RedSquirrelChangeSetTests
build/changeset/RedSquirrelChangeSetTests
```
SQLite defaults to `third_party/sqlite`. Verified on Linux (g++ 13) against this repository's RSCore: 3 of 3 tests pass, one of them on a real git branch with an index. Not built with MSVC yet.

## Merge plan (later)
1. Move the two files into `RSCore/Review/` and add the test to `RSCoreTests`.
2. Add a `change_set` command (Navigate tier, area `code`) for the UI, `rs` and `rs mcp`.
3. `review_changes` adds the change set to `.rsreview.md` under the existing checklist.
4. The PR panel shows **Tests to run** as its side bar, with before/after flowcharts per changed function from the Atlas views.

## Limits
- Callers, the class family and tests come from the index, which describes the checked-out tree. Index the head for exact callers.
- A prototype that changed while its definition did not is not reported; definitions carry the change.
- Class bodies are not compared as a whole: their members are reported as their own symbols.
