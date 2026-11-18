> History: written before the 2026-11-11 docs refresh and corrected on 2026-11-18 for the build option, redirects and offline sync. Current rules: [decision 27](../../decisions/README.md). Current pages: [architecture](../architecture.md), [places and features](../places-and-features.md).

# Azure DevOps link

RedSquirrel reads pull requests, their comment threads and branch policies, and the team's board from Azure DevOps (cloud), read only and without a model. The PR panel shows them as two pages, Merge and Board; the `ado_*` commands give the same data to `rs`, MCP hosts and agents.

## Shape

```
AdoSync (one per open repository, own worker thread)
  └─ fetch ──► AdoWebReader (hidden Edge WebView2, own thread)  ──►  dev.azure.com/<organisation>/…/_apis/…
  └─ save ──► AdoStore (table ado_cache: one JSON copy per repository)
                 ▲
PR panel (Merge, Board) · ado_status · ado_pr · ado_item · ado_board   — read the copy only
```

- Only the app syncs. No command, agent or host reaches the network; they read the last copy, also offline.
- A sync pass reads: who is signed in, the active pull requests with their threads, policies and linked stories, recently completed pull requests, the board's columns and the stories on the backlog. A failed step keeps the last complete copy and records why.
- The repository's organisation, project and repository come from `git remote get-url origin` (HTTPS, SSH and the older `visualstudio.com` forms).

## Sync modes (setting `ado_sync`, a person only)

| Mode | What happens |
|---|---|
| auto (default) | A pass on open, then every 5 minutes while the window has input; paused after 10 idle minutes |
| manual | Only when a person presses Refresh |
| off | The browser is never started and nothing leaves the PC; the last copy still shows |

The model mode does not change the sync: it runs in offline mode too, read only (since 0.9.18).

`ado_team` names the team whose board is shown; empty is "<project> Team". A wrong team leaves the board empty and keeps the pull requests.

## Signing in

The reader is an Edge WebView2 with its own profile in the data folder (`WebView2/`), created with single sign-on through the Windows account, so conditional access applies as in Edge. No token, key or PAT is created or stored by RedSquirrel. When the session has expired, the Merge page offers Sign in: a small window shows Microsoft's sign-in and hides itself once back on dev.azure.com. Sign out clears the profile and forgets the copy.

## Safety rules

- **Reads only.** Every address passes `IsAllowedUrl` before it is opened: `https://dev.azure.com/<organisation>/…/_apis/…`, no `..`. Only GET; nothing is written to Azure DevOps.
- **No script.** A read is a navigation to the API address; the reply is taken in C++ from WebView2's response event. Scripts are off, except while a person signs in.
- **Navigation allowlist.** The browser may only go to dev.azure.com and Microsoft's sign-in hosts; any other navigation, redirects included, is cancelled and logged. A 3xx reply to a read is treated as signed out, never followed as data.
- **Browser features off.** Developer tools, context menu, script dialogs, host objects, web messages, accelerator keys, the status bar, autofill and password saving; new windows, downloads and permission requests are refused.
- **Replies as data.** Replies larger than 16 MB are refused. A sign-in page instead of JSON is reported as signed out. Story text becomes Markdown (no HTML is rendered); people's comments are shown as plain text and marked as data, not instructions, wherever an agent reads them.
- **Threads.** Azure DevOps' own threads (votes, status changes, auto-complete) are recognised and kept out of the comment list.

## Building

The reader needs the WebView2 SDK in `third_party/webview2/` (`include/*.h` and `x64/WebView2LoaderStatic.lib`, from the `Microsoft.Web.WebView2` package). CMake turns it on when both are there and the option `REDSQUIRREL_WITH_ADO_READER` is ON, which is the default (`RS_HAVE_WEBVIEW2`). With the option OFF nothing of WebView2 is linked and the reader is null. Without the SDK everything builds, the copy and the demo work, and the sync says the reader is not built.

## Demo data

`RedSquirrelAdoDemo` holds recorded replies trimmed to the fields the parsers read; the comment thread and the stories named "Demo" are made up in the same shape. The tests and the tour use it, and the PR panel offers it as "Try it with demo data".

## Status and open areas

- The pull request, thread, policy and work item parsers, the sync, the copy and the commands are covered by tests on recorded replies.
- The WebView2 reader is built on Windows and is part of the laptop zip. A check against the real project on the laptop is still open.
- Comment lines can drift after a later push: the iteration a thread was written on is not read yet.
- Work item comments are parsed but not part of a sync pass.
- Writing back (votes, replies, resolving threads) is out of scope.
