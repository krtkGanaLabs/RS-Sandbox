# RedSquirrel – UI checklist

One line per element. **Placed** = in the right spot and lined up with its neighbours. **Works** = its function is wired to RSCore (offline) or is greyed out in Phase 1 and waits for Phase 2.
"Linux shot" = checked in the Linux screenshot harness; Windows is the hand check from `RedSquirrel_WindowsTest.md`.

Rules for every panel: no scrollbars (the wheel scrolls what's under the mouse, Shift+wheel sideways); every sentence wraps at its panel or card edge; card titles show their last part with the full name on hover; switches for on/off, capsules for choices.

| Element | Placed | Works | Linux shot | Windows |
|---|---|---|---|---|
| **Header** – Home/back/forward capsule (Home in squirrel orange) · places Atlas/PR/Memory centred · mode chip, counts, Chains, View, Settings | ✓ | ✓ | ✓ | ☐ |
| **Home** – full window, squirrel, greeting, search, repositories, Go to, Continue | ✓ | ✓ | ✓ | ☐ |
| **Navigator** – Chats/Files/Projects, repo card, branch row, Solution/Folders tree, archived switch | ✓ | ✓ | ✓ | ☐ |
| **Companion** – corner slot, phase chip, aura per phase, signals | ✓ | ✓ | ✓ | ☐ |
| **Companion pill** – shrink/grow button, same corner, setting remembered | ✓ | ✓ | ✓ | ☐ |
| **Activity tray** – index, fetch, review build, flow run, autosave | ✓ | ✓ | ✓ | ☐ |
| **Atlas first view** – README line, Copy for agent, Continue cards, Main parts, dependency picture | ✓ | ✓ | ✓ | ☐ |
| **Atlas symbol page** – family chips by depth + legend, code in colour, Page/In its file, uses with reasons | ✓ | ✓ | ✓ | ☐ |
| **Atlas command bar** – find, callers, explain, review_changes | ✓ | ✓ | ✓ | ☐ |
| **Code viewer** – recent files when empty, colours, outline, jump to line | ✓ | ✓ | ✓ | ☐ |
| **PR first view** – branch cards, Reviewed lately | ✓ | ✓ | ✓ | ☐ |
| **PR review** – branch list, Review/Diff/Agent page tabs, Import page, Copy for agent (with the change set) | ✓ | ✓ | ✓ | ☐ |
| **PR change set** – one card per changed symbol (change chip, file:line, callers, signatures before/after, opens its Atlas page), the change set's checks under To look at, Tests to run in the side column | ✓ | ✓ | ✓ | ☐ |
| **Side-by-side diff** – rounded card, Before/After lanes named by branch, hatched gaps, ‹ › per function, Shift+wheel moves long lines | ✓ | ✓ | ✓ | ☐ |
| **Review checks** – cards below the diff, auto-build when not built | ✓ | ✓ | ✓ | ☐ |
| **Memory** – team/personal tree, prompt contexts (header/footer), Atlas notes, Remembered, recent work | ✓ | ✓ | ✓ | ☐ |
| **Autosave** – line under the Memory tree, survives restart | ✓ | ✓ | ✓ | ☐ |
| **rs-html pages** – model or agent pages in rs-html v1 drawn as cards on the 12-column grid (wide, half, small), what the schema does not allow taken out and named; `.html` files in the reader through the same schema; team page groups on the Atlas home; file icons and colours by type | ✓ | ✓ | ✓ | ☐ |
| **PR Merge / Board / story (Azure DevOps)** – PR head with state, readiness and auto-complete chips; reviewer avatars with vote badges; policy rows; thread cards with status pills, indented replies, show resolved; work item cards with type colour; board columns with counts and only mine; story page with description, acceptance criteria, development links and parent; thread bubbles on the diff and back | ✓ | ✓ (copy and demo) | ✓ | ☐ |
| **Tests window** – sessions, suites and tests with trust; Approve, Run, Update from its chain; last run's step log and report folder; statistics; bench environment shown; nightly line; Add samples; Import from clipboard | ✓ | ✓ | ✓ | ☐ |
| **Windows check in the PR panel** – the latest windows-check run for the branch's commit: status, counts, failures | ✓ | ✓ | – | ☐ |
| **Pages from agents** – ui/show_html pages as HTML cards (Drey): free layout, tables, inline SVG drawn as shapes in the theme's colours, Copy, links to files and Atlas pages | ✓ | ✓ | ✓ | ☐ |
| **Chains page** – sections that fold, ready-made flows (Git, Search, Atlas, Memory, Set up, Checks), right-click menu shaped like a node (steps and ready-made flows), Subflow steps (double-click opens), branch list in the Run box, offline flows from the chat's mode pill | ✓ | ✓ (offline flows) | ✓ | ☐ |
| **Chains editor** – nodes with kind line, elbow links, Tidy, Save for me / team | ✓ | ✓ | ✓ | ☐ |
| **Settings page** – Mode & Git, Changes, Appearance, Usage; switches on one edge | ✓ | ✓ | ✓ | ☐ |
| **Settings → Models / Keys / Local model** | ✓ | Phase 2 | ✓ | ☐ |
| **Atlas written by a model** – one-time question, one call for the whole repository, Wide/Half/Small cards, file text on open when stale, hidden where empty | ✓ | ✓ (call path unit-tested; live model on Windows) | ✓ | ☐ |
| **Chat** – empty state with Try cards, mood drives the companion | ✓ | Phase 2 | ✓ | ☐ |
| **Offline meaning search** – the chat answers from the index as cards (names, files, folders, lines, docs), a picture beside, follow-up questions, "Teach this question" saves to your phrasebook; off when connected | ✓ | ✓ | – | ☐ |
| **Linked panels** – the Atlas page picks the side bar's file (folders open, row selected and scrolled to); the PR's function on show moves the Atlas there quietly; chat cards open their page | ✓ | ✓ | – | ☐ |
| **What it did / Trace** | ✓ | Phase 2 | – | ☐ |
| **Light theme** | ✓ | ✓ | ✓ | ☐ |
| **APACE plugin** – menu, docking inside the host | – | ✓ (stub) | – | ☐ |

## Still open

- Every Windows box: nothing is ticked until the hand test on Windows.
- Phase 2 rows wait for the APACE hooks and a model; they draw and lay out correctly offline.
- Drey cards: SVG arcs are drawn as lines, gradients and dashes are not drawn, an arrow marker defined after its path is missing; no text selection (Copy takes the whole page).
- Change set: callers and tests come from the index of the checked-out tree; a prototype-only change is not reported; classes are reported through their members.
- Atlas init in connected mode (small model fills sections, cards with times, greyed offline): to discuss after the UI is linked.
