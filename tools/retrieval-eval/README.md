# Retrieval checks with known answers

`rs eval <cases.json>` runs questions whose answers are known against an indexed repository and prints a table to
paste into the tracker. Each case checks two things:

- **command**: the given `rs` command (callers, callees, users, search_symbols, class_hierarchy, explain_view) must
  name every entry of `expect` and none of `absent`;
- **seed**: the starting context Ask builds from the question itself must name every entry of `seed`.

```
rs --repo <repository> index
rs --repo <repository> eval tools/retrieval-eval/<cases>.json
rs --repo <repository> eval <cases>.json seed=off      # commands only
```

Fields of a case: `id`, `kind`, `question`, optional `branch` (the report marks rows whose answer is for another
branch), `command` and `arguments`, `expect`, `absent`, `seed`, `bonus` (counted, not required). Names are matched
as written, so use the part that is certain (`AxisBase::Reset` matches `machine::AxisBase::Reset`).

The test suite runs `RSCore/Tests/Fixtures/machine.eval.json` against the fixture repository next to it on every
build. Cases about company code go in `private/`, which git ignores.
