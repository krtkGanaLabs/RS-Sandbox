"""What evidence reaches the worker, for a fixed set of questions.

Every retrieval fix in this project so far was validated the same way: run one
question, read the answer, decide it looked better. That cannot distinguish a
fix from a coincidence, it cannot tell you when a later change breaks an earlier
one, and it needs a running model to say anything at all.

This asserts the half that is deterministic. Retrieval either put the build
commands in front of the worker or it did not; that is checkable without
Ollama, without sampling, and in a couple of seconds. What the model then writes
is a separate question and a separate problem - but a wrong answer built on the
right evidence is a prompt bug, while a wrong answer built on the wrong evidence
is this file's, and until now nothing told them apart.

    python scripts/eval_retrieval.py [-v]

Offline, hermetic, and destructive to nothing: it builds a small repository in
a temporary directory and indexes it into a temporary data directory.
"""

from __future__ import annotations

import os
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

FIXTURE = {
    "README.md": """# Orbit

Orbit is a telemetry pipeline for flight-test data.

## Building on Windows

Requires MSVC 17.8 and CMake 3.25.

```sh
cmake -B build -S .
cmake --build build --config Release
```

## Running the tests

```sh
ctest --test-dir build
```
""",
    "CMakeLists.txt": """cmake_minimum_required(VERSION 3.25)
project(orbit CXX)
set(CMAKE_CXX_STANDARD 20)
add_executable(orbit src/main.cpp src/scheduler.cpp)
""",
    "docs/design.md": """# Scheduler design

The Scheduler owns the frame budget. `Scheduler::tick` drains the queue once
per frame and is deliberately not reentrant.
""",
    "src/scheduler.h": """#pragma once
namespace orbit {
class Scheduler {
public:
    void tick();
    int pending() const;
};
}
""",
    "src/scheduler.cpp": """#include "scheduler.h"
namespace orbit {
void Scheduler::tick() {
    // drain the queue
}
int Scheduler::pending() const { return 0; }
}
""",
    "src/main.cpp": """#include "scheduler.h"
int main() {
    orbit::Scheduler scheduler;
    scheduler.tick();
    return 0;
}
""",
}

# (question, what the planner said, what must be present, what must NOT be)
CASES: list[tuple[str, str, list[str], list[str]]] = [
    ("How do I build this?", "build",
     ["cmake -B build", "cmake --build build"], []),
    # The regression that cost three rounds: the planner rewrites the question
    # into a subtask that reads like a symbol lookup. The evidence must not
    # depend on the planner getting the classification right.
    ("How do I build this?", "symbols",
     ["cmake -B build"], []),
    ("How do I run the tests?", "build",
     ["ctest"], []),
    ("What is this repository about?", "overview",
     ["telemetry"], []),
    ("What are the main parts of this project?", "overview",
     ["src"], []),
    ("Where is Scheduler::tick defined?", "symbols",
     ["Scheduler", "tick"], []),
    ("What does Scheduler::tick do?", "symbols",
     ["drain the queue"], []),
    # Prose that only the document index can answer: the fact lives in a
    # sentence, not in a heading and not in a signature.
    ("Is the scheduler reentrant?", "docs",
     ["not reentrant"], []),
    ("Which compiler version is required?", "build",
     ["MSVC 17.8"], []),
    # Relationship questions. The body of a function cannot say who calls it;
    # only the reference index can, and until now the model could not see it.
    ("What calls Scheduler::tick?", "relations",
     ["References to", "main.cpp"], []),
    # ...and the same union property: a mislabelled relationship question must
    # still reach the reference index.
    ("What breaks if I change Scheduler::tick?", "symbols",
     ["References to"], []),
]


def _write_fixture(root: Path) -> None:
    for rel, body in FIXTURE.items():
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(body, encoding="utf-8")


def main() -> int:
    verbose = "-v" in sys.argv
    with tempfile.TemporaryDirectory() as tmp:
        repo_root = Path(tmp) / "orbit"
        repo_root.mkdir()
        _write_fixture(repo_root)
        os.environ["REDSQUIRREL_DATA_DIR"] = str(Path(tmp) / "data")

        from redsquirrel.ingest.pipeline import IndexOptions, IndexPipeline
        from redsquirrel.services.container import Container

        container = Container()
        repo = container.repository_service.open(str(repo_root), "orbit-eval")
        IndexPipeline(
            container.settings.index, container.files, container.symbols,
            container.index_runs, container.graph_writer,
            references=container.references, profiles=container.profiles,
            docs=container.docs,
        ).run(repo, IndexOptions(full=True))

        pruner = container.ast_pruner
        passed = failed = 0
        for question, kind, expected, forbidden in CASES:
            context = pruner.prune(
                repo_id=repo.id, root=repo_root,
                # The subtask a planner would actually produce: a rewrite that
                # has already lost the shape of the question.
                query="Identify the relevant code" if kind == "symbols" else question,
                requested_symbols=[], pinned_paths=[],
                original_query=question, context_kind=kind,
            )
            text = context.text
            missing = [want for want in expected if want.lower() not in text.lower()]
            present = [bad for bad in forbidden if bad.lower() in text.lower()]
            if missing or present:
                failed += 1
                print(f"  FAIL  [{kind:8}] {question}")
                if missing:
                    print(f"          missing: {missing}")
                if present:
                    print(f"          should not be present: {present}")
                if verbose:
                    print("        ---- context ----")
                    print("        " + text[:1200].replace("\n", "\n        "))
            else:
                passed += 1
                print(f"  PASS  [{kind:8}] {question}  ({len(text)} chars, "
                      f"{len(context.citations)} citation(s))")
        container.close()

    print(f"\n{passed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
