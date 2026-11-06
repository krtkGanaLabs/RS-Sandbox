#!/usr/bin/env python3
"""Generate a synthetic C++ repository at a chosen scale, with ground truth.

Why this exists
---------------
Everything in this project has been measured against a 13-file sample, which is
useless for the questions that actually matter on a large codebase: how long
indexing takes, how much memory resolution needs, and - the important one -
whether a call to ``init`` can still be resolved when fifteen thousand classes
have a method called ``init``.

The generator's real value is that **it knows the right answer**. Every call it
writes is recorded in a manifest with the fully qualified name of the callee it
meant. That turns resolver quality from an opinion into precision and recall.

What it produces
----------------
    <out>/include/<ns>/<Class>.h       one class per header
    <out>/src/<ns>/<Class>.cpp         its definitions
    <out>/src/<ns>/free.cpp            free functions, colliding across namespaces
    <out>/build/...                    noise: things an indexer must skip
    <out>/third_party/...              noise: vendored code
    <out>/generated/...                noise: machine-written code
    <out>/ground_truth.json            every call site and its intended callee

The call sites are chosen to exercise one resolution rule each, and the manifest
records which rule *should* fire, so a regression can be attributed rather than
just noticed.

    python scripts/gen_synthetic_repo.py --out /tmp/bigrepo --classes 15000
"""

from __future__ import annotations

import argparse
import json
import random
import shutil
import time
from pathlib import Path

# Method names deliberately shared by every class. These are the names that
# destroy `global_unique` on a real codebase.
COMMON_METHODS = ["init", "run", "update", "reset", "flush"]

# One unique method per class, so there is also a population of names that
# genuinely are globally unique - otherwise the measurement has no control group.
UNIQUE_METHOD_FMT = "compute{idx}"

CLASS_STEMS = ["Widget", "Handler", "Manager", "Buffer", "Session", "Worker",
               "Cache", "Router", "Parser", "Sink", "Source", "Codec"]


def header_text(ns: str, cls: str, idx: int, base: tuple[str, str] | None,
                member: tuple[str, str] | None) -> str:
    # A base class needs its full definition; a pointer member only needs a
    # forward declaration. Including both headers is what a naive generator does
    # and it produces include cycles that #pragma once turns into
    # "does not name a type" - so the member is forward-declared here and its
    # header is included in the .cpp instead. That is also what real C++ does.
    inc = []
    if base:
        inc.append(f'#include "{base[0]}/{base[1]}.h"')
    includes = "\n".join(inc)
    fwd = ""
    if member:
        fwd = f"namespace {member[0]} {{ class {member[1]}; }}\n"
    base_decl = f" : public {base[0]}::{base[1]}" if base else ""
    member_decl = f"    {member[0]}::{member[1]}* peer_;\n" if member else ""
    common = "\n".join(f"    void {m}();" for m in COMMON_METHODS)
    unique = UNIQUE_METHOD_FMT.format(idx=idx)
    return f"""#pragma once

#include <string>
{includes}

{fwd}
namespace {ns} {{

class {cls}{base_decl} {{
public:
    {cls}();
{common}
    int {unique}(int value);

private:
{member_decl}    int state_;
}};

}}  // namespace {ns}
"""


def source_text(ns: str, cls: str, idx: int, base: tuple[str, str] | None,
                member: tuple[str, str] | None, free_fn: str,
                truth: list[dict]) -> str:
    """Write the .cpp and append every call it contains to `truth`.

    Each method body is built so that its calls exercise one rule apiece:
    a sibling method on the same object (method_of_scope), a call through a
    member pointer whose declared type is known (receiver_class), a base-class
    method (inheritance), and a free function in the same namespace.
    """
    unique = UNIQUE_METHOD_FMT.format(idx=idx)
    lines: list[str] = []
    rel = f"src/{ns}/{cls}.cpp"

    def emit(text: str) -> None:
        lines.append(text)

    def call(text: str, callee: str, rule: str, caller: str) -> None:
        emit(text)
        truth.append({"rel_path": rel, "line": len(lines), "caller": caller,
                      "callee": callee, "expected_rule": rule})

    emit(f'#include "{ns}/{cls}.h"')
    emit("")
    emit("#include <iostream>")
    emit("")
    emit(f'#include "{ns}/free.h"')
    if member:
        # The full definition of the peer, needed to call through the pointer.
        emit(f'#include "{member[0]}/{member[1]}.h"')
    emit("")
    emit(f"namespace {ns} {{")
    emit("")
    emit(f"{cls}::{cls}() : state_(0) {{}}")
    emit("")

    # init(): calls a sibling method, and a free function in this namespace.
    caller = f"{ns}::{cls}::init"
    emit(f"void {cls}::init() {{")
    call(f"    reset();", f"{ns}::{cls}::reset", "method_of_scope", caller)
    call(f"    {free_fn}(state_);", f"{ns}::{free_fn}", "same_file_or_global", caller)
    emit("}")
    emit("")

    # run(): calls through the member pointer - the case that needs the
    # declared type of `peer_` to land on the right class.
    caller = f"{ns}::{cls}::run"
    emit(f"void {cls}::run() {{")
    if member:
        call(f"    peer_->update();", f"{member[0]}::{member[1]}::update",
             "receiver_class", caller)
    call(f"    flush();", f"{ns}::{cls}::flush", "method_of_scope", caller)
    emit("}")
    emit("")

    # update(): calls its own unique method, which no other class has.
    caller = f"{ns}::{cls}::update"
    emit(f"void {cls}::update() {{")
    call(f"    {unique}(state_);", f"{ns}::{cls}::{unique}", "same_file", caller)
    emit("}")
    emit("")

    # reset(): reaches into the base class, if there is one.
    caller = f"{ns}::{cls}::reset"
    emit(f"void {cls}::reset() {{")
    if base:
        call(f"    {base[1]}::init();", f"{base[0]}::{base[1]}::init",
             "receiver_class", caller)
    emit("    state_ = 0;")
    emit("}")
    emit("")

    emit(f"void {cls}::flush() {{")
    emit('    std::cout << state_ << std::endl;')
    emit("}")
    emit("")

    emit(f"int {cls}::{unique}(int value) {{")
    emit("    state_ += value;")
    emit("    return state_;")
    emit("}")
    emit("")
    emit(f"}}  // namespace {ns}")
    return "\n".join(lines) + "\n"


