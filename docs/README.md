# RedSquirrel documentation

Plain Markdown; it reads on any Git host and in the app's Wiki. Start with [Status](STATUS.md).

## Current
- [Status](STATUS.md): versions, places, tests, open items.
- [Phase 1](phase1/README.md): done, parked, Phase 2.
- [Decisions](decisions/README.md): 19 decisions with context and evidence.
- [Changes by release](changes/README.md) (every commit with its why) and [release summaries](changes/releases.md). Data: `changes/commits.json`.
- Site: `site/index.html`, one self-contained page with all of this, built by `tools/docs_site.py`.

## Engineering
- [Architecture](engineering/architecture.md)
- [Places and features](engineering/places-and-features.md)
- [Conventions and style](engineering/conventions-and-style.md)
- [Build, test, release](engineering/build-test-release.md)
- History: [old index](engineering/history/00-INDEX.md), [Azure DevOps link](engineering/history/11-azure-devops.md)

## Guides
- [Beta quick start](beta/QuickStart.md)
- [Offline mode](guide/RedSquirrel_OfflineMode.md)
- [Windows hand test](guides/RedSquirrel_WindowsTest.md)
- [Guidelines as checks](rules/Guidelines.md)
- [Branch replay workflow](workflows/ReplayBranch.md)

## Design, progress, study
- [Design decisions (earlier)](design/RedSquirrel_DesignDecisions.md)
- [Tracker](progress/RedSquirrel_Tracker.md), [UI checklist](progress/RedSquirrel_UIChecklist.md), [Hook audit](progress/RedSquirrel_HookAudit.md)
- [APACE merge notes](apace/RedSquirrel_APACE_Merge.md), [Test Editor design](apace/RedSquirrel_TestEditor.md)
- [Atlas model study](study/RedSquirrel_AtlasModelStudy.md)
- Schemas: `schema/` (JSON schemas for every user-data file)
