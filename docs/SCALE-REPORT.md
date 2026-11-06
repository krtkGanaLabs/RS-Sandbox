# Pass A — indexing and resolution at scale

Everything before this was measured against a 13-file sample. This is what
happened when the same code met a repository the size of a real one.

## Method

`scripts/gen_synthetic_repo.py` writes a C++ tree at a chosen size. It is not a
mock: every file compiles under `g++ -std=c++17 -fsyntax-only`, classes inherit
in bounded chains, headers forward-declare their pointer members and include
their bases, and free functions are declared in headers and defined in sources.

Its real value is the manifest. **The generator records the fully qualified name
of the callee it meant for every call it writes**, so resolver quality becomes
precision and recall instead of an opinion. Nobody can produce that from a real
codebase — no one knows the right answer for eighty thousand call sites.

The shape is deliberately hostile in the way a large codebase is hostile: every
class has `init`, `run`, `update`, `reset` and `flush`, so at 15,000 classes the
name `init` is defined 15,000 times. Alongside those, each class has one method
name unique in the whole repository, as a control.

`scripts/measure_scale.py` indexes a tree and reports what it cost and how right
it was, and can diff two runs.

    python scripts/gen_synthetic_repo.py --out /tmp/bigrepo --classes 15000
    python scripts/measure_scale.py --repo /tmp/bigrepo --label before
    python scripts/measure_scale.py --repo /tmp/bigrepo --label after --compare before

The "before" figures below are the previous release, run unmodified from a fresh
extraction of its own zip.

## Result

At 8,280 files — the largest size the previous code could finish in this
environment:

| | before | after |
|---|---|---|
| index time | 125.3 s | **13.5 s** |
| peak memory | 184 MB | 194 MB |
| calls resolved correctly | 56.8% | **100%** |
| calls resolved **wrongly** | 43.2% | **0%** |

At 30,200 files, which the previous code could not complete at all — it was
killed by the OOM killer after twenty minutes:

| | |
|---|---|
| index time | **60.2 s** |
| peak memory | 601 MB |
| symbols | 235,598 |
| CALLS edges | 81,198 |
| correct | **100%**, none hedged, none wrong |

Stage breakdown at 30,200 files: `scan 2.3s · parse 16.2s · persist_symbols 17.0s
· resolve 7.3s · write_graph 16.9s`.

## What was actually wrong

### Correctness: 43% of call edges pointed at the wrong function

Not "unresolved" — **wrong**. The resolver tried `same_file` (0.90) before
looking at the receiver, so `peer_->update()` inside `Widget.cpp` resolved to
`Widget::update`, because there is always an `update` in the same file. On 13
files that is usually right by luck. On 8,000 files it is wrong 5,666 times out
of 5,666.

Four things fixed it:

1. **Declared types are now recorded.** The parser emits a `VariableIR` for
   every member and local with the type it was written with, so the resolver can
   follow `peer_` to its class instead of matching a bare method name against
   the whole repository. This is the change that makes `Find references` viable.
2. **Written qualification is honoured.** `Base::init()` used to have its
   qualifier discarded before lookup. It is now the strongest signal there is.
3. **Ordering was inverted.** Explicit evidence — a qualifier, a receiver whose
   type is known, an implicit `this` inside a class — now outranks "there is a
   function with that name in this file", which is a coincidence rather than
   evidence.
4. **Namespace lookup.** An unqualified call now prefers a match in an enclosing
   namespace, innermost first, which is what C++ itself does. Without it,
   `helper()` called from `mod012` was indistinguishable from the `helper()` in
   the other ninety-nine modules.

`method_of_scope` was documented in the resolver's docstring and never
implemented. It is now.

### Cost: two accidentally quadratic helpers

Between them these were about 98% of an index run, and neither was visible on 13
files.

* `_resolve_include` compared each `#include` against **every path in the
  repository**: 175 million string comparisons on a 30k tree. Now indexed by
  basename first.
* `_implementation_closure` paired `foo.h` with `foo.cpp` by scanning every file
  in the repository, inside a loop over every included header, inside a loop over
  every file. Now a precomputed stem index, and cached per file.

Two smaller ones: parse statuses and symbol rows were each written in their own
transaction — 30,200 transactions per run, now one each.

`scripts/verify_offline.py` gained a guard that resolves 500 files and then
2,000 files and fails if the time grows more than 10x for 4x the work.

### The assumption that was wrong

Parsing was expected to be the bottleneck, and parallelising it was on the plan.
Measurement killed that: **1,200 files parse in 0.21 seconds**, and thread count
makes no difference. Parsing 30,200 files is 16 seconds of a 60-second run and
was never worth touching. The work went to the quadratics instead.

### Scoping

Generated code is now excluded by path pattern, not just by directory —
`*.pb.cc`, `moc_*.cpp`, `ui_*.h`, `*_generated.h` and similar sit *beside* real
source and cannot be excluded by directory name. On the synthetic tree this
removed 400 files that had been indexed as real code.

This is not only about speed. Every generated file declares more classes with
methods called `init` and `reset` — precisely the population that makes
resolution ambiguous for the code someone actually wants to ask about.

## What this does not prove

The synthetic repository is regular. Real C++ has templates, macros, overloads,
`auto`, and headers included through search paths that no compile database
describes. Every one of those is a case where a written type cannot be resolved,
and the honest outcome there is a lower-confidence edge or none at all.

**100% on this corpus means the rules are right and the ordering is right. It
does not mean 100% on your codebase.** The number to watch on a real tree is the
share of CALLS edges landing in `ambiguous`; on this corpus it is now zero, and
on a real one it will not be.
