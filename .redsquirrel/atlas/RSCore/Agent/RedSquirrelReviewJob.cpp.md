---
source: RSCore/Agent/RedSquirrelReviewJob.cpp
sha256: 659bc1ab384473d85a45966346dac9faebfafef619e75abc94f5a57e3df7b65f
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelReviewJob.cpp
**In one line:** Runs a review of a branch in fixed steps and produces a list of findings, without writing to the repository.

## How it works
- `MakeReviewJob` builds a `ReviewJobHandle` around a `ReviewJobEngine`. Nothing runs until the first step.
- `ReviewJobEngine::Prepare` checks the branch name and finds the tip and the merge base.
- `ReviewJobEngine::RunStep` runs one of seven fixed steps, from `RunStepInner`: changed functions, callers, PR checks, analysers, heuristics, targeted tests and an optional model explanation.
- Files are read from git objects, not from a checkout. `ReviewJobEngine::Backend` supplies the file reads.
- `ReviewJobEngine::Collect` sorts the findings. A local model, if used, writes only a reason and a priority through `ReviewExplainPrompt` and `ReviewParseExplanation`. It never adds a finding.
- `StepTimes` reports how long each step took and how many git calls it made.

## Who uses it
- `RSCore/Eval/RedSquirrelReviewEval.cpp` -> `MakeReviewJob` for each evaluation case.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelJobs.cpp` -> `MakeReviewJob` when the person starts a review.
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelReviewEval.cpp` -> `ReviewExplainPrompt` and `ReviewParseExplanation` for the model answer.

## Watch out for
- The job runs only read tools. Its sandbox is a Review sandbox, so change tools are refused.
- A branch name that starts with "-" or contains spaces is refused in `Prepare`. Keep that check when changing input handling.
- Everything blocks, so the job belongs on the Background lane of the task hub.
- `saveOnlyAtEnd` in `ReviewJobConfig` exists because repeated flushed writes are slow on Windows. Changing when files are written affects speed.
