# APACE remote control: the messages RedSquirrel uses

The formats as confirmed by the APACE side on 2026-11-24: what RedSquirrel sends, the reply it reads, and what it
does with it. Only syntax, replies and behaviour; nothing of APACE's code. The stand-in used by RedSquirrel's tests
answers in exactly these shapes.

## General
- One line per request; the reply ends with the usual end marker. Rows are TAB separated; words are split on
  whitespace, so a name with a space cannot be addressed.
- Reads work before login.
- A refusal is `err refused <reason>`; another error is `err <problem>`; an unknown verb is `err unknown verb`.
- A message this APACE does not have: RedSquirrel uses the older message named below, or hides that part
  ("needs a newer APACE remote control"). It reports no error.
- `axes.list` and `process.list` keep their existing replies.

## The write gate
For `process.select` and `param.set`, in this order:

| Refusal | RedSquirrel says |
|---|---|
| `err refused no active session` | nobody is logged in: log in to APACE |
| `err refused simulation-off` | global simulation is off in APACE (simulation-off) |
| `err refused running` | a process is running: stop the run first |

`app.close` is allowed while simulation is off: only `no active session` and `running` refuse it.

## Read only

| Message | Reply | What RedSquirrel does with it |
|---|---|---|
| `app.info` | `ok`, then lines `version=…`, `user=…` (`-` for nobody), `licence=licensed\|demo\|expired`, `machine=<state>`. States: Powerup, Init, InitWithAlarm, Idle, IdleWithAlarm, Setup, Ready, Executing, Stopping, Checking, Pausing, Paused, AlarmPaused, Abort | header of the APACE place; the four alarm states (InitWithAlarm, IdleWithAlarm, AlarmPaused, Abort) show in the error colour |
| `sim.state` | `ok simulation=on` or `ok simulation=off` | known; the page reads simulation from `app.state` |
| `process.check <name>` | `ok <name>` TAB `problems=<n>`, then per problem `<kind>` TAB `<node title>`. Kind is `deadend`, `dangling`, `cycle` or `other`; with `other` the second field is the whole problem text. Child graphs are included. An unknown process: `err no process "<name>"; have: …` | graph chip per process: "fine", "3 dangling nodes", "1 dead end", "2 cycles", or "4 graph problems" for several kinds; the list as a tooltip. After an error no chip is shown. Without the message: `graph.problems` |
| `graph.problems` (older) | free-text lines, one per problem, for all graphs together | fallback for the chip: a line counts for a process when it contains its name as a whole word; other lines show under the list |
| `process.groups` | `ok`, then per process `<name>` TAB `<state text as in process.list>` TAB `<open>` or empty TAB `group=Global\|Definition` | the process list in two groups, Global first. Without the message: one list |
| `process.selected` | `ok <name>` or `ok -`; "selected" is the process open in the editor | known; not used yet |
| `axes.state` | `ok`, then per axis `<name>` TAB `sim\|hw` TAB `power=0\|1` TAB `pos=<number>` TAB `homed=0\|1` TAB `state=<text>`. All fields are always present; `pos=-` when the axis is not connected; the state text can hold spaces (`InPos`, `Move +`, `Homing`, `Offline`, `PwrOff`) | the axes table. Without the message: `axes.list` |
| `axes.list` (existing) | per axis `<name>` TAB `<type>` TAB `sim\|hw` TAB `<state>` TAB `<encoderPos>` TAB `<targetPos>` | fallback for the axes table: Position is the encoder position, Homed shows "-" |
| `log.tail <after-id> <max>` | `ok last=<newest id>`, then oldest first `<id>` TAB `<time>` TAB `INFO\|WARN\|ERROR` TAB `<text>`. `<time>` looks like `[2026:11:24 22:14:58.788]` (brackets and a space, no TAB). `max` is clamped to 1000; DEBUG lines are not listed. Ids restart at 1 when APACE restarts; lines are lost if more than 1000 arrive between two calls. Bad arguments: `err need: log.tail <after-id> <max>` | the APACE log of the place and the last lines of a failed run's report. The clock part of the time is shown, the whole time as a tooltip. A newest id below the last one seen means APACE restarted: the list starts again from id 0 |
| `app.dirty` | `ok modules=<n>`, then one of `ProcessManager`, `McPar`, `Visu` per line. `err refused running` while an execution is active | asked when the link connects (before its first command), and before Close and Restart |
| `process.trace` | `ok steps=<n>`, then `<index>` TAB `<node name>` TAB `<node type>` TAB `<duration ms>` TAB `ok\|failed\|running`; only while the time profiler records. Without a recording: `err no trace: the time profiler holds no recording` | known; not used yet |
| `data.get <object> <field>` | `ok <value>`; `err unknown object`; `err unknown field`. Objects: `machine` (`state`, `substate`) and any axis by name (`pos`, `target`, `state`, `power`, `homed`, `sim`, `connected`) | known; not used yet |
| `param.get <module> <name>` | `ok 0\|1`; `err unknown module`; `err unknown param`. Modules `Global` and `Definition`, case-insensitive; only global bool switches | known; not used yet |

