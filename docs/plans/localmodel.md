# Local model plumbing (Phase 2)

Status: built as described under "As built". In Phase 1 the local model settings are greyed out with a reason. The in-process llama.cpp provider and `llama-server` as a test-only option come in Phase 2, after IT approval. The acceptance walk is `tests/ui/localmodel.rsui` (frozen).

## What exists, and stays

* `RSCore/Llm/RedSquirrelLocalModel.{h,cpp}`: `LocalModelServer` (Start blocks until it listens, Stop, State), `LocalModelProblem` (file there, hash right, AVX2),
  GPU and CPU profiles. Settings > Local model (Program, Model file, Graphics card / Processor, Context, Port, SHA-256, Status, Start/Stop, Add to models).
* `RedSquirrelChatCompletions.h` talks to any chat-completions endpoint; `RedSquirrelChatOnce` runs one question through a flow without a UI.
* The Agent loop node has a model slot, today `stub` (rule-based, never touches a model; `NeedsModel()` is false).
* The `llama` queue maker is only the llama.cpp source as an indexed repository. It has **no model and no server**, so the walk uses a fake server.

Not redesigned: the settings fields, the profiles, the checks before start, the Add to models row.

## New parts

1. **LocalModelManager** (RSCore, owns the one `LocalModelServer`).
   * Runs Start, health check and restart on the **Background lane**, never on the UI thread.
   * Health check: `GET /health` every 2 s while running; Status shows Starting, Ready (health ok), Failed, Stopped.
   * One model at a time: starting a second model first stops the first. A second Start while Starting is ignored.
   * Errors in plain words, shown under Status and in the Activity drawer: "No model file at <path>", "Port 8080 is busy (another program listens there)",
     "llama-server not found", "The model did not load: <last log line>".
   * **Crash:** if the process ends while Ready, restart **once** and say "The model stopped and was restarted." A second crash within 5 minutes stays Failed
     with "The model stopped again. Start it by hand." No endless loop.
2. **Model slot "Local model"** in the agent loop (beside `stub`). The slot reads `Local model` from Settings. A step that needs a model uses the local server when
   Ready. When it is off or Failed the step takes the rule-based path and the answer says "Answered by rules (the local model is off)". Never a hidden failure.
3. **Streaming** (server-sent chunks): the answer grows in the Ask view while the model writes. Stop (the same Stop button as a run) closes the connection;
   the part so far stays, marked "Stopped". Under the answer: "<n> tokens, <s> s, <t> tokens/s".
4. **Nothing leaves the machine.** The manager only talks to 127.0.0.1; the address is checked before every request and a non-loopback address is refused.
   The state key `model_network` is always `no`.
5. **AnswerEval** (RSCore/Eval, `tests/eval/answers.json`): a small offline set of questions, each with `expect` facts (strings or fact ids from
   `tests/golden/world_facts.json`) and `forbid` facts. Per answer: facts hit / expected, made-up facts (named symbols or files that are not in the index),
   seconds, tokens. The run is saved as `answereval/<date>.json` in the app data and compared with the previous file: "vs last run: +1 fact, -0.4 s".
   Runs with the local model if Ready, else with the rules path (each row says which). Started from Settings > Local model > "Run AnswerEval".

## Test hooks (fake server)

`do "model.fake_server"` starts a stand-in that listens on the configured port like llama-server (`/health`, streaming `/v1/chat/completions`). Canned,
deterministic answers by question; about 40 ms per token so a Stop can land mid-answer. `do "model.crash"` kills the server process. The real model is
checked by hand with Ministral 8B GGUF; the walk proves the plumbing.

## Order of work

1. Manager with health check, restart-once and errors (unit tests with the fake server).
2. Streaming in the chat service and Ask view, Stop, token/time line.
3. Model slot and fallback in the agent loop.
4. AnswerEval and its Settings row.
5. Real-model run by hand; record time and facts in docs/.

## As built

* `LocalModelManager` (RSCore/Llm): start, restart and stop are Background-lane jobs (TaskKind::Model). A watcher thread (not a pool job, so it never holds a
  Background worker) looks at the process every 0.25 s and asks `GET /health` every 2 s while Ready; a start or restart is a job. Every request goes through
  `LoopbackOnlyTransport`, which refuses an address that is not 127.0.0.1 or localhost before it reaches the network.
* The fake server is `FakeLlamaServer` (RSCore/Llm/RedSquirrelFakeLlama.*): an in-process `LocalModelBackend` plus `HttpTransport`, no socket.
* The agent loop's slot list gains `local`; with the model off the stub answers and the journal's first line says "Answered by rules (the local model is off)".
* Ask: `model_slot` in the app settings (Settings > Local model, "Answer questions in Ask with the local model") sends the question to `AskWithSlot`.
* AnswerEval: `RSCore/Eval`, runs saved as `answereval/<date>_<time>.json`. `expect` entries are strings (fact ids from world_facts.json are not read yet).
