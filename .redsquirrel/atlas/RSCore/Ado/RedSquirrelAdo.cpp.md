---
source: RSCore/Ado/RedSquirrelAdo.cpp
sha256: bcbab1005a03643673ddae98af7fb38d9b6dc7656d04b3b7f38663b7a65656c8
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelAdo.cpp
**In one line:** Read-only Azure DevOps data for the Merge and Board views: it builds the web addresses, parses the replies and merges them into one snapshot.

## How it works
- `TargetFromRemote` reads the organisation, project and repository from a git remote URL.
- The `...Url` functions, such as `ActivePullRequestsUrl` and `BoardUrl`, build the GET addresses. Each `Parse...` function turns a JSON reply into structs.
- The network is one function, `AdoFetch`, handed in by the caller. `Get` checks each address with `IsAllowedUrl` before it is fetched.
- `SyncPass` runs one full pass: the signed-in name, active and completed pull requests, the board and backlog, then the linked threads and work items. `SyncOnce` runs the same pass with no earlier snapshot.
- `LoadMergeView` builds the view for one pull request. `MergeViewToMarkdown` and `BoardToMarkdown` render it as text.
- `HtmlToMarkdown` converts work item HTML to Markdown.

## Who uses it
- `RSCore/Ado/RedSquirrelAdoSync.cpp` -> `SyncPass` on each sync.
- `RSCore/Ado/RedSquirrelAdoWebView2.cpp` -> `IsAllowedUrl` before it fetches.
- `RSCore/Ado/RedSquirrelAdoDemo.cpp` -> `SyncOnce` and the URL builders for the demo data.
- `RSCore/Review/RedSquirrelPrCheck.cpp` -> `PrDataFromMergeView` reads a `MergeView`.
- `ui/imgui/RedSquirrel/Core/RedSquirrelCoreSession.cpp` -> `TargetFromRemote` for the repository in view.

## Watch out for
- Only GET requests are made, and only to `https://dev.azure.com/<organisation>/`. Keep `IsAllowedUrl` before every fetch.
- `SyncPass` checks a `stopped` hook between steps, so a cancelled sync stops early.
- On-premises Azure DevOps Server remotes are recognised but not read, by `IsOnPremRemote`. Keep them out of the fetch path.