## Changes something

| Message | Reply / effect | What RedSquirrel does |
|---|---|---|
| `sim.off` | `ok sim.off` or `ok already-off`. Errors: `err refused no active session`, `err refused running`, `err refused axis not at standstill: <axes>`, `err SetGlobalSimulation failed`. Never refused because simulation is off; does not touch homing | sent only at Close or Restart, and only when RedSquirrel switched simulation on itself. A refusal stops the close: "an axis is still moving (<axes>): wait until it stands still" |
| `app.close save` | saves only what is unsaved, then closes without any dialog: `ok closing`. If saving fails: `err save failed: <module>`, and APACE stays open. Refused with `no active session` or `running` | after the person chose Save |
| `app.close discard` | closes without saving and without a dialog: `ok closing`. Same refusals | after the person chose Discard, and at once when nothing is unsaved |
| `param.set <module> <name> <value>` | `ok old=0\|1`. Value: `0 1 true false on off`. Errors: `err unknown module`, `err unknown param`, `err invalid value not a boolean (0\|1\|true\|false\|on\|off): <value>`, the write gate. The module counts as unsaved until the old value is set back | not sent by the link |
| `process.select <name>` | `ok selected`; `err unknown process`; the write gate; `err refused licence invalid and demo expired`. It switches the operator's editor to that process | not sent by the link |

## Close and Restart, step by step
1. A process is running: nothing is sent, "<process> is running: stop the run first". An execution that is over but
   still held is reset (`process.resetall`).
2. If RedSquirrel switched simulation on itself: `sim.off`. If APACE refuses it (an axis still moving, nobody logged
   in), the reason is shown and the close stops there.
3. `app.dirty`. Nothing unsaved: `app.close discard`. Something unsaved: RedSquirrel names the modules and offers Save,
   Discard and Cancel, then sends `app.close save` or `app.close discard`. A refusal is shown in words and nothing
   is closed.
4. RedSquirrel never sends APACE's plain `quit`: APACE's normal close can show its Unsaved Changes dialog, also for
   graph problems.
5. An older APACE that still refuses `app.close` with `simulation-off`: "APACE is asking about unsaved changes: answer
   it in APACE"; RedSquirrel waits for APACE to end and reports no error.
6. An APACE without `app.dirty` and `app.close`: "This APACE cannot be closed from RedSquirrel (it needs a newer APACE
   remote control): close it in APACE"; the same wait, no error.

## Unsaved before RedSquirrel's first command
A fresh workspace is unsaved (ProcessManager and McPar) until the first save in APACE. When `app.dirty` names modules
at the moment the link connects, the APACE place shows "APACE had unsaved changes before RedSquirrel started: save them
in APACE". RedSquirrel never saves on its own. Refresh asks again.
