# RedSquirrel documentation

Every page here is plain Markdown: it reads on any Git host and opens in RedSquirrel's Atlas (Import → From this file).

## design: why it is built this way
- [Design decisions](design/RedSquirrel_DesignDecisions.md): the choices that shaped RedSquirrel and the reasons behind them. Start here.
- [Source of truth](design/RedSquirrel_SourceOfTruth.md): decisions, layout, status, roadmap and open decisions.
- [UI spec](design/RedSquirrel_UiSpec.md): what the ImGui front end shows and how.

## engineering: how it works inside
- [Engineering index](engineering/00-INDEX.md): threading, commands, the command line and MCP, the APACE hook.

## guides: how to use and check it
- [Team guide](guides/RedSquirrel_TeamGuide.md): for colleagues trying it.
- [Windows test](guides/RedSquirrel_WindowsTest.md): the hand test on Windows, command by command.

## progress: where it stands
- [Tracker](progress/RedSquirrel_Tracker.md): every commit since the start, by day and area, with what is tested.
- [UI checklist](progress/RedSquirrel_UIChecklist.md): every panel and what has been checked where.
- [Hook audit](progress/RedSquirrel_HookAudit.md): every UI hook, app request and core event, checked.

## plans: what comes next
- [APACE link](plans/RedSquirrel_ApaceLink.md): how RedSquirrel joins APACE and what APACE needs.
- [RS Guard](plans/RedSquirrel_RSGuardPlan.md): checking remote commands inside APACE before they run.

Tool results live with their tools: `tools/meaning_eval` (offline meaning search tests), `tools/local-models`, `tools/retrieval-eval`.

## Studies

- [study/RedSquirrel_AtlasModelStudy.md](study/RedSquirrel_AtlasModelStudy.md): the Atlas written by Haiku, Sonnet and Opus for three repositories, as text and as rs-html, with times, tokens and screenshots.
