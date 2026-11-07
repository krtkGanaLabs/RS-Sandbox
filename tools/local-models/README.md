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
