# APACE remote control: messages of the APACE page and of a clean close

What RedSquirrel sends and the reply shape it reads. One line per request; the reply ends with the usual end marker.
Fields are separated by a tab where a row has several. A message APACE does not have is answered `err unknown verb`:
RedSquirrel then uses the older message named below, or hides that part ("needs a newer APACE remote control"), and
reports no error. The stand-in used by RedSquirrel's tests answers in exactly these shapes.

Status: interim. `process.groups` is a guess until its format is fixed; the rest follows the APACE side's interim table.

## Read only

| Message | Reply | Without it |
|---|---|---|
| `app.info` | `ok`, then one `key=value` per line: `version=`, `user=` (`-` for nobody), `licence=licensed\|demo\|expired`, `machine=Powerup\|Init\|Idle` | header shows connection only |
| `sim.state` | `ok simulation=on` or `ok simulation=off` | `app.state` is used |
| `axes.state` | `ok`, then one row per axis: `<name>`, then any of `power=0\|1`, `pos=<number>`, `homed=0\|1`, `state=<text>`, each after a TAB | `axes.list` |
| `axes.list` (existing) | one row per axis: `<name>` TAB `<type>` TAB `sim\|hw` TAB `<state>` TAB `<encoderPos>` TAB `<targetPos>` | - |
| `process.groups` (format pending) | `ok`, then one row per process: `<group>` TAB `<process>`; groups are `Global`, `Definition` | one list, no groups |
| `process.list` (existing) | unchanged | - |
| `process.check <name>` | `ok <name>` TAB `problems=<n>`, then one row per problem: `<kind>` TAB `<node name>`; kind is `dangling` or `deadend` | `graph.problems` |
| `graph.problems` (existing) | free-text lines, one per problem, for all graphs together. A line counts for a process when it contains the process name as a whole word; other lines are shown under the list | no graph chip |
| `log.tail <after-id> <max>` | `ok last=<newest id>`, then at most `<max>` rows with an id above `<after-id>`, oldest first: `<id>` TAB `<time>` TAB `<level>` TAB `<text>`; level is `INFO`, `WARN` or `ERROR`; ids only grow | log hidden |
| `app.dirty` | `ok modules=<n>`, then one module name per line (`ProcessManager`, `McPar`, ...) | `quit`, then "answer it in APACE" |

Where the fields show on the page: the axes table has Position, Homed and State. From `axes.list` the position is the
encoder position and Homed shows "-".

## Ending the session

| Message | Reply / effect |
|---|---|
| `app.close save` | saves what is unsaved and closes without the dialog: `ok closing` |
| `app.close discard` | closes without saving and without the dialog: `ok closing` |

Both are refused with `err refused <reason>`; RedSquirrel shows the reason and closes nothing. Known reasons: a process
runs, and `simulation-off` (global simulation is off).

Because of `simulation-off`, RedSquirrel does not switch simulation back off before a close, and `sim.off` is not
sent at all. When RedSquirrel switched simulation on, `app.dirty` may therefore name `McPar`; the person then chooses
Save, Discard or Cancel. Save would keep simulation on in what is saved.

## Not there yet
- The selected process cannot be read or set over remote control, so RedSquirrel cannot put it back. A pair such as
  `process.selected` / `process.select <name>` would close that gap.
