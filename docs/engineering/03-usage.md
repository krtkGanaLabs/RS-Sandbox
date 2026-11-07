# Usage

1. Put an approved GGUF on disk.
2. Set `CAIRN_LLM__MODEL_PATH` and optionally
   `CAIRN_LLM__ALLOWED_MODELS` to a JSON list of filenames or SHA-256 hashes.
3. Run `cairn doctor`.
4. Run `cairn index <repository>`.
5. Start `RedSquirrelApp.exe`, or use `cairn ask`.

There is no `cairn serve` step and no Ollama installation.

| Command | Purpose |
|---|---|
| `cairn doctor` | Report model load state, path, hash, context, GPU layers, SQLite, graph, and parser |
| `cairn index PATH` | Open and index a repository |
| `cairn ask QUESTION` | Ask through `CairnCore` |
| `cairn retrieve QUERY` | Inspect exact retrieved context and token count |
| `cairn propose FILE INSTRUCTION` | Generate and review a guarded proposal |
| `cairn resume DECISION` | Resume a suspended approval |
| `cairn calls SYMBOL` / `cairn refs SYMBOL` | Deterministic graph/reference queries |
| `cairn profile` | Inspect stored repository evidence |
| `cairn purge` | Remove retained local data |

The GUI's **MODEL** lamp reports `loaded` or `not loaded`, the configured model
path, `n_ctx`, and GPU layers. A missing or unapproved GGUF is a startup error,
not a delayed generation failure.
