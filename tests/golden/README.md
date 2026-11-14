# Golden facts

`world_facts.json` holds facts about the demo world's machine code base (`tests/ui/fixtures/world_src`).
A person read them from the source; they were not produced by running the indexer.
`RSCore/Tests/RedSquirrelWorldFactsTests.cpp` indexes the code base and compares.

## What is in it

- `calls`: for 13 methods, the exact callers and callees (qualified names). A test body is named like the index names it, `TEST(Suite, Name)`.
- `symbols`: for 8 files, the classes, methods and data members the file declares or defines.
- `includes`: for 10 files, the files they include and, for some, the files that include them.
- `modules`: the files of each module (the first folder; `.` is the root).
- `search`: 10 symbol searches and the files that are a right top answer (a method is declared in the header and defined in the .cpp, so both count).

## How to review it

Check each entry once against the source, nothing else is needed:

1. `calls`: open the method's `.cpp`, read its body, list the calls to other `mach::` methods; library calls (`std::`, `push_back`, a lock) give no entry. Then grep the code base for the method name to find the callers, tests included.
2. `symbols`: open the file and count what it declares.
3. `includes`: `grep -rn '#include "' tests/ui/fixtures/world_src` shows every link; resolve `../` by hand.
4. `modules`: `ls` each folder.
5. `search`: the query must name exactly one thing in the code base.

When the test fails, the message shows the fact and the actual list. Decide which side is wrong: fix the fact if the source says so, otherwise it is a fault of the indexer, and the expectation stays.
If `gen_world_src.py` changes the code base, the facts must be reviewed again.
