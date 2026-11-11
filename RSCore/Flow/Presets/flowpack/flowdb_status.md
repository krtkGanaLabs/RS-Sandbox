# Flow pack status

The flow pack's flows and tests mapped onto RedSquirrel's nodes and commands. ready: lints clean and passes an offline dry run now; future: waits for the pieces named (kept in the library as placeholders, skipped by lint and dry run); reject: breaks a rule.

| Status | Flows |
|---|---|
| ready | 7 |
| future | 58 |
| reject | 0 |

## What unblocks the most

| Missing piece | Flows waiting | Flows it alone unblocks |
|---|---|---|
| make_context | 24 | 10 |
| Test/Teardown | 22 | 1 |
| Test/Setup | 9 | 0 |
| metrics | 9 | 0 |
| findings | 6 | 3 |
| ado_workitem | 5 | 0 |
| build | 5 | 0 |
| survey_baseline | 5 | 1 |
| Test/WaitEvent | 4 | 0 |
| filter_findings | 4 | 0 |
| ado_post_status | 3 | 0 |
| git_log | 3 | 0 |
| hotspots | 3 | 0 |
| build_warnings | 2 | 0 |
| eval_compare | 2 | 0 |
| eval_set | 2 | 0 |
| gear_record | 2 | 0 |
| Test/SequenceAssert | 1 | 0 |
| ado_create_bug | 1 | 0 |
| ado_create_testcase | 1 | 0 |
| ado_post_label | 1 | 0 |
| ado_publish_run | 1 | 0 |
| ado_thread_status | 1 | 0 |
| findings_hidden | 1 | 0 |
| git_bisect | 1 | 0 |
| git_blame | 1 | 0 |
| git_churn | 1 | 0 |
| git_diff_staged | 1 | 1 |
| git_tags | 1 | 0 |
| image_diff | 1 | 0 |
| rules_write | 1 | 0 |
| symbolicate | 1 | 0 |
| trace_map | 1 | 0 |
| ui_coverage | 1 | 0 |
| write_file | 1 | 0 |
| xml_mutate | 1 | 0 |
| xml_validate | 1 | 0 |

## Flows

