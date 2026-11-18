# RedSquirrel beta: quick start

RedSquirrel helps you read and review C and C++ code on your own PC. It works with any git repository that has C or
C++ code. This beta works **offline**: no AI model is used, nothing is sent anywhere, and every answer comes from
RedSquirrel's own index of your repository. The index is built on your PC and updates itself when files change.

## What it does offline
- **Code**: an Atlas of the repository (its parts, files, classes and functions, with who calls what), a walkthrough,
  a code view with a context rail (findings, callers, tests), a survey of the static checks and your wiki folder.
- **Ask**: questions in plain words ("who calls X", "what breaks if Y changes") answered from the index, as cards.
- **PR**: your branch's change symbol by symbol, a side-by-side diff, a packet to paste into Copilot or Claude, and
  static checks on the lines you changed.
- **Tests**: static checks over the repository, a branch or a folder, with reports you can export.
- **Chains**: ready-made chains of steps (presets) you can open, run and rate, or build your own.

## Get the app
Delivery is not decided yet. Use the path that matches how you received it.

**If you got the app zip (prebuilt)**
1. Unzip `RedSquirrel_<version>-beta.zip` anywhere you like (your Documents folder is fine). No installer, no admin rights.
2. Run `RedSquirrelApp.exe`. `rs.exe` next to it is the same tool for a terminal (`rs help`).

To update, unzip the new version next to the old one and delete the old folder; your data stays where it is (see below).

**If you build it yourself**
1. Double-click `open_vs.cmd` in the folder. It opens `out\vs-standalone\RedSquirrel.sln` and writes it first if it is missing.
2. Set the startup project to `RedSquirrelApp` and the configuration to `Release`, then build and run.

## Open a repository
Click the folder pill at the top left, then **Open a folder...**, and pick the folder of a git repository with C or C++
code. The first index takes from seconds to a few minutes on a large code base; the status chip at the top shows how
far it is, and the **Activity** drawer (click the chip) lists everything that runs in the background.

## A 10-minute tour
1. **Code (2 min).** Start at the Atlas overview: the main parts and where to start reading. Click a part, a file, then
   a function: each page says who uses it and what it uses. Switch to **Code view** for the source with the context rail.
2. **Ask (2 min).** Type a question such as "who calls main" or "what does Parse use". Answers are cards with links into
   the code; a chat belongs to the session you were in.
3. **PR (3 min).** Check out a branch with changes. In **PR › My PRs**, **Packet** collects the change and its context
   for an AI assistant you already use (copy it, or write it to a prompt file). **Checks** runs the static checks on the
   lines your branch changed. Hide what you do not need, accept what you will fix, and copy the rest.
4. **Tests (2 min).** In **Tests › Static**, pick the Repository scope and **L1 Team**, then **Run the checks**. Export
   the result as HTML, Markdown, SARIF (Visual Studio's Error List), JUnit or CSV. **Save as baseline** lets later runs
   show only what is new.
5. **Flows (1 min).** Open **Flows**, pick a preset, run it, and give it a rating and a note. This feedback helps us most.

## Home, Git, Chains and Copy to agent
**Home.** The static start page: quick actions, your repositories, Continue, what changed since you were here, checks
and flows. When the chip at the top says **Offline**, it means no language model is connected.

**Git place.** Use it to bring your branch up to date and to look around.
- **Overview** and **Connections** show the base branch RedSquirrel found, your backup branches and the remotes.
- **Update branch** replays your own commits, oldest first, onto a new branch made from the server's latest `master`.
  It never pushes; it shows the push command for you to copy. Every step that writes asks for **Confirm**. **Abort**
  puts everything back: your original branch stays as it was and the backup stays.
- **PR & commit** runs the checks on a pull request or on commits.
- **History** lists the commits.
- **Branches** can delete a local `backup/` branch after a confirm. It never deletes a remote branch.

**Chains.** **Chains** opens a library of cards. Pick one to preview, run or rate it. Editing happens on a separate
editor page with a Palette and an Inspector.

**Copy to agent.** A button that copies only the context that matters, as Markdown, for an AI assistant you already use.
Choose **Small** (signature and place) or **Large** (adds the code around it). Both start with a table of contents and
a list of what was left out. It is available for a symbol, a code selection, a finding, a Tests report, an Update
branch conflict and a pull request. Secrets are cut out and secret files are never read. On some cards it may still
be called Copy for agent.

## Run a program, and scripts
**Settings › Run APACE** holds the path to one program (an `.exe`). **Run** starts only that program, shows its output
and its exit code, and **Stop** ends it. There is no command line to type and no shell in between.

**Allow scripts** on the same page is **off** by default. While it is off, RedSquirrel runs no PowerShell, batch or other
script anywhere: the Script step of a chain is greyed out, and features that need a script (for example preparing a
compile database with the Visual Studio environment) say so instead of running. Turn it on only where scripts are
allowed on your PC.

## Not in this beta
- No model calls: the chat, agent steps of chains and rewording texts wait for a connected mode. Each says so.
- Azure DevOps is read only: pull requests, stories and threads are synced to a local copy; nothing is written back.
- Running RedSquirrel inside another application is not part of this beta. It can start one configured program next
  to it (see Run a program).

## Known issues
- _(to be filled in for each beta)_

## Sending feedback
1. In **Settings › Your data**, click **Export settings**. Next to the settings file it copies your flow preset ratings
   and notes and your PR review checklist, if you have them. No key or token is ever written.
2. Fill in the feedback sheet you received with this beta.
3. Send both (the exported folder and the sheet) as described in your beta invitation.

## Where your data lives, and how to remove it
- Everything RedSquirrel keeps is in `%LOCALAPPDATA%\RedSquirrel`: the index database, your settings and sessions
  (`UserData`), reports, exports and notes. **Settings › Your data › Open the folder** takes you there.
- Keys and tokens, if you ever enter one, are kept in Windows Credential Manager, never in a file.
- In a repository, RedSquirrel writes only what you ask for: a prompt or context file from the PR packet, or team pages
  and rules under the repository's `.redsquirrel` folder.

To remove RedSquirrel completely: close it, delete the folder you unzipped, and delete `%LOCALAPPDATA%\RedSquirrel`.
If you stored a key, remove the RedSquirrel entries in Credential Manager (Windows Credentials).
