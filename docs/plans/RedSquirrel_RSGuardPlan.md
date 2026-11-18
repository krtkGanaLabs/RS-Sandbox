# RS Guard for APACE: plan

> Status: parked for Phase 2. The APACE hook is not part of the Phase 1 build, and it needs APACE's own build.

RedSquirrel comes in two forms for APACE:
- **RS Guard**: small and always part of APACE, with no models and no index. A squirrel in the menu with a status light (green: connected and guarded; yellow: connecting, an approval waiting, or motion armed; red: refused, error or disconnected).
- **Full RedSquirrel**: the optional plugin or standalone app (reader, chat, flows), using the same RS Guard underneath: one set of rules.

## How a remote call reaches APACE
Claude → the remote-control MCP (`apace_mcp.py`, stdio JSON-RPC, 7 tools) → a TCP line protocol on 127.0.0.1:8790 (one command per line, reply ends with `<<END>>`) → `submit()` on a server thread → command queue → `pump()` on the GUI thread → `executeStep()` → a core verb or a registered domain verb.
- The hook lives in `ExternalLibraries.lib`; domain verbs are added from `APACEApp` through `ApaceRemoteControlRegisterVerb`.
- It is enabled at runtime by `APACE_REMOTE_CONTROL` or a `remotecontrol.enable` file next to the exe, and compiled in whenever `ApaceRemoteControl=true` (the default for every configuration).
- The menu bar already shows a robot indicator (Enabled / Connected / Not Listening).

## Where the guard goes
- One check in `pump()` before `executeStep()` runs: on the GUI thread, so it can read simulation and armed state safely, and one place covers core and domain verbs.
- Injected like `RegisterVerb`: `ApaceRemoteControlSetGuard(verdict (*)(client, line, reason))` answering Allow / Ask / Refuse; `APACEApp` provides the function.
- `Command` gets a `client` field; a `hello <client>` verb names the caller, unnamed callers get read-only.
- A refusal answers `err refused: needs approval at the machine` and turns the light yellow; once a person approves, the same request is allowed once, for a short time.
- Log-only mode first: the guard always answers Allow and logs. Then enforce verb by verb, agreed with the team that owns the remote control.
- A second check at the top of `AxisBase::StartCommand` for remote callers: the motion backstop.
- Their Python stays unchanged; the C++ hook change needs their agreement.

## Verb table
- **Read → allow**: `ping help list find get exists text stats sysinfo wait_for wait_gone autowait focus hover moveat`, all `*.list` / `*.info`, `nodes.links`, `nodes.rects`, `process.refs`, `process.peek`, `graph.*`, `config.list`, `log.file`, `visu.cameras`, `sim.speed` without an argument.
- **View and debug → allow and log**: `visu.show/hide/solo/camera`, `log.level`, `multiaxis.debuglog`, `sim.speed <x>`.
- **GUI input → simulation: allow; otherwise ask**: `click dblclick rclick clickat rclickat drag rdrag dragkey type key setvalue settext check`. The biggest gap: a click on a power, homing or move button moves the machine without any domain verb.
- **Process edits → simulation: allow; otherwise ask; refuse while an execution runs**: `nodes.add/delete/connect/move/paste/group/undo/redo/select/copy`, `process.open/delete/import`.
- **Config → always ask**: `config.load`, `config.reload`, `multiaxis.syncstart`, `quit`.
- **Motion → simulation or armed locally only**: `axes.move`, `multiaxis.move`, `process.start`, `process.continue`, and `axes.cmd` with a motion command.
- **Stop → always allow**: `axes.cmd <axis> Stop` (and Abort). `process.pause` and `process.reset` do not stop motion in flight.
- **File paths → allowlist** on top of the class: `screenshot`, `visu.shot`, `process.export/import/peek`, `config.load/reload`.
- **Unknown verb → refuse.**

## Risks found
1. Every build, Release included, carries an unauthenticated local input server once enabled.
2. `nodes.paste x y` uses `std::stof`, which throws on bad input; there is no try/catch around domain handlers.
3. `nodes.add/delete/connect` skip the `IsAnyExecutionActive()` guard that other edit verbs have.
4. `process.reset` reads `IsExecutionActive()` right after an asynchronous reset.
5. `multiaxis.move` starts a detached thread that can outlive shutdown.
6. The out-of-process actions of `apace_quit` (taskkill, dialog Abort, restarting the exe) stay outside any in-app guard.

## Questions for the remote-control team
- Does the axis text adapter have an `Abort`, or only `Stop`?
- After `config.reload` swaps simulation and hardware, should an armed state survive?
- Is a guard callback in `RemoteControl.cpp` acceptable, or do they prefer to own the check?
- Should the hook stay in Release builds?

## Working rules
- No analysis runs on APACE: only the files needed are read.
- APACE evaluation cases stay private.
