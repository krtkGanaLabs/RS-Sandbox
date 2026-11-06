# Real-repository pilot — Dear ImGui

Measured on 2026-08-27 against the bundled Dear ImGui checkout under
`ui/imgui/third_party/imgui`. This is real, macro-heavy, cross-platform C++;
unlike the generated scale corpus, it has no call-graph ground truth.

## Result after fixes

| Metric | Result |
|---|---:|
| C/C++ files indexed | 96 |
| Symbols | 5,602 |
| Pipeline time | 5.3 s |
| CALLS edges | 20,167 |
| Eligible call sites | 20,681 |
| Resolved sites | 15,185 (73.4%) |
| Unresolved sites | 5,496 (26.6%) |
| Ambiguous sites | 3,900 (18.9%) |
| Parse status | 28 ok / 68 partial |

Resolution is not correctness: without ground truth, a real repository can
show coverage and uncertainty but cannot prove that every edge is right. The
synthetic scale corpus remains the precision/recall gate.

The unresolved population is dominated by macros and external APIs:
`IM_ASSERT` (1,099), `IM_COUNTOF` (223), `IMGUI_DEMO_MARKER` (188), COM
`Release` (141), and C library calls such as `memset`, `memcpy`, `fprintf`, and
`printf`. The largest ambiguous groups are overloaded constructors/functions
and container methods: `ImVec2` (707), `ImGui::CheckboxFlags` (267), `ImMax`
(220), `ImVec4` (208), `resize` (159), and `push_back` (132).

## Defects the pilot exposed

1. Default `**/*.cpp` and `**/*.h` globs did not match files at the repository
   root because Python `fnmatch` treated the slash literally. Eleven core ImGui
   files were silently absent. Recursive include and exclude globs now treat
   `**/` as zero-or-more directories, with root-level regression tests.
2. FTS used a broad OR query and ranked generic `begin()` helpers above
   `ImGui::Begin`. Retrieval now gathers a bounded candidate pool and reranks it
   by exact name and qualified-name structure. `ImGui::Begin` is now the first
   result and its 983-line body is safely marked as truncated at 200 lines.
3. The resolver-rule test hard-coded an incomplete rule list. It now validates
   against the production confidence registry, covering `receiver_type` and
   `namespace_scope` as well.

## Next evidence-driven work

- Exercise the proposal approval suspend/resume path before enabling writes on
  a user repository.
- Separate expected preprocessor parse errors from diagnostics that materially
  reduce symbol extraction; 68 partial files is too coarse a signal.
- Use signatures/argument counts to reduce honest overload ambiguity without
  guessing among unrelated candidates.
