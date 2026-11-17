---
source: RSCore/Index/RedSquirrelCppParser.cpp
sha256: 5560dca37022eb8b5f922e92112585b7315bf44388a8108a223715c1890623d9
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelCppParser.cpp
**In one line:** Reads one C++ file with tree-sitter and returns its symbols, includes, calls and uses as a `ParsedFile`.

## How it works
- `CppParser` owns a tree-sitter parser (`ts_parser_new`, set to the C++ grammar) and is not thread-safe.
- `Parse` first unwraps declaration macros (`UnwrapDeclarationMacros`), then parses the text with `ts_parser_parse_string`.
- A `Walker` visits the syntax tree. `Visit` and `Children` dispatch to `OnClass`, `OnFunction`, `OnInclude`, `OnCall`, `OnVariable` and `OnMemberUse`, and track the scope and enclosing function.
- `AddModulesConceptsAndMacros` and `RecoverNamespaceScopes` pick up what the grammar may miss, using line-based matches.
- If the tree has errors, `DescribeErrors` adds a diagnostic. The file still returns what was parsed.
- `kVersion` and `kCompatibleVersion` mark the parse results so the index knows when to re-parse.

## Who uses it
- `RSCore/Index/RedSquirrelIndexPipeline.cpp` -> one `CppParser` per worker thread, calls `Parse` on each loaded file.
- `RSCore/Review/RedSquirrelReview.cpp` -> one `CppParser` to parse changed files for review.
- `RSCore/Agent/RedSquirrelReviewJob.cpp` -> parses files for the review job.
- `RSCore/Tests/RedSquirrelCppParserTests.cpp` -> tests classes, calls, macros and broken files.

## Watch out for
- Do not share one `CppParser` between threads. The pipeline creates its own per thread for this reason.
- `kVersion` must be raised when parse output changes, or stored facts stay old.
- `Parse` must keep working on broken code. A parse failure returns a diagnostic, not an exception.
