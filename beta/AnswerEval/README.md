# AnswerEval (beta): do the tools make answers better, and at what cost?

`rseval` runs command-line assistants on questions with known answers. For example, it can run Claude Code with RedSquirrel's MCP, Claude Code without it, and `rs ask` offline. It scores each answer and counts its tokens, time and cost.

AnswerEval has no model code of its own: it only starts the commands you give it. Commands start without a shell, and the question is always a single argument, so it can never become a second command.

This folder builds on its own. Nothing in the main build refers to it.

## Run
```
rseval run    examples/cases.json examples/variants.json results.jsonl --repeat 3
rseval report results.jsonl report.md
```
- `--only <case>` and `--variant <name>` narrow a run. Each run is appended to the results file as one JSON line, so you can stop a long run and rebuild the report at any time.
- **Report:**
  - per variant: pass rate, mean score, input/output/cached tokens per run, cost, seconds per run, and runs that failed to start or timed out;
  - per question: passed runs and tokens for each variant;
  - the questions where the variants disagree (the ones worth reading);
  - each miss, with what was missing.

## Cases
```json
{ "id": "callers-x", "kind": "callers", "question": "Which functions call X?",
  "expect": { "names": ["X", ["A::B", "B"]], "paths": [["src/x.cpp", "x.cpp"]], "mustNotContain": ["I don't know"] } }
```
- An inner list holds alternatives: any one of them counts.
- **Names** must appear as whole names, so `Home` does not count inside `HomeAll`.
- **Paths** match with either slash and in any case, and may be the tail of a longer path. `Axis.cpp.` at the end of a sentence counts; `Axis.cpp.bak` does not.
- **Passed** means every expected item was found, no forbidden text appeared, the answer is not empty, and the command exited cleanly.
- **Keep APACE cases private:** store them outside the repository. `examples/cases.json` uses llama.cpp, which is public.

## Variants
Each variant gives:
- an argv list, where `{question}` is replaced by the question;
- a working folder and a timeout;
- dotted paths into the command's JSON output for the answer, input/output/cached tokens and cost (for example `usage.input_tokens` or `content.0.text`).

If a variant has no answer field, or its output is not JSON, the whole output is the answer.

`examples/variants.json` has Claude Code with and without RedSquirrel's MCP (via `--mcp-config` with `--strict-mcp-config`), and `rs ask`. Check the flags and JSON field names against your installed versions. Copilot CLI works the same way; if it prints no token counts, those columns stay at 0.

## Fits the roadmap
- **Roadmap step 2:** about 20 real questions, with and without the tools. This tool runs exactly that.
- **Local-model choice:** add one variant per model, for example a local `rs` flow once flows can run from `rs`, or llama-server through an OpenAI-compatible CLI.
- **Token cost:** the per-variant token columns are the meter. A per-node meter inside RSCore flows (the `onUsage` callbacks) is the next step, and needs the repository.

## Build
```
cmake -S beta/AnswerEval -B build/answereval && cmake --build build/answereval && ctest --test-dir build/answereval
```
By default, nlohmann/json and googletest come from the repository's `third_party/` folder (override with `ANSWEREVAL_JSON_DIR` / `ANSWEREVAL_GTEST_DIR`).

Verified on Linux (g++ 13): 9 of 9 tests pass, and the tests are clean under ASan/UBSan. The run tests use POSIX commands. The Windows process code (`CreateProcessW`, standard argument quoting) is written but not built yet.
