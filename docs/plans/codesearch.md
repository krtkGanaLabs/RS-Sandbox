# Code search: plain text and regex over the real files

Status: built and merged (RSCore/Search; the `code.grep` tool and the Code/Grep chain node). Threading rules of `RedSquirrel_ThreadingModel.md` apply: no IO on the UI thread, CPU and file work on the TaskHub pool, cancel and deadline everywhere.

## Why
`index.search` answers "what is this symbol" from the index. It cannot find a string literal, a log text, a settings key, a comment, a line of CMake, XML, JSON or a script, or code written since the last index run. One search service over the files fills that gap for every executor in the same way: Ask (context building), local agent jobs, API jobs, outside agents over MCP, and flows.

## API (`RSCore/Search/RedSquirrelCodeSearch.h`, namespace `redsquirrel::grep`)
The namespace is `grep` because `redsquirrel::CodeSearch` is the index search of `Retrieval/`.
- `SearchQuery`: `pattern`, `regex`, `caseSensitive`, `wholeWord`, `includeGlobs`, `excludeGlobs`, `maxHits` (200), `maxBytes` (256 KB), `contextLines` (2), `timeout` (5 s); extras `focusSymbols`, `resolveSymbol`, `parallel`, `useTrigram`.
- `SearchHit`: `path` (relative, `/`), `line`, `column`, `text`, `before`, `after`, `enclosingSymbol`; extras `rank`, `inFocus`.
- `SearchResult`: `hits`, `filesSearched`, `filesSkipped`, `truncated`, `timedOut`, `cancelled`, `error`; extras `totalHits`, `omittedHits`, `omittedFiles`, `trigramSkipped`, `elapsedMs`.
- `CodeSearch(root, hub)`; `CodeSearchFor(root)` is the shared one per folder. `Search(query, cancel)` returns a `std::future<SearchResult>` and never blocks; `SearchAndWait` waits (parked on a pool worker, asserts not-UI). `SetEnclosingResolver(fn)` names the symbol of a line; CodeSearch touches no database, the caller backs the callback with the index's symbol ranges.
- `RedSquirrelCodeGrepTool.h`: one reading of the arguments `{pattern, regex?, case?, word?, include?, exclude?, max_hits?, context?}` and the text rendering, shared by the agent tool and the flow node.

## How it runs
1. Job 1 lists the files: `git ls-files -z --cached --others --exclude-standard` (the root's `.gitignore` rules, nested ones and negation come from git), cached 2 s. Not a git work tree: a walk with a small `.gitignore` matcher (root and nested files, `!`, directory-only, anchored, `**`). Always skipped: `.git`, `build`, `_build`, `out`, `obj`, `CMakeFiles`, `node_modules`, `.vs`, `cmake-build-*`; links are never followed.
2. The sorted list is cut into chunks of at least 48 files (at most 32 jobs) on the TaskHub pool (Interactive lane). The last chunk to finish merges, ranks and fulfils the promise.
3. Per file: not a regular file, over 4 MB, or a NUL in the first 8 KB means skipped (counted). Literal patterns use `boyer_moore_horspool_searcher` (case-folded copy when case does not matter). A regex with a plain run of 3+ characters (no groups or alternatives) uses that run to find candidate lines and runs `std::regex` on those lines only; other regexes run per line. A line longer than 1500 bytes is tested on its first 1500 (std::regex is quadratic).
4. Regex guard: at most 500 characters, no back references, no repeated group that holds a repeat or an alternative (`(a+)+`, `(a|aa)*`); an invalid or refused pattern comes back as `error`, nothing runs.
5. Ranking: files with a hit in a focus symbol first; then by the best hit (exact case 2, whole word 1); then path. Hits of a file stay in line order. Deterministic: parallel and serial runs give the same list.
6. Limits: `maxHits`, `maxBytes` cut the ranked list (`truncated`, `omittedHits`, `omittedFiles` say what is left); a file keeps at most `maxHits` hits and counts the rest; after `max(10 * maxHits, 2000)` stored hits the walk stops early (`truncated`, totals are then "at least"). Timeout and cancel are looked at between files and every regex call; the partial hits are returned with `timedOut` or `cancelled`.

## Trigram prefilter (`RedSquirrelTrigramIndex.h`)
Per root, in memory, filled by the searches themselves (a file that was read is recorded: first search pays). Per file a Bloom filter (2 bits per byte of content, ASCII-case-folded) of its three-byte sequences, kept with mtime and size. A literal of 3+ bytes whose sequences are not all present is skipped without reading the file. Unknown, changed, or written in the last 2 s means read as usual. About 1.5 KB per source file. It pays only for rare or absent literals (see the measurements in the branch report); common words gain nothing, so it is on by default and cheap.

## Next to the knowledge graph
The graph (symbols, calls, includes) stays the way to ask about code structure. Grep is the fallback for text and for what is not indexed. Ask uses both: the seed builder adds up to 6 grep lines (kind `grep`) for a quoted string or a code-like name the index does not resolve, inside the seed token budget, behind the setting `ask_use_grep` (default on). `enclosingSymbol` is filled from the index's symbol ranges by the caller, so a hit shows `in Axis::Home`.

## Tool contract: `code.grep` (agent registry, class read)
Arguments as above (`include`/`exclude`: a glob, a list, or comma/newline separated; globs are relative to the root, `..` and absolute globs are refused). Defaults for a model: 50 hits, 1 line of context. Runs in the sandbox root (task: the agent worktree; review: the repository checkout); nothing outside it is read. Output, grouped by file:

    path:line: text
      in Enclosing::Symbol          (when known)
    path-line- context line         (context > 0)
    … N more hits in M files

cut to 7000 bytes (the registry's 8 KB limit), 5 s limit. MCP lists it as `code_grep` through the registry, so outside agents get it with the same checks. `AgentToolBackend::enclosingSymbol` is the resolver hook; the stub backend answers a canned hit.

## Flow node: Code/Grep ("Code search", `code.grep`)
Same service, same argument reading. Inputs: pattern (Text, or the Pattern setting), folder (Text, narrows to a folder of the repository). Settings: regex, case, word, include, exclude, max hits, context lines. Outputs: hits (List, `path:line: text` per line), hits JSON (Json: path, line, column, text, symbol), summary (Text, the tool rendering for a packet), count (Number). Runs on the flow's worker thread, stops on cancel.
