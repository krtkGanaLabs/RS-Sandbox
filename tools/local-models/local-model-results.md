## qwen2.5-1.5b-instruct-q5_k_m.gguf on KARTHIKSWORKSTA (2026-11-07 23:41)

- CPU: AMD Ryzen 5 5500                               
- GPU: NVIDIA GeForce RTX 5060 Ti, 16311 MiB, 621.14
- Mode: CUDA, all layers on the GPU, context 8192
- Load time: 9.9 s
- SHA-256: `b46661073c18e5b56a41fa320975f866a00def1ff08feef4718e013258896f8c`

| Request | Prompt tokens | First token (ms) | Prompt tokens/s | Answer tokens | Answer tokens/s | Wall (s) |
|---|---|---|---|---|---|---|
| Title (short) | 15 | 47 | 322 | 16 | 160.2 | 0.15 |
| Commit message | 27 | 20 | 1382 | 32 | 184.7 | 0.19 |
| Summary (1500-token seed) | 962 | 88 | 10914 | 96 | 219.1 | 0.53 |

## qwen2.5-1.5b-instruct-q5_k_m.gguf on KARTHIKSWORKSTA (2026-11-07 23:43)

- CPU: AMD Ryzen 5 5500                               
- GPU: CPU only
- Mode: CPU, threads auto, context 8192
- Load time: 1.8 s
- SHA-256: `b46661073c18e5b56a41fa320975f866a00def1ff08feef4718e013258896f8c`

| Request | Prompt tokens | First token (ms) | Prompt tokens/s | Answer tokens | Answer tokens/s | Wall (s) |
|---|---|---|---|---|---|---|
| Title (short) | 15 | 172 | 87 | 16 | 26.4 | 0.75 |
| Commit message | 27 | 259 | 104 | 32 | 27.5 | 1.39 |
| Summary (1500-token seed) | 962 | 6287 | 153 | 96 | 22.7 | 10.48 |

