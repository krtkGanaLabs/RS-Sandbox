# RS Guard (beta)

One check for every remote-control command before APACE runs it: **allow**, **ask at the machine**, or **refuse**. Every check is logged.

This folder builds on its own. Nothing in APACE, RSCore or the main RedSquirrel build refers to it yet.

## Ground rules
- **No AI anywhere near APACE.** The guard library has no model, no network, no index, no threads of its own, and reads no rule file at run time. It is a compiled-in table and plain C++20 with no other dependencies. The decision is deterministic and takes microseconds on the GUI thread.
- **Fail closed.** An unknown verb, an unknown axis command, CR/LF/NUL in a line, or a file path outside the allowed folders is refused.
- **Stop is never held back.** `axes.cmd <axis> Stop` / `Abort` is allowed from any caller, in any state.
- **Unnamed callers are read-only.** A caller names itself with `hello <client>` (proposed; not in their hook yet).

## Verb sets: base and the others
| File | Owner | What |
|---|---|---|
| `verbs/base.json` | their hook (`RemoteControl.cpp`) | core verbs: read, UI state, GUI input, hook settings, files, `quit`, proposed `hello` |
| `verbs/apace-domain.json` | APACEApp (`RemoteControlDomain.cpp`) | domain verbs grouped by area: nodes, process, axes, multiaxis, config, log, sim, graph, visu |
| `verbs/axis-commands.json` | axis text adapter | the command word of `axes.cmd <axis> <command>` |
| `verbs/local.json` | this site or team | can only tighten: a verb or `axes.cmd <Command>` can become `ask` or `refuse`, nothing else |

Classes and their rules:

| Class | Rule |
|---|---|
| `read` | allow, any caller |
| `view` | allow, named callers |
| `sim_else_ask` | simulation: allow; otherwise ask (GUI input, `BrakeEng`, `ClearError`) |
| `process_edit` | a process is running: refuse; simulation: allow; otherwise ask |
| `ask` | always ask (config, `quit`, `BrakeRel`, `ResetController`, `strictclick off`) |
| `motion` | simulation (the axis's own state when the verb names one) or armed at the machine: allow; otherwise refuse |
| `stop` | always allow |
| `refuse` | never (e.g. `log.level None`) |

**Argument rules** change the class by the first argument: `sim.speed 4` is `view` (plain `sim.speed` is `read`), `strictclick off` asks, and `log.level None` is refused.

**Paths:** verbs marked `paths` (`screenshot`, `visu.shot`, `process.export/import/peek`, `config.load/reload`) must name files inside `MachineState::allowedFolders`. With no folders set, any path argument is refused.

## Keeping in step (continuous merge)
```
rsguard sync   verbs --core RemoteControl.cpp --domain RemoteControlDomain.cpp --axis AxisCommandTextAdapter.cpp
rsguard gen    verbs RSGuard/RSGuardVerbTable.inl
rsguard export verbs ../../integration/apace/rsguard-verbs.json
```
1. **`sync`** scans their sources and lists verbs that are **new** (refused until someone classifies them in the JSON) or **gone**. It exits 1 on drift, so a CI job or a pre-merge check can run it whenever their files change.
2. Classify the new verbs in the matching JSON file, in a normal reviewed commit.
3. **`gen`** writes the compiled table. The build runs `rsguard verify`, and a test compares the checked-in `.inl` with the JSON, so a stale table cannot slip through.
4. **`export`** writes the same table for RedSquirrel, so its own MCP client (`apace_do_read`, the read-only allowlist) and the guard share one source. The export includes `readOnly`, the list RedSquirrel may send without asking.

## Logging (GEAR)
`RSGuard::SetSink(record)` receives a `GuardRecord` for every check. `ToJsonLine(record)` gives one JSON line in the activity-log style: time, `kind: rsguard`, client, line, verb, class, rule, verdict, reason, mode, and the table hash.

GEAR's logger plugs in here, as does APACE's own log. I couldn't read GEAR's code from this session, so the adapter is a few lines to add once its API is at hand.

## Using it in APACE (needs the Netherlands team's agreement)
```cpp
redsquirrel::guard::RSGuard guard({ redsquirrel::guard::GuardMode::LogOnly });  // log-only first
guard.SetSink([](const auto& record) { GearLog(redsquirrel::guard::ToJsonLine(record)); });

// In pump(), at `if (!cmd->started)`, through an injected callback like RegisterVerb:
const auto decision = guard.Check(cmd->client, cmd->line, CurrentMachineState());
if (decision.verdict != redsquirrel::guard::Verdict::Allow)
    reply(redsquirrel::guard::RSGuard::ReplyText(decision));   // "err refused: needs approval at the machine (#3) ..."
```
- The approval prompt calls `guard.Pending()`, `Approve(id)` and `Reject(id)`. An approved line runs once for the same caller, within the approval lifetime (60 s by default).
- The menu-bar light reads `guard.Light(connected, armed)`: red, yellow or green, a headline, and the last 8 lines. This extends their robot indicator.
- `Evaluate()` is the rules without approvals or logging. RedSquirrel's own client can use the same function.

## Files
| File | Role |
|---|---|
| `RSGuard/RSGuard.*` | rules (`Evaluate`), the guard (`Check`, approvals, log-only, light), JSON records |
| `RSGuard/RSGuardVerbTable.*` | compiled table and lookups; the `.inl` is generated |
| `Tools/VerbSets.*`, `Tools/rsguard_main.cpp` | `rsguard` tool: load, validate, gen, verify, sync, export, check |
| `Tests/` | 23 tests: rules, axis commands, paths, smuggled lines, approvals, expiry, log-only, records, light, local-only-tightens, drift, export |

## Build
```
cmake -S beta/RSGuard -B build/rsguard
cmake --build build/rsguard
ctest --test-dir build/rsguard
```
By default, nlohmann/json and googletest come from the repository's `third_party/` folder (override with `RSGUARD_JSON_DIR` / `RSGUARD_GTEST_DIR`). APACE links only the `RSGuard` library.

Verified on Linux (g++ 13): 23 of 23 tests pass, and the tests are clean under ASan/UBSan. Not built with MSVC yet.

## Open
- **Core scan patterns** (`verb == "x"`, `{ "x", handler }`) are a guess at how `RemoteControl.cpp` dispatches. Check them with one `rsguard sync --core` run and adjust if needed. The domain scan (`RegisterVerb("x"`) matches their documented API.
- **Path arguments:** any word with a separator, a drive or a file extension is treated as a path. Confirm this against the real argument forms of `screenshot` and `config.load`.
- **Current file format:** the format of the existing `integration/apace/rsguard-verbs.json` is unknown to me. RedSquirrel's reader may need a small change to read `rsguard-verbs/1`.
- **Not reachable from inside APACE:** `taskkill`, the native-dialog Abort and `Popen` in their Python are actions no in-app guard can see.
- **Their hook (needs agreement):** the `hello` verb and the `client` field per connection.
