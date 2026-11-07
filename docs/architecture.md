# Cairn architecture

## System context

```mermaid
flowchart LR
    User --> GUI["C++ / Dear ImGui host"]
    GUI --> Bridge["CairnBridge worker"]
    Bridge --> Core["embedded Python CairnCore"]
    CLI["cairn CLI"] --> Core
    Core --> SQLite[(SQLite + WAL)]
    Core --> Llama["llama.cpp context"]
    Llama --> GGUF["approved local GGUF"]
```

The GUI, Python core, SQLite client, and llama.cpp backend run in one process.
There is no listening socket and no `cairn serve` process. The CLI remains a
separate process and imports `CairnCore`, so SQLite WAL mode and the busy timeout
remain required.

## Layers and boundaries

Dependencies point left-to-right only:

`domain -> config/errors -> storage/graph/llm -> ingest/retrieval/changes/observability -> agent -> services -> cli`

`CairnCore` in `services/core.py` is the only application facade. The
`bindings/` package sits outside the stack and may import only `services/`.
`CairnBridge` never receives a `Container`, DAO, graph client, or agent object.

## Embedded bridge

`main.cpp` creates `py::scoped_interpreter`. The UI thread releases the GIL and
never calls Python. `CairnBridge` preserves the previous job queue, worker
thread, event queue, `PollEvents()`, and `EventType` contract. Its worker
acquires the GIL for each `CairnCore` call.

Values cross the boundary as JSON strings. Streaming is callback-based:
`CairnCore.ask_stream(..., on_event)` invokes the callback with the existing
`start`, `stage`, `token`, `ping`, `done`, and `error` dictionaries. The bridge
pushes corresponding events directly; there is no NDJSON framing, reconnect,
line buffer, or blocking fallback.

## Model runtime

`LlamaBackend` implements `LlmBackend` with `llama-cpp-python`. One
`_ContextOwner` thread owns the llama context and serializes generation,
streaming, tokenization, and model loading through a request queue. Agent roles
share this backend rather than loading three contexts.

The configured GGUF filename or SHA-256 must match `llm.allowed_models` before
the file is loaded. llama.cpp tokenization supplies exact context counts.
Generation accepts a `CancelToken`, and traces record model path, SHA-256,
`n_ctx`, seed, and sampler settings.

## Configuration

| Key | Default | Meaning |
|---|---:|---|
| `llm.model_path` | `models/qwen2.5-coder-7b-instruct.gguf` | Local GGUF path |
| `llm.allowed_models` | empty | Approved GGUF filenames or SHA-256 hashes |
| `llm.n_ctx` | `8192` | Loaded context size |
| `llm.n_threads` | `0` | Auto-select CPU threads |
| `llm.n_batch` | `512` | Prompt batch size |
| `llm.n_gpu_layers` | `0` | Layers offloaded to GPU |
| `llm.seed` | `0` | Reproducibility seed |
| `llm.temperature` | `0.1` | Sampling temperature |
| `llm.top_p` | `0.95` | Nucleus sampler |
| `llm.top_k` | `40` | Top-k sampler |
| `llm.min_p` | `0.05` | Min-p sampler |
| `llm.repeat_penalty` | `1.1` | Repetition penalty |

Environment variables use `CAIRN_` and `__`, for example
`CAIRN_LLM__MODEL_PATH=D:\models\approved.gguf`.

## Security invariants

| Property | Enforcement |
|---|---|
| 1. Nothing leaves the machine | `verify_offline.py` rejects imports of `socket`, `httpx`, `requests`, `urllib.request`, `fastapi`, and `uvicorn` under `cairn.*`. |
| 2. Cairn is not a network service | FastAPI, Uvicorn, HTTP routes, and the C++ HTTP client are absent. |
| 3. No service authentication is needed | There is no remote or loopback transport to authenticate. OS file/process permissions are the boundary. |
| 12. Only approved models run | GGUF filename/SHA-256 allowlisting is checked before llama.cpp loads the model. |

The structural check is intentionally stronger than validating a URL: the
package does not possess the network capability.

## Packaging and tradeoffs

The Windows app folder contains `RedSquirrelApp.exe`, the embeddable Python runtime,
`site-packages` (including the prebuilt llama binding and DLLs), configuration,
and the GGUF. `scripts/package_windows.ps1` creates this folder without network
access from a local wheelhouse.

Removing HTTP deliberately removes second-client attachment and an inspectable
wire protocol. A Python failure can now terminate the GUI. `CairnCore` remains
directly importable, so a separately packaged optional adapter can be built in
the future without restoring transport logic to the core.
