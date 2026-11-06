# Cairn ImGui host

`main.cpp` owns the Win32/D3D11 frame loop and an embedded Python interpreter.
`RedSquirrelBridge` owns the job worker and event queue. The UI thread calls only
request methods and `PollEvents()`; it never touches Python or holds the GIL.

The bridge imports `cairn.bindings`, calls `CairnCore`, and passes JSON strings
across the boundary. Streaming events are Python callbacks, not NDJSON.

Build prerequisites:

- Dear ImGui docking branch
- nlohmann JSON
- Python 3.11 development/embedding files
- pybind11

See [../../docs/engineering/04-build.md](../../docs/engineering/04-build.md).
