---
source: RSCore/Index/RedSquirrelResolver.cpp
sha256: 20f23e8c193666a3b8daa76f09f9663c60e2e41b8bcaff9b50336d4e56b50136
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelResolver.cpp
**In one line:** Turns the names each parsed file wrote into scored graph edges, such as calls, overrides, inheritance and member use.

## How it works
- `Resolver` has three static entry points: `Resolve` (all files), `ResolveChanged` (only the files a change can affect) and `HasWakeUpCalls`.
- Each run builds a `Resolution` object. It indexes symbols (`BuildIndex`, `Add`) and then adds edges: `AddContains`, `AddIncludes`, `AddInherits`, `AddCalls`, `AddPassedFunctions`, `AddMemberUses`, `AddWakeUps`.
- For each call, `ResolveCallee` tries the rules from strongest to weakest, such as `qualified_name`, `same_file`, `receiver_type` and `global_unique`, narrowing overloads by argument count and type.
- Each edge gets a confidence from the `Confidence` table. Calls into outside code match nothing and are dropped.
- `ResolveChanged` uses `Affected` to pick the files that can differ, then links only those. It returns `std::nullopt` when that cannot be decided safely.

## Who uses it
- `RSCore/Index/RedSquirrelIndexPipeline.cpp` -> calls `Resolve`, `ResolveChanged` and `HasWakeUpCalls`, then writes the result with `SyncGraph` or `SyncGraphFiles`. It checks `ResolverVersion` against `Resolver::kVersion`.
- `RSCore/Tests/RedSquirrelResolverTests.cpp` -> tests the rules and confidences.
- `RSCore/Tests/RedSquirrelStabilityTests.cpp` -> calls `Resolve` in a stability test.

## Watch out for
- `kVersion` must be raised when a rule changes, or stored links stay old. `kCompatibleVersion` says which stored graphs are still valid.
- Partial links are unsafe for wake-up calls (`HasWakeUpCalls`) and for links made across files (`foreignAttribution`). In those cases the code relinks everything.
- The `Confidence` table is looked up with `confidence.at(rule)`, so a new rule name must be added there first.
