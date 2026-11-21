# PR and Git in 5 minutes

RedSquirrel reads your code and your pull requests on your own PC. In this beta it sends nothing anywhere and it never pushes.

## 1. Start
1. Unzip the beta zip anywhere (no installer, no admin rights) and run `RedSquirrelApp.exe`.
2. Click the folder pill at the top left, then **Open a folder...**, and pick a git repository with C or C++ code. The first index takes seconds to a few minutes; the status chip shows progress.

## 2. Azure DevOps (read only)
RedSquirrel reads your pull requests with your Windows sign-in. There is nothing to type and nothing is written back. The **ADO** chip on the PR pages shows when it last read; its tooltip says who you are signed in as. If a read stops, a **Sign in** button appears next to it. The refresh button reads again now.

## 3. Pull requests
Open **PR**. It has three views:
- **Home** (the "Pull requests" page): what waits for your review, your own open work and branches that could become a pull request.
- **My PRs**: your branches. Open one for its commits and its packet.
- **Reviews**: pick a branch to review it. Tabs: **Review**, **Diff**, **Merge** (the Azure DevOps pull request page with its comments and reviewers), **Board**, **Checks** and **Packet**.

**Checks** runs the static checks on the lines the branch changed. Below them, **Guidelines** is your checklist: mark each item **Still open**, **Ok** or **Not ok**, add a note, and use **Copy checklist** to paste it into a review comment.

**Packet** collects the change and its context. **Copy to agent** (**Small** or **Large**) copies it as Markdown for an AI assistant you already use. Secrets are cut out.

## 4. Git
Open **Git**. Tabs: **Overview**, **Update branch**, **History**, **Branches**.
- **Overview** shows your branch, its base, backups and connections.
- **History** lists the commits since the base; pick one to see its diff.
- **Branches** lists local and remote branches. Only a local `backup/` branch can be deleted, after a confirm.
- **Fetch** (top right of the page) downloads the server's branches. It is the only command that reaches the network. Your files and branches stay as they are.

## 5. Update branch
**Update branch** replays your commits onto the latest main branch, on a **new local branch**. It makes a backup first, asks for **Confirm** before each step that writes, and **Abort** puts everything back.
RedSquirrel never pushes. It commits only on its own agent branches, after you confirm, and your git hooks run as usual. When it is done, the developer takes the result: cherry-pick the commits, or squash them, and push with their own tools.

## 6. Greyed items
Anything that needs a language model or a remote service is visible but greyed out. The reason reads "Off in Phase 1: waits for IT approval".

## 7. Logs and feedback
Everything RedSquirrel keeps is in `%LOCALAPPDATA%\RedSquirrel`. To send feedback, go to **Settings › Your data**, click **Export settings**, and send the exported folder with the feedback sheet. No key or token is ever written. **Open the folder** on the same page shows where your data lives.
