# Cairn

Offline AI-assisted analysis of proprietary C++ codebases. The Windows GUI
embeds Python, SQLite, and llama.cpp in one process. It opens no listening
socket, starts no backend daemon, and requires no Ollama installation.

## Start

1. Install the approved prebuilt `llama-cpp-python` wheel.
2. Set `CAIRN_LLM__MODEL_PATH` to a local GGUF.
3. Run `cairn doctor`.
4. Run `cairn index <repository>`.
5. Launch `RedSquirrelApp.exe` or use `cairn ask`.

For the portable Windows deliverable, use
[`scripts/package_windows.ps1`](scripts/package_windows.ps1) with an embeddable
Python ZIP, offline wheelhouse, built GUI, and approved GGUF.

## Architecture and verification

- [Architecture](docs/architecture.md)
- [Usage](docs/engineering/03-usage.md)
- [Build and packaging](docs/engineering/04-build.md)
- [Data retention](docs/DATA-RETENTION.md)

```powershell
python scripts\verify_offline.py
python -m pytest
```
