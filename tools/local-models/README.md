# Local models: build and measure

For trying a local model before RedSquirrel uses one. Nothing here is needed to build RedSquirrel.

Quickest: `.\Get-LlamaServer.ps1` (or `-Cpu`) downloads llama.cpp's own prebuilt server for the installed NVIDIA driver;
no CUDA Toolkit needed. Then go to step 3. To build from source instead:

1. Clone llama.cpp once (MIT): `git clone https://github.com/ggml-org/llama.cpp D:\src\llama.cpp`
2. Build: `.\Build-LlamaServer.ps1 -Source D:\src\llama.cpp` (NVIDIA, CUDA 12.8+ for RTX 50 series) or add `-Cpu` for laptops.
   The result goes to `%LOCALAPPDATA%\RedSquirrel\llama\cuda` (or `cpu`) and includes the CUDA runtime DLLs,
   so the folder can be copied to a machine without the CUDA Toolkit.
3. Put a model file (GGUF) in a folder of your choice, e.g. Phi-4-mini-instruct Q4_K_M (MIT).
4. Measure: `.\Measure-LocalModel.ps1 -Model <file.gguf>` (add `-Cpu -Threads <performance cores>` on a laptop).
   It appends a table to `local-model-results.md`: first-token time and tokens/s for a title, a commit
   message and a 1500-token summary, plus the model's SHA-256.
5. To use it in RedSquirrel: Settings → Local model: point it at `llama-server.exe` and the model file, pick graphics card or
   processor, Start, then *Add to models* and save. RedSquirrel checks the files (and the SHA-256 when given) first, and on a
   processor without AVX2 it refuses instead of crashing. It stops the server when RedSquirrel closes.

If scripts may not run: `powershell -ExecutionPolicy Bypass -File .\Build-LlamaServer.ps1 ...` runs one script once
without changing the machine's policy.

## What the first measurements say

A 1.5B model on an RTX 5060 Ti answers short tasks in 0.2 s and reads about 11,000 prompt tokens per second, so a GPU
machine can use a local model for anything, long contexts included. On a 6-core desktop CPU the same model needs
0.8–1.5 s for a title or a commit message but over 6 s before the first word of a 1,000-token summary: on machines
without a GPU, give the local model short prompts only. Loading takes about 10 s, so keep the server running while
RedSquirrel is open. The full tables are in `local-model-results.md`.
