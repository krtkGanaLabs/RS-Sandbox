---
source: RSCore/Review/RedSquirrelStaticChecks.cpp
sha256: 4e4b6da5cf8cdf56e80e4604ac229c6fa2eb6ec4ffadcc58c31d464feb150225
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelStaticChecks.cpp
**In one line:** Runs the built-in C++ code checks (tree-sitter parse plus rules) over files and builds the reports.

## How it works
- `StaticCatalogue()` lists the built-in checks. `StaticChecksUpTo(level)` picks the ones at or below a level, and level 1 is the default.
- `RunStaticChecks()` reads each file, skips files of 4 MB or more, and calls `CheckSource()`. It stops early when `options.cancelled` says so, and it reports progress.
- `CheckSource()` parses the file with tree-sitter (`tree_sitter_cpp`) and walks the syntax tree. The `Limits` struct sets thresholds such as 80 lines per function.
- Naming and banned-API rules use regexes. `CompiledRegex()` caches them under a mutex, and `NameMatches()` and `SearchMatches()` turn regex errors into "no match".
- Rules from a rules file (`options.rules`) add or change checks. Each run keeps its own copy of the rule info and citations.
- `StaticReportMarkdown`, `Html`, `Sarif`, `JUnit`, `Csv` and `Json` write the report. `StaticRunFromJson()` reads a saved JSON report back.

## Who uses it
- `RSCore/Command/RedSquirrelStaticCommands.cpp` -> `RunStaticChecks()`, `StaticReportMarkdown()`.
- `RSCore/Nightly/RedSquirrelNightlyStatic.cpp` -> `RunStaticChecks()` for the nightly run.
- `RSCore/Flow/Nodes/RedSquirrelCodePrNodes.cpp` -> `RunStaticChecks()` and `StaticReportJson()` in the PR flow.
- `RSCore/Command/RedSquirrelPrContextCommands.cpp` -> `StaticReportJson()`, `StaticReportCsv()`.
- `RSCore/Review/RedSquirrelReportFiles.cpp` -> `StaticRunFromJson()` to load saved reports.

## Watch out for
- Files of 4 MB or more are skipped without a finding. They are also not counted in `run.files`.
- Regex patterns longer than `kLongestPatternLine` (2000) and names longer than 2000 characters are not searched. Keep those limits.
- Changing a check's id or level changes what saved reports and `StaticChecksUpTo()` return.
