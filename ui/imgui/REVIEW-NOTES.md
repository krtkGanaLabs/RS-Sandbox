# Native bridge review notes

The load-bearing invariants are:

- `RedSquirrelBridge` preserves the existing job queue, event queue, `PollEvents()`,
  correlation fields, and `EventType` values.
- Only the worker thread acquires the GIL or calls Python.
- The UI receives authoritative `done` payloads after progressive token events.
- No socket, HTTP parser, line buffer, reconnect path, or fallback path remains.
- The executable changes its working directory to its own folder before
  initializing embedded Python, so the portable runtime, `.env`, and model path
  resolve consistently.
