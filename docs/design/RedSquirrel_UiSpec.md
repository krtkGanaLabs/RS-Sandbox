# RedSquirrel UI design spec

Status: design spec, in use since 0.9.x. In Phase 1 the model controls (model pill, model picker, Ask about buttons) are greyed out with a reason. Everything here is drawn with Dear ImGui; no web views, no image files.

## 1. Principles

1. **One thing stands out at a time**: the current answer or the current decision. Everything else is quieter.
2. **Calm by default, details on demand.** Citations, traces and tool calls collapse to one line that opens.
3. **The conversation is the workspace.** Plans, diffs, figures and commits appear inside the chat where they happen.
4. **Always show what is happening, quietly.** Persistent pills, no popup storms.
5. **Nothing is hardcoded.** Every colour, size, radius and duration is a token. Widgets ask for tokens, never for numbers.
6. **Motion only means "busy".** It stops when the work stops, and can be switched off.
7. **The UI thread never waits.** See section 9.

## 2. Theme model

Three layers, resolved once per theme change (not per frame):

| Layer | Source | Purpose |
|---|---|---|
| 1. Host | the current `ImGuiStyle` (APACE's theme, or the standalone default) | base surfaces, text, accent |
| 2. Derived | computed from layer 1 | surface levels, phases, states, contrast fixes |
| 3. Override | optional `ui.toml` in the user data folder | anything the user or team wants different |

* **Light or dark** is detected from the luminance of `WindowBg` (`< 0.5` = dark).
* A missing override entry falls back to the derived value. A broken override file is logged and ignored.
* **Contrast guard:** every text token is checked against the surface it sits on. Below 4.5:1 (WCAG AA), its lightness is moved away from the surface until it passes.

## 3. Colour tokens

| Token | Derived from | Notes |
|---|---|---|
| `Surface0` | `WindowBg` | page background |
| `Surface1` | Surface0, lightness ±4 % | panels, reply cards |
| `Surface2` | Surface0, lightness ±8 % | raised cards, inputs |
| `Border` | `Border`, alpha 60 % | hairlines only |
| `Text` / `TextSecondary` / `TextMuted` | `Text` at 100 / 72 / 50 % mix toward the surface | three levels only |
| `Accent` | host accent (`CheckMark`/`ButtonActive`), else the RedSquirrel default `#D2552B` | one accent in the whole UI |
| `Success` / `Warning` / `Error` / `Info` | fixed hues, lightness per theme | state only, never decoration |
| `DiffAdd` / `DiffRemove` | Success / Error at 18 % alpha | diff backgrounds |

"±" means lighter on dark themes, darker on light themes.

### Phase colours

Fixed **hue** per phase; **lightness flips** with the theme so the same phase reads as the same colour in both.

| Phase | Hue | Dark theme L | Light theme L |
|---|---|---|---|
| Thinking | 270° (violet) | 72 % | 45 % |
| Planning | 215° (blue) | 70 % | 42 % |
| Building | 35° (amber) | 68 % | 40 % |
| Review | 175° (teal) | 66 % | 36 % |
| Done | 140° (green) | 64 % | 34 % |
| Failed | uses `Error` | | |

Saturation 65 % for all phases.

## 4. Size tokens

* **Spacing:** `S1 4`, `S2 8`, `S3 12`, `S4 16`, `S5 24`, `S6 32` px.
* **Radius:** `RSmall 6`, `RMedium 10`, `RLarge 16`, `RPill = height / 2`.
* **Type:** `Small 12`, `Body 14`, `Title 16` px, plus `Mono 13` for code. One UI font, one mono font.
* **Reading width:** reply text wraps at about 100 characters even when the panel is wider.
* All sizes are multiplied by the host's DPI / font scale, never fixed pixels on screen.

## 5. The gradient language

One recipe, used by every rounded element. Transparent-looking, **not glassy** (no blur).

**Percentages are mix ratios, not alpha.** When a theme is resolved, every tint is
computed once as a solid colour: `mix(colour, surface it sits on, ratio)`. The
result looks transparent but is identical on every machine, does not depend on
what happens to be behind it, and can be contrast-checked.

| Element | Fill (left → right) | Border | Text |
|---|---|---|---|
| Phase pill | phase colour 22 % → 6 % | phase colour 35 %, 1 px | phase colour 100 % |
| Status pill (model) | `Surface2` 100 % → 70 % | `Border` | `Text` |
| User bubble | `Accent` 18 % → 6 % | none | `Text` |
| Reply card | `Text` 6 % → 2 % | none | `Text` |
| Plan / diff card | `Surface2` 80 % → 50 % | `Border` | `Text` |

* **Gradients are horizontal**, drawn as one rounded rectangle with per-vertex colours.
* **Busy pulse:** the fill opacity breathes between 70 % and 100 % of its value over 1.5 s while a phase is active. With motion off, it stays at 100 %.

## 6. Layout

```
┌ RedSquirrel ▾ ──────────────────────────────────────────────────────┐
│ LEFT (cards)       │ CHAT (dock tab)  |  GRAPH / FIGURE (dock tab)  │
│ ▸ Sessions         │   messages ...                                 │
│ ▸ Repo + index     │                                                │
│ ▸ Figures          │ (● Claude Sonnet ⌂) (Planning…) (Ask|Build) (branch)
│                    │ ╭─────────────────────────────────────── (➤) ╮ │
│                    │ │ ask anything…                              │ │
└────────────────────┴────────────────────────────────────────────────┘
```

* **Dockable.** Every area is its own ImGui window with a stable name.
* **One menu, "RedSquirrel".** It holds the dock toggles, settings and theme. Drawn as items only, so standalone it lives in our menu bar and inside a host it is added to the host's menu.
* **Left** = rounded cards, collapsed by default except Sessions. Forms (open repo, reindex) live inside the cards, not as permanent panels.

## 7. Components

### Messages
Two clearly different tints, each with a light and a dark variant derived from the theme:
`UserTint` (from `Accent`) and `ModelTint` (neutral, from `Text`).

* **User:** right-aligned, compact bubble, `RLarge`, max 75 % of the width.
* **Reply:** left-aligned, full width, `RMedium` card. Header: a small pill with the squirrel and the model name. Body: rendered Markdown (headings, lists, code blocks in `Mono` on `Surface2`). Footer: one muted line `3 sources · 2 tools · 1.2 s`; clicking it expands citations and trace.
* **Text is selectable and copyable** in both.

### Phase line (inside a reply)
A phase pill followed by a muted detail: `(Building · step 1/2) reading scheduler.cpp`. Finished phases stay as a compact coloured strip, so the run reads as its steps.

### Plan card
Title, then **Concepts**, **Functions** (name · file · why), **Steps**, **Risks**, each collapsible; plus a small figure preview. Actions: **Approve** (accent), **Edit** (opens the inline editor), **Revise** (asks for a note), **Reject** (quiet).

### Diff card
Collapsed: `src/scheduler.cpp  +3 −1`. Expanded: unified or side-by-side (toggle), line numbers in `TextMuted`, three colour layers:

1. **Line background:** `DiffAdd` / `DiffRemove`.
2. **Changed words** within a changed line: `DiffAddStrong` / `DiffRemoveStrong` (word-level spans from `difflib`).
3. **Syntax colours** on top, from tree-sitter token spans sent with the diff rows. Tokens: `SynKeyword`, `SynType`, `SynString`, `SynComment`, `SynNumber`, `SynFunction`, each with light and dark variants.

All spans are computed by the core when the diff is made, never per frame. The same highlighter serves the code view and code blocks in chat. Actions as in the plan card. After apply, it collapses to `✓ committed a1b2c3 on llmgen/…`.

### Pills above the input
* **Model:** dot + name + a small icon-only "home" button. Dot: **glowing green** = checked and ready, grey = not checked, red = failed (tooltip says why). A model is selectable only after its check passes.
* **Phase:** the current phase pill, or hidden when idle.
* **Mode:** `Ask | Build` segmented pill.
* **Branch:** shown only in Build mode.

### Input
Fully rounded field on `Surface2`, grows to 6 lines, then scrolls. Send is a round icon inside on the right; while a run is busy it becomes **stop**. Enter sends, Shift+Enter adds a new line.

### Inline editor
Edit a plan or a diff before approving, using ImGuiColorTextEdit inside the card. Esc cancels; Ctrl+Enter applies the edit.

## 8. The red squirrel

Vector drawing, compiled in (no image file), scales to any size, adapts to the theme.

* **Geometry** (in a unit box): round body, face toward the viewer, two **small** dark eyes, two **small** pointed ears, light muzzle.
* **Tail:** a round **spiral** curling behind the body (about 1.25 turns), thickness tapering toward the tip.
* **Colours:** body and tail **red → orange** (`#B8321E` → `#E8792B`), darker shading on the inner side of the tail curl, light muzzle `#F3D9C4`. **Outline:** black on light themes, white on dark themes (`Text` token), 1–1.5 px.
* **States:** idle = still, an occasional blink. Busy = the tail sways slightly and picks up the current phase colour at its tip.
* **Sizes:** 16–20 px in pills, 64–96 px as the welcome mark in an empty chat.
* **Toggle:** Settings → Show mascot.

## 9. Threading and performance rules

* **Only the UI thread touches ImGui.**
* **Model and tool work runs on the bridge worker.** Results arrive through a queue and are polled once per frame.
* **Workers hand over immutable snapshots**, never pointers to live data.
* **Expensive layout** (graph layout, Markdown parsing of long answers) runs off-thread or once per message, then is cached; it is never recomputed per frame.
* **Long lists** (messages, diff lines, files) use `ImGuiListClipper`.
* **Every long job has a cancel token** and an owner; nothing is `detach()`ed.

## 10. Dialogs

Sync, open repository, settings and other dialogs use the same tokens: rounded
windows or popups that close once the setting is applied. No permanent form panels.

## 11. Repository atlas

Code understanding drawn natively, per repository:

* **Deterministic layer**, rebuilt on each sync from the index with no model:
  module and folder map, class hierarchies, call neighbourhoods, include graph,
  hotspots (highest fan-in / fan-out), entry points.
* **Model layer**, one run saved as data: a short purpose per module and class,
  plus grouping into concepts. Each entry stores the source hash it describes;
  after a sync, changed parts are flagged stale and refreshed, the rest is kept.
* **User edits win**: renamed groups, moved nodes and notes are stored on top
  and never overwritten by a re-run.
* **Private per user** for now, in the data folder. Exporting to the repository,
  with an editor to leave out chosen parts, is a later phase.

## 12. Sessions and memory

| Scope | Holds | Readable by |
|---|---|---|
| Session | the conversation | that session |
| Repository | atlas, facts, decisions, notes | every agent and model on that repository |
| User | preferences | everything |

* Agents **read** memory through read tools. They **write** only when the user
  says "remember" or approves a proposed note.
* Entries are tied to source hashes, so stale facts are flagged instead of trusted.
* **Retention defaults** (configurable): conversations are kept until deleted and
  auto-archived after 30 days without activity; traces and tool payloads, which
  can contain code, are deleted after 7 days.

## 13. Stored assets and figures

* **Icons, fonts and the mascot** are compiled into the binary, so no paths are involved.
* **Figures are data, not images:** the figure JSON (nodes, edges, user edits) is stored with the session in SQLite. It is drawn on demand in the current theme and exported (PNG, SVG, Mermaid, Markdown) only when asked.
* **Attached images** are stored as SQLite blobs keyed by content hash.

## 14. Open points

* How APACE hosts external windows and menus (module GUI vs. a plugin hook).
* Markdown renderer choice (`imgui_md` vs `imgui_markdown`) and text selection (`ImGuiTextSelect`), after a licence check.
* Exact APACE theme values, to verify the derivation and the contrast guard.