def free_header(ns: str, names: list[str]) -> str:
    decls = "\n".join(f"void {n}(int value);" for n in names)
    return f"""#pragma once

namespace {ns} {{

{decls}

}}  // namespace {ns}
"""


def free_text(ns: str, names: list[str]) -> str:
    body = "\n\n".join(
        f"void {n}(int value) {{\n    (void)value;\n}}" for n in names
    )
    return f"""#include "{ns}/free.h"

namespace {ns} {{

{body}

}}  // namespace {ns}
"""


def write_noise(out: Path, files: int) -> int:
    """Directories a real repository has and an indexer must not walk into.

    Without these, index scoping cannot be tested, and the scale numbers are a
    fiction - on a real tree the build output is often larger than the source.
    """
    written = 0
    for i in range(files):
        for sub, name in (("build/obj", f"gen_{i}.cpp"),
                          ("third_party/zlib", f"z_{i}.c"),
                          ("generated/proto", f"msg_{i}.pb.cc")):
            p = out / sub / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(
                f"// machine-written, should never be indexed\n"
                f"namespace noise {{ void init() {{}} void run() {{}} }}\n",
                encoding="utf-8")
            written += 1
    return written


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--classes", type=int, default=15000,
                    help="one header + one source each, so files is roughly 2x this")
    ap.add_argument("--namespaces", type=int, default=100)
    ap.add_argument("--noise", type=int, default=300,
                    help="noise files per directory kind")
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()

    rng = random.Random(args.seed)
    out = Path(args.out)
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    t0 = time.time()
    namespaces = [f"mod{i:03d}" for i in range(args.namespaces)]
    per_ns = max(1, args.classes // len(namespaces))

    # Lay out the class table first so members and bases can point at real
    # classes that will definitely exist.
    table: list[tuple[str, str, int]] = []
    for ni, ns in enumerate(namespaces):
        for ci in range(per_ns):
            stem = CLASS_STEMS[(ni + ci) % len(CLASS_STEMS)]
            table.append((ns, f"{stem}{ni:03d}{ci:04d}", len(table)))

    free_names = {ns: [f"helper{ i }" for i in range(3)] for ns in namespaces}

    truth: list[dict] = []
    for pos, (ns, cls, idx) in enumerate(table):
        # Inheritance in chains of at most four, always within one namespace.
        # Unbounded chains would give the last class an include depth in the
        # thousands, which no real codebase has and which would make the
        # include-closure measurement meaningless.
        base = None
        if pos % 4 != 0:
            b_ns, b_cls, _ = table[pos - 1]
            if b_ns == ns:
                base = (b_ns, b_cls)
        # A member pointer to a class in a *different* namespace, so the
        # receiver's type cannot be guessed from the enclosing scope.
        member = None
        if pos % 3 != 0:
            m_ns, m_cls, _ = table[rng.randrange(len(table))]
            if m_cls != cls:
                member = (m_ns, m_cls)

        free_fn = free_names[ns][pos % 3]

        h = out / "include" / ns / f"{cls}.h"
        h.parent.mkdir(parents=True, exist_ok=True)
        h.write_text(header_text(ns, cls, idx, base, member), encoding="utf-8")

        s = out / "src" / ns / f"{cls}.cpp"
        s.parent.mkdir(parents=True, exist_ok=True)
        s.write_text(source_text(ns, cls, idx, base, member, free_fn, truth),
                     encoding="utf-8")

    for ns in namespaces:
        h = out / "include" / ns / "free.h"
        h.parent.mkdir(parents=True, exist_ok=True)
        h.write_text(free_header(ns, free_names[ns]), encoding="utf-8")
        p = out / "src" / ns / "free.cpp"
        p.write_text(free_text(ns, free_names[ns]), encoding="utf-8")

    noise = write_noise(out, args.noise)

    (out / "ground_truth.json").write_text(
        json.dumps({"calls": truth}, indent=0), encoding="utf-8")

    source_files = len(table) * 2 + len(namespaces) * 2
    print(f"wrote {source_files} source files + {noise} noise files "
          f"in {time.time() - t0:.1f}s")
    print(f"  classes      {len(table)}")
    print(f"  namespaces   {len(namespaces)}")
    print(f"  ground truth {len(truth)} call sites")
    print(f"  method name collisions: '{COMMON_METHODS[0]}' defined "
          f"{len(table)} times")


if __name__ == "__main__":
    main()