| Id | Name | Section | Status | Missing / reason |
|---|---|---|---|---|
| A01 | Full repo index | Flow pack: Code | ready | - |
| A02 | Incremental index on commit | Flow pack: Code | ready | - |
| A03 | PR impact / blast radius | Flow pack: PR | future | make_context |
| A04 | Hotspot ranking (churn x complexity) | Flow pack: Code | future | git_churn, metrics, hotspots |
| A05 | Efficiency rule scan | Flow pack: Code | future | findings, survey_baseline |
| A06 | Include bloat analysis | Flow pack: Code | future | metrics, hotspots |
| A07 | Dead code triage | Flow pack: Code | future | filter_findings, make_context, survey_baseline |
| A08 | Duplicate code detection | Flow pack: Code | future | metrics, findings |
| A09 | Complexity trend across tags | Flow pack: Code | future | git_tags, metrics |
| A10 | Ownership / knowledge map | Flow pack: Code | future | git_blame, metrics |
| A11 | Public API break detection | Flow pack: PR | ready | - |
| A12 | Explain symbol | Flow pack: Code | future | make_context |
| A13 | Where is it used | Flow pack: Code | ready | - |
| A14 | Work item to code map | Flow pack: Code | future | ado_workitem, git_log |
| A15 | Profiler trace overlay | Flow pack: Code | future | gear_record, trace_map, hotspots |
| A16 | Module dependency + cycles | Flow pack: Code | future | survey_baseline |
| A17 | PR risk score + label | Flow pack: PR | future | metrics, ado_post_label |
| A18 | Release notes draft | Flow pack: Code | future | git_log, ado_workitem, make_context |
| A19 | Rule false-positive tuning | Flow pack: Code | future | findings_hidden, make_context, rules_write |
| A20 | Cross-repo symbol search | Flow pack: Code | ready | - |
| A21 | ImGui widget inventory | Flow pack: Code | ready | - |
| A22 | Onboarding code tour | Flow pack: Code | future | make_context |
| R01 | General PR review | Flow pack: PR | future | findings |
| R02 | Performance review | Flow pack: PR | future | make_context |
| R03 | Concurrency review | Flow pack: PR | future | filter_findings, make_context |
| R04 | Naming / team style | Flow pack: PR | future | make_context |
| R05 | Commit message lint | Flow pack: PR | future | git_log, ado_post_status |
| R06 | PR description generator | Flow pack: PR | future | ado_workitem, make_context |
| R07 | Draft replies to review comments | Flow pack: PR | future | make_context |
| R08 | Verify comment was fixed | Flow pack: PR | future | make_context, ado_thread_status |
| R09 | Untested change detection | Flow pack: PR | future | filter_findings, make_context |
| R10 | Acceptance criteria check | Flow pack: PR | future | ado_workitem, make_context |
| R11 | Unsafe API usage | Flow pack: PR | future | findings |
| R12 | Memory / ownership review | Flow pack: PR | future | findings, make_context |
| R13 | Error handling review | Flow pack: PR | future | make_context |
| R14 | Cherry-pick / port review | Flow pack: PR | future | make_context |
| R15 | Multi-reviewer panel + judge | Flow pack: PR | future | findings |
| R16 | Self-review before push | Flow pack: PR | future | git_diff_staged |
| R17 | Reviewer brief | Flow pack: PR | ready | - |
| R18 | Refactor safety check | Flow pack: PR | future | make_context |
| R19 | Header / ABI review | Flow pack: PR | future | make_context |
| R20 | Config XML change review | Flow pack: PR | future | filter_findings, xml_validate |
| R21 | Review quality eval (harness) | Flow pack: Integration | future | eval_set, eval_compare |
| T01 | Build matrix + warnings | Flow pack: Tests | future | Test/Teardown, build, build_warnings |
| T02 | PR warning diff | Flow pack: Tests | future | Test/Teardown, build, build_warnings |
| T03 | Offline test discovery | Flow pack: Tests | future | Test/Teardown |
| T04 | Impacted test selection | Flow pack: Integration | future | Test/Teardown, build, ado_post_status |
| T05 | Flaky test detection | Flow pack: Integration | future | Test/Teardown, build, metrics, survey_baseline |
| T06 | ImGui smoke test | Flow pack: Integration | future | Test/Teardown, Test/Setup, Test/WaitEvent |
| T07 | Recorded action replay | Flow pack: Integration | future | Test/Teardown, Test/Setup |
| T08 | Recording to test case | Flow pack: Integration | future | Test/Teardown, Test/Setup, gear_record, make_context, write_file |
| T09 | Process flow integration | Flow pack: Integration | future | Test/Teardown, Test/Setup, Test/WaitEvent, Test/SequenceAssert |
| T10 | Axis home + move in sim | Flow pack: Integration | future | Test/Teardown, Test/Setup, Test/WaitEvent |
| T11 | Sim/real switch regression | Flow pack: Integration | future | Test/Teardown, Test/Setup, ado_post_status |
| T12 | UI coverage map | Flow pack: Tests | future | Test/Teardown, ui_coverage, metrics |
| T13 | Exploratory UI agent | Flow pack: Integration | future | Test/Teardown, Test/Setup, make_context, survey_baseline |
| T14 | Failure triage to bug | Flow pack: Integration | future | Test/Teardown, make_context, ado_create_bug |
| T15 | Test plan from work item | Flow pack: Tests | future | Test/Teardown, ado_workitem, make_context, ado_create_testcase |
| T16 | Golden screenshot diff | Flow pack: Integration | future | Test/Teardown, Test/Setup, image_diff |
| T17 | Timing regression vs baseline | Flow pack: Integration | future | Test/Teardown, Test/Setup, Test/WaitEvent, metrics |
| T18 | Nightly integration suite | Flow pack: Integration | future | Test/Teardown, ado_publish_run |
| T19 | Crash reproduction | Flow pack: Integration | future | Test/Teardown, symbolicate, make_context |
| T20 | Recipe XML fuzzing | Flow pack: Integration | future | Test/Teardown, xml_mutate |
| T21 | Analyzer rule golden tests | Flow pack: Tests | future | Test/Teardown, eval_set, eval_compare |
| T22 | Regression bisect | Flow pack: Integration | future | Test/Teardown, git_bisect, build |
