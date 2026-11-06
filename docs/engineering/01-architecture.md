# Engineering architecture

The canonical process, layering, model, streaming, configuration, and security
architecture is maintained in [../architecture.md](../architecture.md).

The load-bearing implementation points are:

- `src/cairn/services/core.py`: sole application facade.
- `src/cairn/bindings/__init__.py`: embedded-host import boundary.
- `ui/imgui/CairnBridge.*`: GIL-owning worker and UI event bridge.
- `src/cairn/llm/base.py`: backend protocol.
- `src/cairn/llm/llama_backend.py`: serialized in-process context.
- `scripts/verify_offline.py`: zero-dependency structural gate.
- `scripts/package_windows.ps1`: offline one-folder packaging.
