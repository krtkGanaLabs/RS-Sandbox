# IT checks

These checks need nothing but a Command Prompt. They show that this beta does not talk to the network, opens no port and
leaves a record of what it does. Run them with the app open on a repository.

## 1. No open ports and no connections
Find the process id of the app:

```
tasklist /fi "imagename eq RedSquirrelApp.exe"
```

Then list its network activity (replace `1234` with the id from the first column):

```
netstat -ano | findstr 1234
```

Expected: no line at all. RedSquirrel does not listen on any port and holds no connection. One exception: a build with the APACE link holds a single connection to 127.0.0.1 (this PC only) while the APACE page is connected; it disappears when you disconnect or leave the page. Git and Azure DevOps reads use
their own programs; a short-lived `git.exe` fetch, if you start one, shows under git's own id, not RedSquirrel's. RedSquirrel never pushes. It commits only on its own agent branches, after you confirm, and your git hooks run as usual.

## 2. What the program is linked against
From a Developer Command Prompt (it provides `dumpbin`):

```
dumpbin /imports RedSquirrelApp.exe
```

Expected: the usual Windows libraries (KERNEL32, USER32, GDI32, SHELL32, ADVAPI32, d3d11 and so on). You will also see
**WINHTTP.dll**. This is expected: the model-provider code is part of the program and uses WinHTTP, but in this beta it
is never reached. While the mode is Offline no provider is created and every feature that would call a model or a remote
host is switched off (Settings › Mode shows the reason). The `rs about` output below states the same.

## 3. What this build contains
```
rs about
```

Prints the version and a "Build features" block, for example:

```
rs 0.1.9.26
Build features
  REDSQUIRREL_WITH_MCP_SERVER: OFF
  REDSQUIRREL_WITH_ADO_READER: ON
  REDSQUIRREL_BUILD_MODELS: 1
  REDSQUIRREL_BUILD_REMOTE: 1
Runtime mode: Offline
Allow scripts: off
Listening ports: none (RedSquirrel opens no port; MCP, when built in, uses standard input/output)
```

The same block is shown in the app under **Settings › About**. The MODELS and REMOTE lines are placeholders for now: they
say the code is present, while the runtime mode says whether it can run.

## 4. The action log
RedSquirrel records every program it starts, every file it writes, every clipboard copy and every host it asks, on this PC
only. The files are one per day, one JSON line per entry, in:

```
%LOCALAPPDATA%\RedSquirrel\actions
```

To read or export it in the app, open the Activity drawer and choose **Action log**. **Export** writes a CSV file and a
Markdown file (`actions-<date and time>`) into the Reports folder and says so in the page. The CSV opens in a
spreadsheet; the Markdown can be pasted into a ticket. Nothing in the log is sent anywhere.
