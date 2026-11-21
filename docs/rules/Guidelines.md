# Team rules and guideline cards

A team writes its guidelines down once, in `.redsquirrel/rules.json` in the repository, and RedSquirrel uses them in
three ways:

- **Checks** the code (`rules`): the static checks, with the team's limits and severities, plus rules of the team's own.
- **Checks** the pull request (`rules` of kind `pr`): commit subjects, a linked work item, the description, tests, the
  branch name and what the diff must not add.
- **Shows** what only a person can judge (`guidelines`): guideline cards in the packet a reviewer or a model reads, and
  a review checklist per pull request.

Everything runs on the PC. Nothing is sent anywhere: the commits and the diff come from git, the pull request from the
Azure DevOps copy the app synced.

All names, texts and links below are invented examples.

## Where the file lives

| Layer | File | Who changes it |
|---|---|---|
| Built in | none | the checks RedSquirrel runs without any file |
| Team | `<repository>/.redsquirrel/rules.json` | the team, in a pull request like any other file |
| Personal | `UserData/rules.json` | you; it can turn off or loosen a team rule unless the team locked it |

Each file lists only what it changes or adds. A field left out keeps the value of the layer below. A file that cannot
be read changes nothing, and a rule or card that does not check out is left out with a note; the rest still applies.
With no file at all, RedSquirrel behaves exactly as without this feature.

The schema is `rs-schema/rules.schema.json` (`rs schema get rules`, or `docs/schema/rules.schema.json`).

## The file

```json
{
  "$schema": "rs-schema/rules.schema.json",
  "version": 1,
  "rules": [ ],
  "guidelines": [ ]
}
```

| Field | Meaning |
|---|---|
| `$schema` | always `rs-schema/rules.schema.json` |
| `version` | `1` |
| `rules` | the checks; may be left out when the file only has cards |
| `guidelines` | the guideline cards; may be left out when the file only has rules |
| `draft` | `true` in a file written by `tools/guidelines_draft.py`; remove it once a person has reviewed the file |

## Fields every rule has

```json
{
  "id": "no-printf",
  "title": "No printf in product code",
  "kind": "pattern",
  "level": 1,
  "severity": "warning",
  "enabled": true,
  "locked": false,
  "message": "Use the logger: it has the time and the thread.",
  "source": { "doc": "Example style guide", "section": "3.2", "url": "https://wiki.example.invalid/style#logging" }
}
```

| Field | Meaning | Default |
|---|---|---|
| `id` | a built-in check id to change it (`long-function`, `empty-catch`, ...), or a new id for a rule of the team's own | required |
| `title` | the name reports show | the id |
| `kind` | `static`, `pattern`, `naming`, `include`, `banned-api`, `file-header` or `pr` (below) | `static` for a built-in id, `pattern` for a new one |
| `level` | 0 Essentials, 1 Team, 2 Style, 3 Everything; the rule runs at this level and above | the check's, or 1 |
| `severity` | `error`, `warning` or `note` | the check's, or `warning` |
| `enabled` | `false` turns the rule off | `true` |
| `locked` | team file only: your personal file can then only make the rule stricter (higher severity, lower limit, earlier level) | `false` |
| `message` | the text of a finding; empty: a standard text | empty |
| `source` | the team document the rule enforces: `doc` (required), `section`, `url`; a plain string is taken as the doc | none |

The source travels with every finding. The Markdown and HTML reports print "Source: Example style guide §3.2" under
the check, the SARIF report gives the url as the rule's `helpUri` (Visual Studio and VS Code open it from the Error
List) and the source under `properties`, the JSON report keeps it per finding, and the packet's Checks card ends each
finding with "Source: Example style guide §3.2.".

## Rules for the code

### static: a built-in check

```json
{ "id": "long-function", "severity": "error", "options": { "limit": 60 }, "source": { "doc": "Example style guide", "section": "5.1" } }
```

`check` names the built-in check when the rule's id is different (`{ "id": "short-functions", "check": "long-function" }`).
`options.limit` sets the threshold of the checks that have one:

| Check | Limit | Built-in |
|---|---|---|
| `long-function` | lines of a function | 80 |
| `many-parameters` | parameters of a function | 6 |
| `deep-nesting` | blocks inside blocks | 4 |
| `complexity` | decision points + 1 | 15 |
| `large-file` | lines of a file | 1500 |
| `test-many-assertions` | assertions in one gtest test | 12 |

Function length, parameter count and nesting are these static checks; there is no separate rule kind for them.

### pattern: a regular expression on each line

```json
{ "id": "no-printf", "kind": "pattern", "pattern": "\\bprintf\\s*\\(", "files": "src/*.cpp", "message": "Use the logger." }
```

