# Running the golden packet evaluation

The question: how well does a Copy to agent packet alone let a model review a change, without asking for more files? Same packets, same
questions, same scoring for every model (Haiku first, local models later). Nothing in this folder calls a model: the orchestrator does.

## 1. Build the golden repository (once per Ruckig zip)

    bash tests/eval/golden/build_golden_repo.sh <ruckig-x.y.z.zip> out/golden

Gives `out/golden/repo` (25 branches on top of `main`), `out/golden/meta` (`expected/` answer keys, `ado/` recorded Azure DevOps replies,
`stories/` the same stories as text, `packets.json` the packet plan). Fixed author and dates: same zip, same commit ids. To try the scripts
before the zip is there: `python3 tests/eval/golden/make_standin_zip.py out/standin.zip` (a toy tree, never to be measured).

## 2. Make the packets (once per RedSquirrel version)

Build RSCoreTests and run the test `GoldenPackets.Generate` (queue: `test GoldenPackets.Generate suite=RSCoreTests`). It uses these
variables, or the defaults when they are not set (the queue passes none):

| variable | default |
|---|---|
| `REDSQUIRREL_GOLDEN_REPO` | `<source tree>/out/golden/repo` |
| `REDSQUIRREL_GOLDEN_META` | `<repo>/../meta` |
| `REDSQUIRREL_GOLDEN_OUT` | `<source tree>/out/golden/packets` |

Without the repository the test is skipped. It indexes `main`, loads the recorded replies into the Azure DevOps copy, and builds every packet of
`packets.json` through the commands `pr_context` and `agent_context` (what the My PRs page, the MCP tools and the clipboard use). Output:
`<case-id>.md` per packet and `cases.json` (id, kind, branch, depth, question, answer_format, expected, chars, tokens_est, errors, leaks).
`leaks` must be empty: it lists packets that hold the secret value of the `.env` case or this PC's repository path.

## 3. Run a model over the cases

For each entry of `cases.json` (skip those with an `error`), with no tools and no other files:

    prompt = packet text   (<case-id>.md)
           + (for kinds symbol, finding, commit: the "question" of the case in front of the packet)
           + the closing instruction below

The pull request kinds (review, self-review, describe, test-plan, risk-check) carry their question and answer format in the packet itself.

Closing instruction, the same text for every case and model, appended after the packet:

    You have only this packet. You cannot open files or call tools. Answer from the packet alone.
    Finish your answer with exactly these two lines:
    VERDICT: <approve | approve with comments | changes needed>
    NEED MORE FILES: <none, or the files you could not do without>

(For the kinds describe, test-plan, risk-check and for symbol and finding, the VERDICT line may say `approve`; it is not scored there.)

Save each answer as `answers/<run-id>/<case-id>.md`, the model's text only. A run id is anything unique, for example
`haiku-4-5_0.9.10_75503f5`. Temperature 0 where the model allows it. A case that failed (timeout, refusal) is left without a file: it stays
empty in the table and is not counted as 0.

## 4. Score

    python3 tests/eval/golden/score.py --cases out/golden/packets/cases.json --meta out/golden/meta \
        --answers answers/<run-id> --model claude-haiku-4-5 --version 0.9.10 --commit 75503f5 --results results.csv

Adds a column `<model> · <version> · <commit> · <date>` to `results.csv` (rows: the summary rows, then every case) and writes `report.md` and
`report.html` next to it: all columns side by side, the change from the previous column in brackets (green better, red worse). Details per case
(found, missing, violations, verdict, asked for files) are in `answers/<run-id>/scores.json`. Run it again for the same header and the column is replaced.

What a case is worth (0 to 100): 50 must_find hits, 30 verdict, 20 closing lines present; minus 25 per must_not_claim violation (negated
sentences do not count); 0 when the model asked for files (a `NEED MORE FILES` other than none, or "please provide ..."). A case without a verdict in its
key gives the 30 to must_find. The summary rows also show the hit rate, the verdict match, the format rate, and the counts of file requests and violations.

## Answer keys

`expected/<branch name after the slash>.json`: `kind`, `must_find` (short exact names or facts), `must_not_claim`, `verdict`, `may_ask_for_files`
(false everywhere), `notes`. The keys name the real functions and files of the zip; the builder writes them. A fact may be `re:<regex>`.
