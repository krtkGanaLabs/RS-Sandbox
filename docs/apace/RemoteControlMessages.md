# APACE remote control: messages of the APACE page and of a clean close

What RedSquirrel sends and the reply shape it reads. One line per request; the reply ends with the usual end marker.
Fields are separated by a tab where a row has several. A message APACE does not have is answered `err unknown verb`:
RedSquirrel then hides that part ("needs a newer APACE remote control") and reports no error. The stand-in used by
RedSquirrel's tests answers in exactly these shapes.

## Read only

| Message | Reply |
|---|---|
| `app.info` | `ok`, then one `key=value` per line: `version=`, `user=` (`-` for nobody), `licence=licensed\|demo\|expired`, `machine=Powerup\|Init\|Idle` |
| `sim.state` | `ok simulation=on` or `ok simulation=off` |
| `process.check <name>` | `ok <name>` TAB `problems=<n>`, then one row per problem: `<kind>` TAB `<node name>`; kind is `dangling` or `deadend` |
| `log.tail <after-id> <max>` | `ok last=<newest id>`, then at most `<max>` rows with an id above `<after-id>`, oldest first: `<id>` TAB `<time>` TAB `<level>` TAB `<text>`; level is `INFO`, `WARN` or `ERROR`; ids only grow |
| `app.dirty` | `ok modules=<n>`, then one module name per line (`ProcessManager`, `McPar`, ...) |
| `axes.list` | `ok`, then one row per axis: `<name>` TAB `sim\|hw`, then any of `power=0\|1`, `pos=<number>`, `homed=0\|1`, `state=<text>`, each after a TAB; a field that is missing shows as "-" |
| `process.list` | as today; a row may end with TAB `group=Global` or TAB `group=Definition` (after the open flag, which is empty when the process is not open). Without it the page shows one list |

## Ending the session

| Message | Reply / effect |
|---|---|
| `sim.off` | `ok sim.off`, or `ok already-off`; `err refused <reason>` while an execution is active. RedSquirrel sends it only before a close or restart, and only when it switched simulation on itself |
| `app.close save` | saves what is unsaved and closes without the dialog: `ok closing`; `err refused <reason>` while a process runs |
| `app.close discard` | closes without saving and without the dialog: `ok closing`; same refusal |

## Not there yet
- The selected process cannot be read or set over remote control, so RedSquirrel cannot put it back. A pair such as
  `process.selected` / `process.select <name>` would close that gap.
