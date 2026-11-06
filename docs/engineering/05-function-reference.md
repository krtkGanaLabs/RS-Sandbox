# Public function reference

## `CairnCore`

Repository: `open_repository`, `repositories`, `repository`, `index`,
`index_status`, `list_files`, `read_file`, `outline`.

Graph: `graph_queries`, `run_graph_query`, `graph_stats`, `references`.

Conversation: `new_conversation`, `conversations`, `messages`, `ask`,
`ask_stream`, `resume`, `pending`, `pin`, `unpin`, `pins`.

Changes and diagnostics: `get_proposal`, `apply`, `reject`, `revert`, `trace`,
`health`, `retrieve`, `repository_profile`, `purge`.

`ask_stream(conversation_id, request, on_event, cancel=None)` is
transport-neutral. `on_event` receives dictionaries using `start`, `stage`,
`token`, `ping`, `done`, and `error`.

## `LlmBackend`

`health`, `ensure_model`, `generate`, `stream`, `tokenize`, `provenance`,
`close`.

`LlamaBackend` implements the protocol with one serialized context owner.

## `CairnBridge`

The C++ GUI-facing methods and `EventType` values are unchanged from the old
client except for the type name. `PollEvents()` remains the only UI-thread read.
`BaseUrl()` returns `embedded Python` for legacy panel presentation.
