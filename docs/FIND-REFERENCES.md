# Find references and call hierarchy

Two things this tool can now answer **without the language model**: who calls a
symbol, and everywhere a symbol is mentioned. They are recorded graph edges, so
the answer is identical every time, arrives in milliseconds, and every row cites
a file and a line you can open.

That matters beyond convenience. It gives the tool a use before anyone has
decided to trust the LLM half.

```
cairn calls ns::Class::method              # who calls it, transitively
cairn calls ns::Class::method --outgoing   # what it calls
cairn refs  ns::Class::method              # every mention, grouped by confidence
```

## Call hierarchy

A recursive walk over `CALLS`, bounded at `MAX_CALL_DEPTH = 4`. Four levels is
what a person can read; the edge count grows roughly geometrically and an
unbounded walk on a real codebase returns most of the program.

The confidence floor applies at **every hop**, so a single inferred edge cannot
smuggle a whole subtree into an answer. A recursive call graph reaches the same
symbol at several depths, and each is reported once at its shortest — otherwise
a mutually recursive pair fills the output with itself.

## References

Stored in `symbol_references`, deliberately not in `graph_edges`: references
outnumber call edges by roughly an order of magnitude, and sharing an index with
them would make every existing traversal pay for a feature it does not use.

Four kinds are recorded — `call`, `declaration`, `type`, `inherit` — and they are
**projected out of resolution rather than resolved a second time**. Calls and
inheritance are read back off the edges the resolver just produced, so the
reference view and the graph view cannot drift apart or disagree about a
confidence.

**Only references that land on an indexed symbol are kept.** A mention of
`std::vector` or a Win32 handle resolves to nothing this repository contains, and
listing it would be noise nobody can act on.

## Confidence is shown, never hidden

Without a compiler front end some edges are inferred. `cairn refs` separates
`certain` (≥ 0.7) from `possible` rather than merging or filtering:

```
references to ImGui::Begin
  61 certain, 16 possible
```

Presenting an inferred edge as a certainty is how a tool like this loses trust
the first time somebody checks it. Sixteen possible references you can scan is a
better answer than sixty-one that quietly omit them.

## Overloads

Argument counts now narrow overloads before the resolver hedges. On Dear ImGui
this took ambiguous call edges from **44.5% to 30.3%** with no type inference at
all.

It is deliberately conservative: a call whose arguments could not be counted, a
signature that could not be read, or a filter that would remove every candidate
all leave the set untouched. Narrowing to the wrong answer is worse than not
narrowing.

The remaining ~30% is honest ambiguity — `resize`, `push_back`, `ImVec2` — where
distinguishing overloads needs argument *types*, not counts.

## Measured

Dear ImGui, 96 files, 5,589 symbols:

| | |
|---|---:|
| references recorded | 29,982 |
| index time, including references | 3.4 s |
| database | 23 MB |
| `find_references('ImGui::Begin')` | 77 rows in **13 ms** |
| `call_hierarchy_in('ImGui::Begin')` | 93 rows in 269 ms |

On the 8,080-file ground-truth corpus the reference pass adds 1.6 s to an 11.7 s
index, and resolution is still **21,666 / 21,666 correct**.
