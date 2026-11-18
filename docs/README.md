# RedSquirrel documentation

Plain Markdown; it reads on any Git host and in the app's Wiki. Start with [Status](STATUS.md).

## Current
- [Status](STATUS.md): versions, places, tests, open items.
- [Phases](phase1/README.md): Phase 1 offline (now), Phase 2 local models, Phase 3 production models.
- [Decisions](decisions/README.md): 30 decisions with context and evidence.
- [Changes by release](changes/README.md) (every commit with its why) and [release summaries](changes/releases.md). Data: `changes/commits.json`.
- Site: `site/index.html`, one self-contained page with all of this, built by `tools/docs_site.py` (rebuild it after docs change).

## Engineering
- [Architecture](engineering/architecture.md)
- [Places and features](engineering/places-and-features.md)
- [Conventions and style](engineering/conventions-and-style.md)
- [Build, test, release](engineering/build-test-release.md)
- [Threading](engineering/08-threading.md), [Commands, CLI and MCP](engineering/09-commands-cli-mcp.md), [APACE hook](engineering/10-apace-hook.md)
- [Windows test suite](testing/windows-suite.md)
- History: [old index](engineering/history/00-INDEX.md), [Azure DevOps link](engineering/history/11-azure-devops.md)

## Guides
- [Beta quick start](beta/QuickStart.md)
- [Offline mode](guide/RedSquirrel_OfflineMode.md)
- [Using RedSquirrel with Claude, Copilot and Microsoft 365](guides/RedSquirrel_TeamGuide.md)
- [Windows hand test](guides/RedSquirrel_WindowsTest.md) (history)
- [Guidelines as checks](rules/Guidelines.md)
- [Branch replay workflow](workflows/ReplayBranch.md)

## Plans
- [Agent engine and other plans](plans/): packet and executors, branch and worktree, jobs, tools, PR review, triage, bisect, Nightly, merge flow, auto mode, MCP, local model, Bench, code search, Guide me, RS Guard, APACE link.

## Design, progress, study
- [Design decisions (earlier)](design/RedSquirrel_DesignDecisions.md), [UI spec](design/RedSquirrel_UiSpec.md), [Focus](design/RedSquirrel_Focus.md), [Source of truth](design/RedSquirrel_SourceOfTruth.md) (history)
- [Tracker](progress/RedSquirrel_Tracker.md) (history, to 2026-11-09), [UI checklist](progress/RedSquirrel_UIChecklist.md), [Hook audit](progress/RedSquirrel_HookAudit.md)
- [APACE merge notes](apace/RedSquirrel_APACE_Merge.md), [Test Editor design](apace/RedSquirrel_TestEditor.md)
- [Atlas model study](study/RedSquirrel_AtlasModelStudy.md)
- Schemas: `schema/` (JSON schemas for every user-data file)