Every regular expression of a rules file has at most 300 characters, and a repeated group with a repeat inside
(`(x+)+`, `(a*b)*`) is refused: on a line that almost matches it would take for ever. Texts are searched in their
first 2000 characters.

`pattern` is an ECMAScript regular expression tried on every line of the files matching `files` (a glob; `*` also
crosses `/`, so `src/*.cpp` takes `src/motion/Axis.cpp` too; `**/` and `/**/` may match no folder, so `**/*.cpp` takes `a.cpp` and `src/**/*.cpp` takes `src/a.cpp`). Lines longer than 2000 characters are skipped.

### naming: names of one kind of symbol

```json
{ "id": "member-names", "kind": "naming", "symbol": "member", "pattern": "[a-z][A-Za-z0-9]*", "level": 2 }
```

`symbol` is `function`, `class`, `struct`, `enum`, `member` or `namespace`; the whole name must match `pattern`.

### include: what files include, and in which order

```json
{
  "id": "include-order",
  "kind": "include",
  "files": "src/*.cpp",
  "forbidden": ["^<windows\\.h>$", "^\"\\.\\./"],
  "required": ["^\"Precompiled\\.h\"$"],
  "order": ["^\"Precompiled\\.h\"$", "^\"", "^<"],
  "message": "Includes: precompiled header first, then our own, then system headers."
}
```

Each pattern is tried on the include as written, with its `<>` or `""`: `<vector>`, `"Axis/Motor.h"`.

| Field | Meaning |
|---|---|
| `forbidden` | an include that matches one is a finding on its line |
| `required` | each must match at least one include of the file outside `#if`, else a finding on line 1 |
| `order` | groups in order; an include's group is the first pattern it matches, an include in no group is free; an include in an earlier group after one of a later group is a finding |

Each `#if`, `#ifdef`, `#elif` and `#else` branch is ordered on its own, and the includes outside `#if` together, so
two branches are never compared with each other. `forbidden` looks at every include.

### banned-api: names that must not be called or used

```json
{ "id": "no-unsafe-copy", "kind": "banned-api", "names": ["strcpy", "sprintf", "std::auto_ptr"], "match": "call",
  "replacement": "std::snprintf, std::string or std::unique_ptr", "files": "**/*.cpp" }
```

| Field | Meaning |
|---|---|
| `names` | a plain name (`strcpy`) is also found as `std::strcpy`; a qualified name (`std::auto_ptr`) only with its scope |
| `members` | `true`: a plain name is also found as a member, `buffer.free()` and `pointer->free()`; `false` (the default) leaves another class's member of that name alone |
| `match` | `call` (the default): only calls; `identifier`: every use of the name, also in a type or a declaration |
| `replacement` | what to use instead; added to the finding as "Instead: ..." |

Names in comments and string literals are not findings. One finding per rule and line.

### file-header: the first lines of a file

```json
{ "id": "file-header", "kind": "file-header", "files": "**/*.h", "options": { "limit": 5 },
  "pattern": "Copyright \\(c\\) 20[0-9]{2} Example Team", "message": "Start the file with the copyright line." }
```

`pattern` is searched in the first `options.limit` lines (10 when not set). `^` is the start of those lines; use
`[\\s\\S]` to span lines.

Every code rule reads the syntax tree or the text without building anything; code the parser cannot read (an unclosed
brace, a cut-off call) gives what can still be found and never stops the run.

## Rules for the pull request

A rule of kind `pr` names its check in `check` (or in its id). The defaults below run without any file; a rules file changes one by id.

```json
{ "id": "commit-format", "kind": "pr", "check": "commit-subject", "severity": "error",
  "source": { "doc": "Example process page", "section": "2.1" } }
```

| Check | What it wants | Fields |
|---|---|---|
| `commit-subject` | every commit subject matches `pattern` | `pattern`; without one: `^(feat\|fix\|refactor\|test\|docs\|chore)\([a-z0-9-]+\): .+` |
| `subject-length` | no subject longer than the limit | `options.limit` characters (72) |
| `work-item` | the pull request links a work item, or the branch name has a number (`story/4711-soft-limit`), or a commit names one | `pattern` for the commit texts; without one `#123` or `AB#123` |
| `pr-description` | the description has at least the limit in characters | `options.limit` (1: not empty); not checked when the copy has no pull request for the branch (a note says so) |
| `work-item-title` | the titles of the linked User Stories and Bugs match `pattern`; not checked (with a note) when the copy has no titles | `pattern`; without one `<Component> - <Short description>` |
| `tests-touched` | a change to a source file also changes a test file | `sources` and `tests`: lists of globs (built in: `**/*.cpp`, `**/*.h` ... and `**/tests/**`, `**/*Tests.cpp` ...) |
| `branch-name` | the branch name matches `pattern` | `pattern` (required), e.g. `^(feature\|bugfix\|story)/[a-z0-9-]+$` |
| `diff-content` | no added line has what the team keeps out of the repository | `forbidden`: regular expressions; `names`: words in any case (people's or customers' names, internal host names); with neither: private keys, passwords and keys in quotes, cloud key ids, absolute paths to user folders (`C:\Users\...`, `/home/...`) |

