# What this tool stores on disk

Written because "it does not store source code" turned out to be **false** as
originally claimed, and a security review deserves the real answer rather than
the flattering one.

Verify it yourself rather than trusting this page:

```
python scripts\verify_no_retention.py --repo C:\work\engine
```

That extracts distinctive lines from your source tree and searches every file
the tool writes for them, reporting exactly what it finds and where. Anything it
reports that is not listed below is a defect.

---

## Everything lives in one directory

| Platform | Location |
|---|---|
| Windows | `%LOCALAPPDATA%\cairn` |
| macOS | `~/Library/Application Support/cairn` |
| Linux | `$XDG_DATA_HOME/cairn` or `~/.local/share/cairn` |

Deleting that directory removes every trace of the tool's state. Nothing is
written anywhere else — no registry keys, no temp files outside the OS temp
directory, no files beside your source.

---

## What is stored, honestly

| Location | Contains source code or prompts? | Why |
|---|---|---|
| `cairn.db` → `files`, `symbols` | **No** | Paths, line numbers, hashes and symbol names only. Content is read from disk on demand. |
| `cairn.db` → `graph_edges` | **No** | Relationships between symbol ids. |
| `cairn.db` → `messages` | **Yes** | Your questions, and answers that frequently quote code. This is the chat history; the feature is the storage. |
| `cairn.db` → `proposal_files` | **Yes — full file text** | A change proposal holds the before and after content so a diff can be rendered. |
| `cairn.db` → `trace_steps` | **Off by default** | Tool inputs and outputs contain source excerpts. Not stored unless `privacy.store_trace_payloads` is on; step names, timings and errors always are. |
| `checkpoints.db` | **Yes, transiently** | Suspended agent state includes retrieved excerpts. Deleted when a run completes, unless a change is genuinely awaiting a decision. |
| `backups/` | **Yes — by design** | A copy of each file before an approved change is applied, so it can be undone. |
| `cairn.db` → `doc_chunks` | **Yes — document text** | Sections of your repository's documents (`.md`, `.rst`, `.txt`, `README`) and build files (`CMakeLists.txt`, `*.sln`, `Makefile`), stored so prose can be searched and ranked. This is the one table holding file *text* rather than line ranges into files on disk: it lives in the user data directory, outside the repository, so it is not covered by the repository's own access controls and survives the checkout being deleted. Source code is never stored here. Rebuilt on the next index; removable with `cairn purge --docs`. |
| `cairn.db` → `repo_profile` | **Yes — excerpts** | The repository profile: directory shape and declared type names (no content), plus README excerpts and the build commands your documentation lists. Derived data, rebuilt on the next index; removable with `cairn purge --profile`. |
| `cairn.log` | **No** | Paths, counts, timings, errors. No file content and no prompt text. |

Nothing is transmitted anywhere. This page is about what persists locally.

---

## The profile, and why documentation is different

The repository profile reads files the code index deliberately ignores - README,
QUICKSTART, CMakeLists - because questions like "how do I build this" cannot be
answered from C++ symbols. That widens what the tool reads from *your source* to
*your source and your documentation*, and it is worth being explicit about two
consequences.

**It is a retention location.** Doc excerpts and documented commands are stored
in `cairn.db`. They are derived - deleting them costs one reindex - but while
they exist they are text taken from your repository, and they are listed in the
table above and removable by `cairn purge --profile` like everything else.

**Documentation is untrusted input.** Source comments already reach the model,
so this is not a new category, but it is a wider one: a README is prose that a
person wrote to be followed, and a model reading it may treat it as instruction
rather than evidence. The profile is therefore framed as quoted material when it
reaches a prompt, and nothing in it can reach a tool call or a filesystem path -
the named-query boundary and `safe_join` are unchanged and sit underneath it.

## Reducing it

Settings under `privacy` in the configuration:

| Setting | Default | Effect |
|---|---|---|
| `store_trace_payloads` | `false` | Keep tool inputs/outputs in traces. Off means excerpts are never written there. |
| `store_proposal_original` | `true` | Keep pre-change file content. Off stores only the unified diff; the diff is still correct because it is computed before the decision to store. Costs the side-by-side original pane. |
| `purge_checkpoints_on_completion` | `true` | Delete suspended agent state once a run finishes. |

For the strictest posture, in `.env`:

```
CAIRN_PRIVACY__STORE_TRACE_PAYLOADS=false
CAIRN_PRIVACY__STORE_PROPOSAL_ORIGINAL=false
CAIRN_PRIVACY__PURGE_CHECKPOINTS_ON_COMPLETION=true
```

That leaves `messages` and `backups` as the only places source-derived content
persists — the chat history you asked for, and the undo copies that protect you
from an applied change.

---

## Removing it

```
cairn purge --all          # everything below, then compacts the database
cairn purge --traces       # run traces and their steps
cairn purge --checkpoints  # suspended agent state
cairn purge --proposals    # change proposals and any stored file text
cairn purge --chats        # conversations, messages and pins
cairn purge --logs         # rotating log files
```

`purge` runs `VACUUM` afterwards, so deleted text is not left behind in
unreclaimed database pages — a plain `DELETE` in SQLite would leave it readable
on disk.

Deleting the data directory achieves the same thing and needs no tooling.
