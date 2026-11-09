"""Generates a question set for offline meaning search from an indexed repository.

Every question has its answer taken from the index itself (the call graph, the class family, the files, the
string literals in the code), so the set can be made fresh for any repository and any seed:

    python generate.py <redsquirrel.db> <repository name> <seed> <wording 1|2|3> <out.json>

The wording picks one of three pools of phrasings, so a later round asks the same kinds of question in words the
earlier rounds did not use.
"""
import json
import random
import re
import sqlite3
import sys
from pathlib import Path

WORDINGS = {
    1: {
        "callers": ["who calls {x}", "what calls {x}?", "where is {x} called from", "callers of {x}"],
        "callees": ["what does {x} call", "what functions are called by {x}", "callees of {x}"],
        "code": ["show the code of {x}", "where is {x} defined", "show me {x}"],
        "meaning": ["where is {w} handled", "code for {w}", "which functions handle {w}"],
        "file": ["get me the file {f}", "show me the file {f}", "open file {f}"],
        "family": ["subclasses of {x}", "which classes derive from {x}", "children of {x}"],
        "text": ["find the text {t}", "where is the message {t}", "grep {t}"],
        "story": ["get me the details of user story {n}", "details of work item {n}"],
        "branch": ["fetch branch {b}", "show me the branch {b}"],
    },
    2: {
        "callers": ["can you tell me who calls {x}", "which functions invoke {x}?", "who depends on {x}", "find the callers for {x}"],
        "callees": ["what happens inside {x}", "what does {x} use", "trace {x}"],
        "code": ["read me the source of {x}", "code of {x}", "where is {x} implemented"],
        "meaning": ["anything about {w}", "where do we {w}", "who handles {w}"],
        "file": ["fetch the file {f} please", "give me file {f}", "file {f} details"],
        "family": ["implementations of {x}", "who implements {x}", "which classes extend {x}"],
        "text": ["search the code for {t}", "lines with {t}", "where do we log {t}"],
        "story": ["please give me the details of US-{n}", "fetch story {n}"],
        "branch": ["give me the branch {b} details", "get branch {b}"],
    },
    3: {
        "callers": ["hey, who calls {x}?", "where does {x} get called", "who triggers {x}", "is {x} still used"],
        "callees": ["walk me through {x}", "step into {x}", "what runs after {x}"],
        "code": ["show me the code for {x}", "show {x}", "the source of {x} please"],
        "meaning": ["where is the {w} logic", "files about {w}", "code related to {w}"],
        "file": ["pull up the file {f}", "can i see the file {f}", "show the header {f}"],
        "family": ["what is built on {x}", "classes derived from {x}", "derived classes of {x}"],
        "text": ["where is the error {t}", "who logs {t}", "find {t} in the code"],
        "story": ["what do we have on ticket {n}", "bug {n} details please"],
        "branch": ["review branch {b}", "what changed on branch {b}"],
    },
}
# How people say a name's words differently: another word for it, or another form of it. Kept apart from the
# phrasebook's own synonyms on purpose, so the set measures what the ranker understands, not what it was told.
SWAP = {"init": "setup", "initialize": "setup", "start": "begin", "stop": "halt", "load": "read", "save": "write",
        "free": "release", "create": "make", "delete": "remove", "remove": "delete", "find": "search", "print": "show",
        "update": "refresh", "reset": "clear", "error": "failure", "count": "number", "size": "length", "alloc": "allocate",
        "buffer": "buf", "params": "parameters", "ctx": "context", "context": "ctx", "copy": "duplicate", "add": "append",
        "check": "verify", "parse": "read", "close": "shut", "open": "begin", "send": "post", "handle": "process",
        "config": "settings", "settings": "config", "draw": "render", "render": "draw", "list": "enumerate", "build": "make"}
STOP = {"get", "set", "is", "to", "of", "the", "and", "or", "for", "on", "in", "a", "an", "by", "with"}


def name_words(name):
    words = re.sub(r"([a-z0-9])([A-Z])", r"\1 \2", name.split("::")[-1]).replace("_", " ").lower().split()
    return [word for word in words if len(word) > 2 and word not in STOP and not word.isdigit()]


