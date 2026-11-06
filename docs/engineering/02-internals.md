# Internals

See [../architecture.md](../architecture.md) for the process and layer model.

Important concurrency rules:

- `CairnBridge` performs Python calls on one worker and acquires the GIL only
  around those calls.
- `LlamaBackend._ContextOwner` is the only thread that touches the llama context.
- Indexing may run concurrently, but model operations are queued.
- SQLite remains in WAL mode because the CLI can still be a separate process.

Streaming retains the `start`, `stage`, `token`, `ping`, `done`, and `error`
event vocabulary. Events are callbacks into the C++ queue; no wire encoding is
involved.