A finding never repeats the text it found (it may be the secret): it says "The line adds a password or key in quotes."
or "The line adds name 2 of the rule's list." with the file and line. A commit subject a finding quotes is hidden when
it looks like it holds such a secret.

git is read the same way whatever its settings: fixed `a/` `b/` prefixes, no textconv, no colour. At most the newest
1000 commits and the first 8 MB of the diff are checked; a note says when more was there. `branch-name` is checked
only for a local branch (or the pull request's source branch), not for a remote ref or a bare commit.

```json
{ "id": "keep-out", "kind": "pr", "check": "diff-content", "severity": "error",
  "forbidden": ["[A-Za-z]:\\\\+Users\\\\+", "\\binternal-build-\\d+\\b"], "names": ["Examplecustomer", "Jane Example"] }
```

Run them with `rs -C <repository> prcheck [base..head] [format=md|html|sarif|junit|csv|json] [out=file]`. Without a
range it checks the default branch (`origin/HEAD`, `origin/main`, `origin/master`, `main` or `master`)`..HEAD`. It exits
with 1 when a finding has severity `error`, so a build step can stop on it. The same check is the command `pr_check`
for the app and MCP hosts.

### Defaults

These pull request rules load without a rules file. They follow a common Azure DevOps workflow; change or switch off any by its id.

| Rule | Default | Severity |
|---|---|---|
| `commit-subject` | `<type>(<scope>): <summary>`, type feat, fix, refactor, test, docs or chore | warning |
| `subject-length` | at most 72 characters | warning |
| `branch-name` | `story/`, `bugfix/`, `refactor/` or `docs/`, then `<id>-<kebab-title>`, at most 60 characters | warning |
| `target-branch` | the pull request targets `master` | warning |
| `work-item` | a work item is linked (`#1234`, `AB#1234` or a number in the branch) | warning |
| `work-item-title` | `<Component> - <Short description>` | note |
| `pr-description` | at least 40 characters (what changed, why, what to check) | note |
| `tests-touched` | a source change also changes a test | note |

The merge type (squash by default, fast-forward for a few clean commits) is not in the data a check can read before the
merge, so it is a checklist card (`pr-merge-type`) a reviewer ticks.

## Test design checks

Static checks for GoogleTest files (`TEST`, `TEST_F`, `TEST_P`), category "Test design". Each one's "why" cites the method of
the `test-design-method` card: test basis, test model (TD1), coverage items (TD2), test cases (TD3), with the techniques of
`test-design-techniques` (equivalence partitioning, boundary value analysis, decision table, pairwise).
They read the syntax tree only; a helper that asserts for the test must be named `Expect...`, `Assert...`, `Verify...`,
`Require...`, `Validate...` or `Check...` to count as an assertion.

| Check | Level | Severity | Finds |
|---|---|---|---|
| `test-no-assertion` | L0 | warning | a test body with no `EXPECT_`, `ASSERT_`, `FAIL`, `ADD_FAILURE` or assertion helper |
| `test-constant-assertion` | L0 | warning | `EXPECT_TRUE(true)`, `ASSERT_FALSE(false)`, `EXPECT_EQ(x, x)` |
| `test-name-vague` | L1 | note | a test named `Test1`, `Works`, `Basic`, `Simple` ... instead of what it covers |
| `test-disabled` | L1 | warning | a `DISABLED_` test or suite |
| `test-sleep` | L1 | warning | `sleep_for`, `Sleep`, `usleep` inside a test |
| `test-float-expect-eq` | L1 | warning | `EXPECT_EQ`/`ASSERT_EQ`/`_NE` with a floating-point literal |
| `test-many-assertions` | L2 | note | more assertions in one test than the limit (12) |

No built-in check was removed or re-levelled: the existing ones (risky constructs, size, headers, hygiene) fit a C++ team.
A check that a boundary in the code under test has a test on each side needs the code and the tests together; a
per-file scan cannot do that reliably, so it is not built in.

## Built-in guideline cards

Loaded without a file, with stable ids; a rules file replaces a card's fields by id. They are in plain English and name no
people, products or addresses.

| Card | Tags | Content |
|---|---|---|
| `test-design-method` | testing, test-design | basis, TD1 model, TD2 coverage items, TD3 cases; the four questions; do not start with `EXPECT_*` |
| `test-design-techniques` | testing, test-design | which technique for which code shape (EP, BVA, decision table, pairwise, EP+BVA, EP+DT) |
| `branch-and-pr-workflow` | process, git, pr | branch from the work item, prefixes, sync, rebase onto master (merge master as fallback), never merge into master by hand, PR contents, merge types |
| `backlog-and-board` | process, backlog | Feature, User Story, Bug; title format; columns New, Selected, Active, Resolved; on-hold tags `ToDescribe`, `ToReview`, `ToDiscuss` must not be started |
| `pr-description-contents` | process, pr, checklist | the description says what, why and what to check (review checklist item) |
| `pr-merge-type` | process, pr, checklist | squash by default, fast-forward when commits are clean (review checklist item) |

## Guideline cards

A card is one guideline as a person reads it. Cards hold what a check cannot see: whether a name is clear, whether a
lock is held too long, whether a dialog says what will happen.

```json
{
  "id": "G-THR-02",
  "title": "Hold a lock only as long as the shared data needs it",
  "text": "Copy what you need under the lock, then release it.\nNever call into another module while holding it.",
  "tags": ["threading"],
  "source": { "doc": "Example style guide", "section": "4.3", "url": "https://wiki.example.invalid/style#locks" },
  "checkable": false,
  "checks": []
}
```

| Field | Meaning | Default |
|---|---|---|
| `id` | stable id: letters and digits in parts joined by `-` (`G-NAM-03`); checklists and links point at it, so do not reuse one | required |
| `title` | one line | the id |
| `text` | Markdown; the packet indents it under the title | empty |
| `tags` | lower-case words (`naming`, `threading`, `ui`, `process`, `errors`, `testing` ...); a playbook picks cards by tag | none |
| `source` | as for rules: `doc`, `section`, `url` | none |
| `checkable` | `false`: only a person can judge it, so the review checklist lists it; `true`: rules check it | `false` |
| `checks` | the ids of the rules that check this card; a name that is no rule gives a note | empty |

Your personal file can add cards of your own and change a team card's fields; the same id replaces field by field.

### Cards in the packet

The packet's Guidelines card takes the cards of the tags a PR playbook names, then the pinned guidelines page of the
Wiki (when one is pinned):

```
The team's guideline cards for threading, 2 cards. Check the change against each; say which card a problem breaks.

- **G-THR-01 Join every thread** · threading · Example style guide §4.1
  A thread is joined before its owner goes away.
- **G-THR-02 Hold a lock only as long as the shared data needs it** · threading · Example style guide §4.3
  Copy what you need under the lock, then release it.
```

A playbook keeps its tags in `guidelineTags`: on the playbook's *Gather context* step ("Guideline tags", `naming, threading`)
and in the older flow XML as `<guidelineTags><item>threading</item></guidelineTags>`. No tags: every card. The
`pr_context` command takes `guideline_tags` to choose others for one packet, and the packet JSON lists the tags used
(`guidelineTags`) and the cards' ids (`guidelines`).

### The review checklist

For each pull request, every card that is not `checkable` is open, ok or not ok, with a note. It is kept in
`UserData/pr-checklist.json` (schema `pr-checklist`), written at once and atomically when an item changes:

```json
{ "repositories": { "<repository id>": { "1234": {
  "G-THR-02": { "state": "not-ok", "note": "The worker holds the lock across the motor call.", "when": 1794000000 } } } } }
```

The key is the pull request number, else the branch with `/` as `-` (`story-4711-soft-limit`).

## Drafting the file from existing pages

`tools/guidelines_draft.py` reads Markdown pages and writes a draft with one card per rule-like bullet:

```
python3 tools/guidelines_draft.py wiki/StyleGuide.md wiki/Process.md --url https://wiki.example.invalid/style --out .redsquirrel/rules.draft.json
```

- Headings are the sections: a heading "3.2 Naming" gives the section `3.2`, a heading without a number its text. The
  doc is the page's first `#` heading, or `--doc`.
- A bullet is rule-like when it says what to do or not to do ("must", "should", "never", "avoid", "prefer", ...) or
  starts with a verb such as "Use" or "Keep". Bullets in code blocks are skipped.
- Ids are `G-<first three letters of the heading>-NN`; tags are guessed from words in the heading and the bullet.
- It never invents checks: `rules` is empty and every card is `checkable: false` with empty `checks`.

Then a person reads the draft, fixes ids, titles and tags, writes the rules that can be automated (and names them
in the cards' `checks`), removes `draft`, and saves it as `.redsquirrel/rules.json`.

## Status

- In place: default pull request rules and built-in cards, test design checks, rule sources in every report and the Checks card, include, banned-api and file-header rules, the pull
  request rules with `rs prcheck` and `pr_check`, guideline cards with tags in the packet, the review checklist model,
  and the draft converter.
- Open: the screens for editing cards, choosing a playbook's tags and ticking the checklist. The static run of `rs static` reads the rules file.