def main():
    database, repository, seed, wording, out = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
    rng = random.Random(seed)
    phrases = WORDINGS[wording]
    connection = sqlite3.connect(database)
    repo_id, root = connection.execute("SELECT id, root_path FROM repositories WHERE name = ?", (repository,)).fetchone()
    symbols = {row[0]: row[1:] for row in connection.execute(
        "SELECT s.id, s.name, s.qualified_name, s.kind, f.rel_path, s.start_line FROM symbols s JOIN files f ON f.id = s.file_id "
        "WHERE s.repo_id = ? AND s.is_definition = 1", (repo_id,))}
    # Names people can type: no test macro bodies like TEST_F(Suite, Case).
    functions = [key for key, value in symbols.items() if value[2] in ("function", "method") and len(value[0]) > 3
                 and "(" not in value[0] and " " not in value[0]]
    calls = {}
    called = {}
    for source, target in connection.execute("SELECT src_id, dst_id FROM graph_edges WHERE repo_id = ? AND type = 'CALLS'", (repo_id,)):
        if source in symbols and target in symbols:
            calls.setdefault(source, set()).add(target)
            called.setdefault(target, set()).add(source)
    derived = {}
    for child, base in connection.execute("SELECT src_id, dst_id FROM graph_edges WHERE repo_id = ? AND type = 'INHERITS'", (repo_id,)):
        if child in symbols and base in symbols:
            derived.setdefault(base, set()).add(child)
    # Names that are unique, so a question about one has one right answer.
    counts = {}
    for value in symbols.values():
        counts[value[0]] = counts.get(value[0], 0) + 1
    unique = lambda key: counts[symbols[key][0]] == 1
    cases = []

    def add(kind, question, **expect):
        cases.append({"id": f"{kind}-{len(cases) + 1}", "kind": kind, "question": question, **expect})

    for key in rng.sample([k for k in functions if k in called and unique(k)], 8 if wording == 1 else 12):
        name = symbols[key][0]
        add("callers", rng.choice(phrases["callers"]).format(x=name), entries=["callers", "impact", "trace_back", "thread", "unused", "tests"],
            any_title=sorted({symbols[c][0] for c in called[key]}))
    for key in rng.sample([k for k in functions if k in calls and unique(k)], 6):
        name = symbols[key][0]
        add("callees", rng.choice(phrases["callees"]).format(x=name), entries=["callees", "flow", "trace"],
            any_title=sorted({symbols[c][0] for c in calls[key]}))
    for key in rng.sample([k for k in functions if unique(k)], 6):
        name, _, _, path, _ = symbols[key]
        add("code", rng.choice(phrases["code"]).format(x=name), any_path=[path])
    meaningful = [k for k in functions if unique(k) and 2 <= len(name_words(symbols[k][0])) <= 4]
    for key in rng.sample(meaningful, 10 if wording == 1 else 25):
        words = name_words(symbols[key][0])
        rng.shuffle(words)
        # Half of them in other words: a synonym, or a plural or -ing form of one word.
        # Later rounds say less: one word of three or four left out, as people do.
        if wording >= 2 and len(words) >= 3:
            words.pop(rng.randrange(len(words)))
        if rng.random() < (0.5 if wording == 1 else 0.7):
            at = rng.randrange(len(words))
            if words[at] in SWAP:
                words[at] = SWAP[words[at]]
            elif not words[at].endswith(("s", "e", "ing")):
                words[at] += rng.choice(["s", "ing"])
        add("meaning", rng.choice(phrases["meaning"]).format(w=" ".join(words)), top=5, any_title=[symbols[key][0]])
    files = sorted({value[3] for value in symbols.values()})
    by_name = {}
    for path in files:
        by_name.setdefault(Path(path).name, []).append(path)
    for path in rng.sample([p for p in files if len(by_name[Path(p).name]) == 1], 6):
        add("file", rng.choice(phrases["file"]).format(f=Path(path).name), any_path=[path])
    bases = [k for k in derived if symbols[k][2] in ("class", "struct") and unique(k)]
    for key in rng.sample(bases, min(5, len(bases))):
        add("family", rng.choice(phrases["family"]).format(x=symbols[key][0]), any_title=sorted({symbols[c][0] for c in derived[key]}))
    literals = []
    for path in rng.sample([p for p in files if p.endswith((".cpp", ".c", ".cc"))], 60):
        try:
            text = (Path(root) / path).read_text(errors="ignore")
        except OSError:
            continue
        for found in re.findall(r'"([A-Za-z][A-Za-z ,]{14,40}[A-Za-z])"', text):
            literals.append((found, path))
    for literal, path in rng.sample(literals, min(6, len(literals))):
        add("text", rng.choice(phrases["text"]).format(t=literal), any_path=[path])
    for _ in range(3):
        add("story", rng.choice(phrases["story"]).format(n=rng.randint(1000, 1999)), entries=["fetch:story"])
    for word in ("backend", "timing", "main", "master"):
        add("branch", rng.choice(phrases["branch"]).format(b=word), entries=["fetch:branch", "review"])
    for nonsense in ("zzqq wibble", "flarn the gubbins"):
        add("unknown", nonsense, understood=False)
    Path(out).write_text(json.dumps({"repository": repository, "seed": seed, "wording": wording, "cases": cases}, indent=1))
    print(f"{len(cases)} cases -> {out}")


if __name__ == "__main__":
    main()
