# Cairn — Software Design Document

**Version 0.7** · Pre-release · Windows desktop application
*Supersedes all prior documents under `docs/`.*

---

## 1. Executive Summary

### 1.1 What Cairn is

Cairn is a desktop application that lets an engineer hold a conversation with a large C++ codebase. You point it at a source tree, wait for it to read that tree once, and then ask questions in plain language — *what does this subsystem do, who calls this function, why does this class exist, how do I build this* — and receive answers grounded in the actual code, with citations back to the lines they came from. When you ask for a change rather than an explanation, Cairn drafts it and shows you a diff. It never edits a file you have not approved.

What makes Cairn unusual is not the conversation. It is that the entire conversation happens **on your machine, in a single process, with no network access of any kind**. The language model, the search index, the code graph and the user interface all live inside one executable. There is no server to install, no daemon to start, no listening port, and no account to sign in to.

### 1.2 The problem it solves

The codebases Cairn is built for share three properties, and each one rules out the obvious solution.

They are **proprietary**. The source cannot be uploaded to a hosted assistant — not to a cloud API, not to a self-hosted service reachable over a corporate network, not even to a machine in the next room. For many of Cairn's intended users this is a contractual obligation, not a preference. Any architecture with a network hop in it is disqualified before evaluation begins.

They are **large and old**. Hundreds of thousands to millions of lines of C++, accreted over years, with the original authors long gone. The knowledge a newcomer needs — which of the four `Renderer` classes is the live one, what actually happens when the pipeline flushes — is not in the comments. It is distributed across the call graph, and reconstructing it by hand takes months.

They are **C++**, which is the hardest mainstream language to analyse. A single identifier can be a macro, a template specialisation, an overload, or a symbol from a header that is only included under one build configuration. Answering "who calls this" correctly requires the compiler's own view of the translation unit, which requires a compile database that many real projects do not have.

Cairn's design is the intersection of these three constraints: an offline, single-process tool that builds a compiler-grade index where it can and a good-enough index where it cannot, and then spends its limited context window carefully.

### 1.3 Core capabilities

**Reading a repository.** Cairn walks the source tree, decides what is real source and what is generated noise, parses each translation unit, and resolves the result into a searchable symbol index and a graph of relationships — who calls whom, what inherits from what, which file includes which. It also indexes the prose: READMEs, build files, design notes, because *"how do I build this"* is answered by reading `CMakeLists.txt`, not by reading source.

**Answering questions.** A question is decomposed into subtasks, each subtask retrieves its own evidence from the index and the graph, a model answers each one against that evidence, a verifier checks the answers are actually supported by the retrieved code, and a final pass synthesises them into one response with citations.

**Proposing changes.** The model may draft an edit. It cannot apply one. A proposal is stored in the database as a diff, presented for review, and only written to disk after a human approves it — and even then only if the file on disk still matches what the proposal was drafted against.

**Explaining itself.** Every run produces a trace: which steps ran, how long each took, what the model was (path, digest, sampler settings, random seed), and why the answer was degraded if it was. A command exists that prints the exact bytes the model will be shown before it is shown them.

### 1.4 What Cairn deliberately is not

An earlier version of this system was a client-server application: a web service on loopback, an HTTP client, and a separate model runner. All of it was removed. The reasoning is worth stating because it explains most of the architecture that follows: **a loopback socket is still a socket.** It can be bound to the wrong interface by a configuration mistake, it can be scanned, it appears in a security review as a network service, and it requires the user to trust that a second process is doing what it claims. Collapsing everything into one process replaced a promise with a property.

Cairn is also not an IDE, not a build system, not a static analyser in the lint sense, and not a code generator. It reads, explains, and proposes.

---

## 2. System Architecture & Visual Diagrams

### 2.1 Architectural drivers

Five forces shaped this design. Everything in the rest of this document is downstream of one of them.

| Driver | Consequence |
|---|---|
| **Nothing may leave the machine** | Single process, no sockets, in-process model, a build gate that fails on a network import, telemetry explicitly disabled at startup. |
| **The machine may be modest** | CPU-only inference is the default. Context is a scarce, budgeted resource. The expensive reasoning topology is a setting, not a hard-coded choice, so a slow machine can fall back. |
| **C++ resists analysis** | Two parser backends behind one interface, chosen per file. Graph edges carry confidence scores rather than pretending to certainty. |
| **The model must never be trusted with the filesystem** | One component writes to the source tree. Every path is re-validated at the point of use. The file index acts as an allowlist of what is even readable. |
| **The user must be able to audit an answer** | Fixed workflow topology, so control flow is replayable. Model provenance stored with every trace. Citations on every answer. |

### 2.2 Architectural style

Cairn is a **layered monolith with an embedded language runtime**. Two distinct things are stacked inside one operating-system process:

- a **native front end** in C++ that owns the window, the event loop and the GPU, and
- an **embedded CPython interpreter** that owns all application logic, the model, and the database.

They communicate through one narrow, asynchronous boundary. Below that boundary, the Python side is a conventional layered architecture with strict downward dependency: presentation depends on application services, which depend on domain capabilities, which depend on persistence, which depends on a shared domain vocabulary that depends on nothing.

Three properties are enforced rather than merely intended, each checked by the build gate:

1. **Dependencies point down, never up.** No lower layer imports a higher one.
2. **The shared vocabulary is a leaf.** The domain layer imports nothing from the rest of the system, which is what makes it safe for every other layer to depend on it.
3. **The persistence layer is the only place SQL is written.** Nothing above it constructs a query.

### 2.3 System context

The outermost view: who uses Cairn, and what it touches.

```mermaid
graph TB
    ENG(["Engineer"])
    subgraph HOST["The engineer's Windows workstation"]
        APP["<b>Cairn</b><br/>one process<br/>interface, logic, model, database"]
        REPO[("Source repository<br/><i>read freely</i><br/><i>written only on approval</i>")]
        DATA[("Application data<br/>index, conversations,<br/>proposals, backups")]
        MODEL[("Approved model file<br/>digest checked before load")]
    end
    NET(["Any network"])

    ENG -->|"asks questions,<br/>approves changes"| APP
    APP -->|"reads"| REPO
    APP -.->|"writes only after<br/>explicit approval"| REPO
    APP <-->|"reads and writes"| DATA
    APP -->|"loads once"| MODEL
    APP -. "no connection exists" .-> NET

    classDef no fill:#F6E9E6,stroke:#93463A,stroke-width:1px,color:#5A2B23
    classDef app fill:#DDE9E5,stroke:#2C6E5F,stroke-width:2px,color:#12332C
    class NET no
    class APP app
```

The dotted line to the network is the architecture's headline claim. It is not a firewall rule or a deployment convention — there is no code in the system capable of opening a connection, and a build gate refuses to package a version that has grown one.

### 2.4 The six blocks

Inside the process, responsibility divides into six blocks. This is the level at which the system is best understood, and each block is expanded in its own diagram below.

```mermaid
graph TB
    A["<b>A · Presentation</b><br/>window, panels, graph view<br/><i>C++ and Dear ImGui</i>"]
    B["<b>B · Application Core</b><br/>the single facade every<br/>front end talks to"]
    C["<b>C · Reasoning</b><br/>plans, delegates, verifies,<br/>synthesises an answer"]
    D["<b>D · Knowledge</b><br/>reads the repository and<br/>answers 'what is relevant'"]
    E["<b>E · Inference</b><br/>the language model,<br/>owned by one thread"]
    F["<b>F · Persistence</b><br/>one database file holds<br/>everything Cairn knows"]
    G[("Repository")]

    A -->|"asynchronous<br/>job queue"| B
    B --> C
    C -->|"asks for evidence"| D
    C -->|"asks for text"| E
    D --> F
    C --> F
    B --> F
    D -->|"reads source"| G

    classDef blk fill:#EDF3F0,stroke:#2C6E5F,color:#12332C
    class A,B,C,D,E,F blk
```

| Block | Holds | Answers the question |
|---|---|---|
| **A · Presentation** | Window, dockable panels, diff review, interactive graph view | *What does the user see and do?* |
| **B · Application Core** | The facade, dependency wiring, use-case services | *What can this application be asked to do?* |
| **C · Reasoning** | The agent workflow, its nodes, its tools | *How is a question turned into an answer?* |
| **D · Knowledge** | Scanning, parsing, resolution, the code graph, retrieval | *What does this codebase contain, and what part of it matters right now?* |
| **E · Inference** | Model loading, integrity checking, generation, tokenisation | *How is text produced, safely and one call at a time?* |
| **F · Persistence** | Schema, migrations, repositories, full-text search | *Where does everything live?* |

### 2.5 Blocks A and B — the front end and the boundary it talks across

```mermaid
graph LR
    subgraph NATIVE["A · Native front end"]
        LOOP["Window and frame loop"]
        PANELS["Panels<br/>chat, source tree, diff review,<br/>graph, traces, settings"]
        VIEW["Graph view<br/>interactive neighbourhood"]
        LOOP --> PANELS --> VIEW
    end

    subgraph BRIDGE["The boundary"]
        QUEUE["Job queue<br/><i>the UI thread never blocks</i>"]
        WORKER["Worker thread<br/><i>holds the interpreter lock<br/>for one job at a time</i>"]
        EVENTS["Event buffer<br/><i>drained once per frame</i>"]
        QUEUE --> WORKER --> EVENTS
    end

    subgraph CORE["B · Application core"]
        FACADE["Application facade<br/><i>the only entry point</i>"]
        WIRING["Dependency container<br/><i>builds everything, lazily</i>"]
        CASES["Use cases<br/>repositories, indexing, chat"]
        FACADE --> CASES
        WIRING -.->|"constructs"| CASES
    end

    PANELS -->|"submit request"| QUEUE
    EVENTS -->|"tokens, stages, results"| PANELS
    WORKER <-->|"one module,<br/>nine exported names"| FACADE

    classDef b fill:#EDF3F0,stroke:#2C6E5F,color:#12332C
    class QUEUE,WORKER,EVENTS b
```

**The design problem this solves.** Embedding an interpreter inside a real-time render loop is a trap. The interpreter has a global lock, and a language model can hold it for minutes. If the front end called into Python directly, every answer would freeze the window.

**The solution.** The front end never calls Python. It *posts a request* onto a queue and returns to drawing the next frame immediately. A single dedicated worker thread picks the request up, acquires the interpreter lock, runs it to completion, converts the result to JSON, and appends an event to a buffer. Once per frame the interface drains that buffer and updates what it draws. Streaming answers use the same channel in reverse: as the model produces each token, an event is appended, and the next frame shows it.

The consequence is that the interface stays at full frame rate during a five-minute answer, and the number of moving parts is one queue, one thread and one buffer — small enough to reason about completely.

**Why the boundary is so narrow.** The C++ side knows the name of exactly one Python module and the nine names it exports. It never imports application code directly. This means the entire Python architecture can be reorganised without touching a line of C++, and the coupling between the two languages is small enough to review in a single sitting. It has already been proved once: the removal of the client-server layer rewrote most of the Python side, and the front end did not notice.

**The facade.** Behind the boundary sits one object that represents everything the application can do — open a repository, index it, search it, ask it a question, review a proposal, read a trace. The command-line interface uses the same object with no adaptation layer, which is why the two interfaces cannot drift apart in behaviour: there is only one implementation of each operation.

**The container.** Every dependency is constructed lazily by a single wiring object. The practical benefit is startup time — the model, which takes seconds to load and gigabytes of memory, is not touched until something actually needs to generate text. The architectural benefit is that there is exactly one place to look to understand how the system is assembled.

### 2.6 Block D — Knowledge: from a source tree to something answerable

```mermaid
graph LR
    REPO[("Source tree")] --> SCAN["<b>Scan</b><br/>what is real source,<br/>what is generated noise"]
    SCAN --> PARSE["<b>Parse</b><br/>compiler-exact where possible,<br/>grammar-based everywhere else"]
    PARSE --> RESOLVE["<b>Resolve</b><br/>turn names into<br/>relationships"]
    RESOLVE --> SYM[("Symbol index")]
    RESOLVE --> GRAPH[("Relationship graph<br/><i>each edge scored</i>")]
    SCAN --> DOCS["<b>Documents</b><br/>READMEs, build files"]
    DOCS --> DIDX[("Document index")]

    SYM --> SEARCH["<b>Search</b><br/>full-text plus<br/>symbol relevance"]
    GRAPH --> EXPAND["<b>Expand</b><br/>one hop through<br/>confident edges"]
    DIDX --> SEARCH
    SEARCH --> BUILD["<b>Assemble context</b><br/>prune, deduplicate,<br/>fit the budget"]
    EXPAND --> BUILD
    BUILD --> OUT["Context bundle<br/><i>with citations</i>"]

    classDef st fill:#EDF3F0,stroke:#2C6E5F,color:#12332C
    class SCAN,PARSE,RESOLVE,DOCS,SEARCH,EXPAND,BUILD st
```

This block contains most of the system's intellectual difficulty, and it divides cleanly into two halves that run at different times.

The **left half runs once per repository**, when you index it. Its job is to convert a directory of text files into two durable structures: an index of every symbol, and a graph of how those symbols relate. This is slow — minutes on a large tree — and it is incremental thereafter, redoing only files whose contents have changed.

The **right half runs on every question**, in milliseconds. Its job is the opposite: given a question and a very small context window, decide which few hundred lines of a million-line codebase the model should be allowed to see. This is the single most consequential piece of engineering in the product, and Section 3.4 describes it in detail.

### 2.7 Block C — Reasoning: how a question becomes an answer

```mermaid
graph TB
    Q(["Question"]) --> SUP["<b>Plan</b><br/>break the question into<br/>a few focused subtasks"]
    SUP --> PRUNE["<b>Narrow</b><br/>cut retrieved code down to<br/>what each subtask needs"]
    PRUNE --> WORK["<b>Work</b><br/>answer one subtask against<br/>its own evidence"]
    WORK --> VER{"<b>Verify</b><br/>is this answer actually<br/>supported by the code<br/>that was retrieved?"}
    VER -->|"not supported,<br/>fetch more evidence"| PRUNE
    VER -->|"supported"| SYN["<b>Synthesise</b><br/>merge subtask answers<br/>into one response"]
    SYN --> INT{"was this a request<br/>to change code?"}
    INT -->|"no"| ANS(["Answer with citations"])
    INT -->|"yes"| PROP["<b>Draft a change</b><br/>write it to the database,<br/>never to disk"]
    PROP --> WAIT["<b>Stop and wait</b><br/>the workflow suspends here"]
    WAIT --> HUMAN(["Human decision"])

    classDef n fill:#EDF3F0,stroke:#2C6E5F,color:#12332C
    classDef gate fill:#F6F1E4,stroke:#9C7522,color:#4A3810
    classDef stop fill:#F6E9E6,stroke:#93463A,color:#5A2B23
    class SUP,PRUNE,WORK,SYN,PROP n
    class VER,INT gate
    class WAIT stop
```

**The invariant that governs this entire block:** *the model chooses what to say, never what happens next.* Every arrow in the diagram is a fixed edge or a small, explicit conditional evaluated in ordinary code. The model can produce an intent label and text. It cannot choose a branch, cannot decide to loop again, and cannot invoke a tool the workflow did not offer it.

Two things follow. A run is replayable: given the same inputs and the same seed, the same path is taken, which is what makes the traces meaningful. And the approval step has exactly one predecessor, so the question *"how did this change get proposed?"* has one auditable answer rather than an emergent one.

**Why a verifier exists.** A model given retrieved code will sometimes answer from memory rather than from the retrieval — describing a plausible generic implementation instead of the one in front of it. The verifier compares the answer against the text that was actually supplied and can send the workflow back for more evidence. The number of such rounds is bounded by configuration, because on a CPU-only machine each round costs real minutes. Setting it to zero restores single-shot behaviour.

**Why the workflow suspends rather than asks.** When a change is proposed, the workflow does not prompt and block. It *checkpoints its entire state to disk and stops.* The user can close the application, reopen it a week later, and find the proposal still waiting with its retrieval context intact. Choosing "revise" then costs one more generation rather than a complete re-run, because the evidence is still there.

### 2.8 Blocks E and F — Inference and Persistence

```mermaid
graph TB
    subgraph INF["E · Inference"]
        REQ["Requests from anywhere<br/>in the application"]
        OWNER["<b>One owning thread</b><br/>every request is queued<br/>and served in order"]
        MODEL["The loaded model"]
        CHECK["<b>Integrity check</b><br/>hash the file, compare<br/>against the approved list"]
        REQ --> OWNER --> MODEL
        CHECK -->|"gate before first load"| MODEL
    end

    subgraph PER["F · Persistence"]
        DAO["Repositories<br/><i>one per subject area</i>"]
        DB["<b>One database file</b><br/>write-ahead logging,<br/>one connection per thread"]
        MIG["Forward-only migrations"]
        FTS["Full-text index"]
        DAO --> DB
        MIG --> DB
        FTS --> DAO
    end

    OWNER -.->|"token counts come from the<br/>real tokeniser, never an estimate"| DAO

    classDef n fill:#EDF3F0,stroke:#2C6E5F,color:#12332C
    class OWNER,DB,CHECK n
```

**Inference.** A llama.cpp context is not thread-safe, and several threads in the application would like to use it. Rather than sprinkle locks, the design gives the context a single owning thread and makes every other thread submit work to it as a queued request. Loading, generating, streaming and tokenising all travel the same path. Cancellation is cooperative: a flag is checked between sampling steps, so a stopped run stops rather than being orphaned.

Before the model is loaded at all, its file is hashed and checked against a list of approved names and digests. This is how an air-gapped deployment guarantees that the binary blob doing the reasoning is the one that was reviewed. Section 5 notes an important gap in how this default behaves.

**Persistence.** Everything Cairn knows lives in one file: source metadata, symbols, the relationship graph, documents, conversations, proposals and traces. There is no second datastore and no separate graph database.

That last choice deserves its rationale, because a graph database is the textbook answer for a call graph. Three things argued against it. A second datastore means a second engine to package, audit and back up — in a product whose entire premise is auditability, that doubles the surface a reviewer must trust. Cairn's traversals are shallow: one hop from a seed symbol, occasionally two. And keeping the graph beside the symbols means a query can join relationships against file metadata and full-text hits in one statement rather than federating across two engines. The cost is hand-written traversal SQL, which is a cost paid once by the authors rather than continuously by the operator.

### 2.9 Runtime behaviour: indexing a repository

```mermaid
sequenceDiagram
    autonumber
    actor U as Engineer
    participant UI as Front end
    participant IX as Indexing use case
    participant SC as Scanner
    participant PR as Parsers
    participant RS as Resolver
    participant DB as Database

    U->>UI: point at a source tree
    UI->>IX: index this repository
    IX->>SC: walk the tree
    SC->>SC: apply ignore rules,<br/>hash every file,<br/>detect language
    SC-->>IX: file inventory
    IX->>DB: store inventory, forget files that vanished
    Note over IX: prose and build files are separated here, once,<br/>rather than filtered at every later stage

    IX->>DB: which files changed since last time?
    DB-->>IX: only these need parsing
    IX->>PR: parse the changed files
    PR->>PR: compile database present?<br/>use the compiler.<br/>otherwise use the grammar
    PR-->>IX: intermediate representation
    IX->>DB: store symbols, replacing per file

    IX->>DB: reload stored representation<br/>for files that did not change
    Note over IX,RS: resolution needs the whole program,<br/>even on an incremental run
    IX->>RS: resolve names into relationships
    RS-->>IX: nodes and scored edges
    IX->>DB: write the graph
    Note over IX: if this fails, indexing still succeeds.<br/>the graph is an enhancement, not a prerequisite

    IX->>DB: refresh the repository profile
    IX-->>UI: per-stage timings and counts
    UI-->>U: ready to answer questions
```

The two annotations are the design content. **Separating prose from source once, early**, means no later stage needs its own exclusion rule — a README has no translation unit, no symbols the resolver understands and no place in the graph, so it leaves the pipeline at the first junction. And **treating the graph as optional** means a resolution failure on one pathological file degrades the product to symbol search rather than failing the index outright.

### 2.10 Runtime behaviour: answering a question

```mermaid
sequenceDiagram
    autonumber
    actor U as Engineer
    participant UI as Front end
    participant CH as Chat use case
    participant AG as Reasoning workflow
    participant KN as Knowledge
    participant LM as Model
    participant DB as Database

    U->>UI: types a question
    UI->>UI: post job, keep drawing frames
    UI->>CH: ask
    CH->>DB: record the question first
    Note over CH: so a crash mid-answer still leaves<br/>the question in the transcript
    CH->>AG: run, on a thread of its own

    AG->>AG: plan a few subtasks
    loop for each subtask
        AG->>KN: find evidence for this subtask
        KN->>DB: full-text and symbol search
        DB-->>KN: candidate symbols
        KN->>DB: one hop through confident edges
        DB-->>KN: related definitions and callers
        KN->>KN: prune, deduplicate,<br/>trim to the token budget
        KN-->>AG: evidence with citations
        AG->>LM: answer this subtask
        LM-->>AG: draft
        AG->>AG: is the draft supported<br/>by the evidence?
        opt not supported, rounds remaining
            AG->>KN: fetch more evidence
        end
    end
    AG->>LM: synthesise the subtask answers
    LM-->>AG: final response

    loop as text is produced
        AG-->>UI: stage and token events
        UI-->>U: renders progressively
    end

    AG->>DB: store the answer and the trace
    AG->>DB: discard the suspended state
    Note over AG,DB: the run completes itself before telling anyone.<br/>close the window mid-answer and it still lands
    AG-->>UI: answer, citations, trace reference
    UI-->>U: final answer
```

The ordering in the last annotation is a deliberate durability property. The workflow finishes its own bookkeeping — saving the answer, closing the trace, discarding checkpointed state — *before* it emits the event that says it is done. Nothing that gets persisted depends on someone still watching.

### 2.11 Runtime behaviour: proposing a change

```mermaid
stateDiagram-v2
    [*] --> Drafted: model writes a proposal<br/>into the database
    Drafted --> Revised: human asks for changes
    Revised --> Drafted: redrafted using the same<br/>retrieved evidence
    Drafted --> Rejected: human declines
    Drafted --> Approved: human approves
    Approved --> Stale: the file on disk changed<br/>since this was drafted
    Approved --> Applied: originals backed up,<br/>then written
    Applied --> Reverted: restored from backup
    Stale --> [*]: must be redrafted<br/>against the current file
    Rejected --> [*]
    Reverted --> [*]
```

Three guarantees are encoded here. A proposal cannot reach *Applied* without passing through *Approved*, and approval only comes from a human. A proposal drafted against a file someone has since edited becomes *Stale* rather than silently overwriting that person's work. And every applied file is copied to a timestamped backup before it is written, so *Reverted* is always reachable — the user does not have to have committed to version control first.

### 2.12 Design decisions and their trade-offs

Each decision below has a conventional alternative that was considered and rejected. The rationale is what a new maintainer most needs.

| # | Decision | Chosen because | Cost accepted |
|---|---|---|---|
| **D1** | Everything in one process, no loopback service | A loopback socket is still a socket: it can be misbound, scanned, and must be explained in every security review. Collapsing to one process turns a promise into a property. | The interface and the application core ship together. A crash in either takes both down. |
| **D2** | Embed CPython in a C++ host rather than write the interface in Python | Native Win32 and Direct3D give a responsive, dockable interface and a single distributable executable, with no Python GUI toolkit to package. | Two languages, two build systems, and a boundary that must be kept narrow by discipline. |
| **D3** | Asynchronous job queue at the language boundary | The interpreter lock and a real-time frame loop are fundamentally incompatible. Queuing decouples them completely. | Every operation is asynchronous even when it would be instant, so the interface is written in terms of pending requests. |
| **D4** | Two parser backends chosen per file | Compiler-exact parsing is only possible where a compile database exists, which on real projects is often only part of the tree. Refusing to work without one would exclude most target codebases. | Symbol quality is not uniform across a repository, and the code must reason about which backend produced what. |
| **D5** | Confidence scores on graph edges, with a threshold | Grammar-based resolution of C++ calls is heuristic. Presenting a guess with the same authority as a compiler-resolved fact would make the whole graph untrustworthy. | A tunable threshold is another thing to explain, and edges below it are invisible by default. |
| **D6** | The graph lives in the same database file | One artefact to package, audit, back up and purge. Traversals are shallow. Relationships can be joined against metadata and search hits in one query. | Traversal SQL is written by hand rather than expressed in a graph query language. |
| **D7** | Fixed workflow topology, model chooses content only | Makes runs replayable, makes traces meaningful, and gives the approval step exactly one predecessor to audit. | Less adaptive than a model-driven agent. Genuinely novel question shapes are handled by the fixed path or not at all. |
| **D8** | One thread owns the model context | Inference contexts are not thread-safe. Serialising through one owner is simpler and more auditable than fine-grained locking. | No concurrent inference, so a long answer blocks a short one behind it. |
| **D9** | Proposals live in the database, never on disk until approved | Makes "the model cannot silently modify source" a structural property of a single component rather than a convention spread across the codebase. | Storing original file content to render a diff is itself retained data, which the privacy settings then have to account for. |
| **D10** | Hard token budget enforced with the real tokeniser | A character-count estimate is wrong by enough to overflow a small context window, and the failure mode is a truncated prompt producing a confidently wrong answer. | Budgeting requires a call into the model, so it cannot happen before the model is loaded. |
| **D11** | Compiler bindings are a required dependency, not an optional extra | The default configuration uses the compiler-exact backend, so making its dependency optional meant the default install was broken for anyone whose project had a compile database. | About twenty megabytes of download that a grammar-only user does not strictly need. |
| **D12** | The tracing-capable framework dependency is excluded | The obvious library in this space ships a hosted tracing client. The dependency tree of a tool whose premise is that nothing leaves the machine should not contain something whose purpose is to send data off it. | A small amount of functionality is reimplemented rather than imported. |

### 2.13 Cross-cutting concerns

**Concurrency.** Four kinds of thread exist and their relationships are fixed. The interface thread draws and never blocks. One bridge worker executes application requests in order. One model owner serves all inference. Indexing uses a short-lived pool for parsing, which is the only genuinely parallel work in the system. Database access is safe across all of them because each thread gets its own connection and the database runs in write-ahead-logging mode, allowing the indexer to write while a query reads.

**Configuration.** Settings are typed and validated, layered as environment variables over a local file over defaults. Every default is the conservative option, and the settings that trade quality against latency are exposed deliberately, so that someone with a slow machine can make that trade without editing code.

**Errors.** The system defines its own vocabulary of expected failures — *path escapes the repository*, *approval required*, *proposal is stale*, *model unavailable* — each mapped to a category. This is why the same failure reads identically in the interface, the command line and the logs: the meaning is defined once, in the domain, rather than reinvented at each boundary.

**Observability.** Every run records its stages, their timings, its degradations and the exact identity of the model that produced it. Per-stage timings in the indexer exist because a scale run once spent almost all its time in a single accidentally quadratic helper, and nothing in the logs would have revealed it.

**Degradation.** The system is designed to lose capability rather than fail. No graph means relationship questions stop working but search, retrieval and chat continue. A document-indexing failure is logged and ignored — an index should never fail over a README. A file that cannot be decoded in any known encoding is decoded with replacement characters rather than rejected.

---

## 3. Core Components & Module Breakdown

Each subsystem is described in terms of the responsibility it carries, the design tension it resolves, and how it collaborates with its neighbours.

### 3.1 The front end and the language boundary

**Responsibility.** Present the application, and get work across the boundary into Python without ever stalling the frame loop.

The front end is a native Windows application built on an immediate-mode interface toolkit, rendering through Direct3D. Immediate-mode is an unusual choice for a document-heavy application — it redraws everything every frame rather than retaining a widget tree — but it suits this product: the panels are dense, data-driven and constantly changing, and there is no retained state to keep synchronised with the model underneath.

The interface is organised as dockable panels — conversation, source tree, code viewer, diff review, relationship graph, run traces, settings — which the user arranges and which persist between sessions. The relationship graph panel is the one genuinely novel piece of interface: it renders the neighbourhood around a symbol as an interactive picture rather than a list, which is how a reader actually forms a mental model of an unfamiliar subsystem.

**The boundary itself** is the most carefully designed part of the native side, and Section 2.5 describes its mechanism. What matters architecturally is its *narrowness*: the C++ side is aware of one Python module and the small set of names it exports. It constructs request objects, receives JSON, and knows nothing else about the application.

The panel component is also written to be **host-agnostic**. It creates no window, loads no font, touches no graphics device and runs no frame loop of its own — it assumes only that an interface context is current and that it is being called between the frame's begin and end. Section 7 describes what this makes possible.

**Known tension.** The panel implementation has accumulated into a single very large translation unit holding every panel. It works, but it is the largest file in the project by a wide margin, it dominates rebuild time, and it is where two people editing the interface will collide. Splitting it per panel is the clearest structural improvement available on the native side.

### 3.2 The application core

**Responsibility.** Be the one place that defines what the application can do.

A single facade object exposes every operation: open and list repositories, start and monitor indexing, search, read files and outlines, run relationship queries, manage conversations, ask and resume, review and decide proposals, read traces, inspect the repository profile, and purge retained data. The graphical front end and the command-line tool both drive this same object, with no adapter between them.

This is the reason the two interfaces cannot diverge. There is no "command-line implementation" of asking a question and a separate "graphical implementation" — there is one implementation and two things that call it. A behaviour fixed for one is fixed for both, and the command line doubles as an integration test surface for the interface.

Beneath the facade, three use-case services own the operations complex enough to have their own lifecycle: repositories, indexing, and chat. The chat service is the most substantial, because it owns something subtle — the identity and lifetime of a suspended workflow. Each conversation maps to exactly one workflow thread, which is what makes a suspended change proposal belong unambiguously to the conversation that produced it, and what makes resuming it a matter of naming that thread again.

The chat service also computes how many steps a run is allowed to take, deriving the number from the settings that determine the workflow's shape. The alternative — a fixed limit — meant that a user who legitimately increased the amount of evidence-gathering would see their run terminate mid-answer with an internal error. Deriving the bound from the configuration that produces it removes an entire category of confusing failure.

**Assembly** is handled by one container that constructs every component lazily. Its practical value is startup latency, since the model is not loaded until something needs text. Its architectural value is that the entire object graph is described in one file.

**Known tension.** Many of the container's providers are untyped, which disables static checking at exactly the point where components are wired together. A mismatch there becomes a runtime error rather than a build error. Restoring types here is a contained, high-value change.

### 3.3 Ingestion — turning a source tree into knowledge

**Responsibility.** Read a repository once, thoroughly, and produce durable structures that everything else queries.

Ingestion runs as an ordered pipeline, and each stage exists because of a specific problem with real C++ repositories.

**Deciding what to read** is not trivial. A large C++ tree is full of things that look like source but are not: protobuf and gRPC output, generated meta-object and interface files, lexer and parser output, vendored third-party trees, and build directories from four different build systems. Indexing them pollutes search results with code no human wrote or maintains. Cairn excludes them by directory *and* by filename pattern, because generated files habitually sit in the same directory as the real code beside them.

**Deciding what is source at all** produces the pipeline's first fork. Prose and build files — READMEs, design notes, build scripts, project files — are separated out immediately and indexed as documents rather than parsed as code. This is not a technicality. Questions like *how do I build this* or *what are the prerequisites* are answered by reading those files, and treating them as configuration rather than as readable content would make an entire category of question unanswerable.

**Parsing** uses whichever backend the file supports. Where the project provides a compile database, Cairn parses through the actual compiler front end and gets the compiler's own answer about what an identifier means. Where it does not, a grammar-based parser produces a structurally correct but semantically shallower result. The default is to use both — exact where possible, approximate elsewhere — because insisting on the compiler would exclude most real projects and using only the grammar would waste the precision available in the projects that do provide one.

**Resolution** is where the difficulty concentrates, and it is the largest single component in the system. Parsing tells you a file contains a call to something named `flush`. Resolution decides *which* `flush` — across overloads, namespaces, inheritance, and headers included under different configurations — and turns that decision into a graph edge carrying a confidence score. Resolution needs a whole-program view, which is why an incremental index reloads the stored representation of unchanged files before running: parsing may be incremental, but resolution never can be.

**Incrementality** is driven by content hashing. Files whose contents are unchanged are not reparsed. Files that have disappeared are removed from the index. This is what makes the second and subsequent indexes of a large tree fast enough to run routinely.

**Profiling** finishes the pipeline by inferring the repository's own shape — its build system, its entry points, its conventions — so that a question about the codebase as a whole has something to answer from besides a pile of individual symbols.

### 3.4 Retrieval — the context economy

**Responsibility.** Decide, in milliseconds, which fraction of a million-line codebase the model is allowed to see.

This is the component that most determines whether answers are good, and it is best understood as an economics problem. The model's attention is a fixed, small budget — a few thousand tokens. The codebase is several orders of magnitude larger. Every line spent on code that turns out to be irrelevant is a line unavailable to the code that mattered.

Retrieval spends that budget in four moves.

**Seeding.** A full-text search over symbols and documents produces candidates, ranked by a relevance function that weighs exact name matches above prefix matches above substring matches, and weighs symbol kind — a class definition usually matters more than a forward declaration. This is deliberately lexical and deliberately cheap. It is a first pass whose job is to be roughly right, fast.

**Expansion.** The seeds are then expanded one hop through the relationship graph, above the confidence threshold. This is what separates Cairn from grep. Asked about a function, it retrieves not only that function but its callers and the definitions it depends on — which is what a human reader would go and look at next, and usually where the answer actually lives.

**Pruning.** Retrieved regions are cut down to what the question needs. A question about build steps should be answered from build files and prose, not from a header that happens to mention the word "build". A question about one method of a large class does not need the whole class.

**Assembly.** Finally the surviving fragments are shaped into something a model can read. Fragments are symbol-shaped rather than fixed-size: a function plus a few lines of surrounding context, because that is what a reader needs and it is also what fits a small window without wasting it on half a class. Context padding stops at the boundary of an adjacent symbol, so a fragment never bleeds into an unrelated neighbour. Overlapping fragments are merged and nested ones absorbed. Very large functions are truncated with a visible marker rather than being allowed to consume the entire budget silently. And the total is measured with the model's own tokeniser — never a character-count estimate, because being wrong there overflows the window and produces a truncated prompt and a confidently wrong answer.

What comes out is a bundle of fragments and relationship facts, each carrying a citation back to the file and lines it came from. The command that prints this bundle before it is sent is the single most useful debugging tool in the product: when an answer is wrong, the question is almost always *what did the model actually see*, and this answers it exactly.

### 3.5 The code graph

**Responsibility.** Answer questions about relationships rather than about text.

The graph holds files, classes and functions as nodes, and calls, inheritance and inclusion as edges. It is what makes *who calls this*, *what would this change break*, and *show me the neighbourhood* answerable at all.

Its defining design property is that **edges are scored rather than asserted**. An edge resolved by the compiler is near-certain. One inferred by a grammar-based parser from a name match is a good guess. Recording both at the same authority would poison the whole structure — a single wrong call edge in an impact analysis sends a reader down a path that does not exist. Instead, confidence is stored per edge and queries apply a floor, tunable per query at the command line. Callers can raise it when they want only what the compiler proved, or lower it when they would rather see possibilities.

The graph is stored alongside everything else for the reasons set out in Section 2.8. It is also treated as an *enhancement*: if writing it fails, indexing still succeeds and the product degrades to symbol search rather than failing outright.

### 3.6 Reasoning

**Responsibility.** Convert a question into a grounded answer, along a path that can be audited afterwards.

The workflow is described in Section 2.7 and its governing invariant — the model chooses content, never control flow — is the most important architectural statement in the system.

**Delegation exists because context is scarce.** A single question like *how does the render pipeline handle device loss* is really several questions, each needing different evidence. Answering it as one prompt means retrieving evidence for all of them at once and blowing the budget. Decomposing it means each subtask retrieves only what it needs, gets a full share of the window, and is checked independently. The cost is more model calls, which on a CPU-only machine is the dominant cost in the system — which is precisely why the number of subtasks, correction attempts and evidence rounds are all bounded and configurable, and why the whole topology can be switched off in favour of a simpler single-pass workflow when a machine cannot afford it.

**Tools are how the workflow reads the repository**, and they are also a security boundary. The workflow can list files, read a range of a file, get a file's outline, search, and query relationships. Two constraints apply to all of them. Every path is re-validated against the repository root at the moment of use, because the path argument originates from the model. And reads are restricted to files that are already in the index — the index acts as an allowlist, so no amount of persuasion gets the tool to open something outside the repository that was never scanned. The outline tool exists specifically so the workflow can decide what is worth reading before spending budget reading it.

**Historical note for maintainers.** An earlier, simpler linear workflow has been superseded by the delegating one. Its entry point is still present as a compatibility shim that forwards to the current implementation, and the file still carries the old workflow's diagram in its documentation. It reads like live code and is not. Removing it, or clearly marking it, would save the next reader an hour.

### 3.7 Change control

**Responsibility.** Make "the model cannot silently modify your source" a structural fact rather than a promise.

The subsystem is deliberately split so that the ability to *draft* and the ability to *write* live in different components. Drafting reads files and writes to the database. Applying is the only code in the entire system that writes to the user's source tree, and every guard lives inside it, so the guarantee can be verified by reading one file rather than by auditing a convention spread across a codebase.

**Reading the model's output** is itself a safety problem. When a change spans several files — which in C++ is the normal case, since adding a method to an implementation without declaring it in the header produces something that does not compile — the model must label each block with the file it belongs to. Unlabelled blocks are rejected rather than guessed at, because guessing which file the model meant is exactly how the wrong file gets overwritten.

**Multi-file changes are atomic.** A header and its implementation are one proposal, reviewed and applied together, because applying half of such a pair leaves the tree not merely wrong but unbuildable. Any file whose content the model returned unchanged is dropped from the proposal, so applying it does not touch a file's timestamp for no reason and force the next incremental index to reparse it.

**Three guards run at apply time.** The proposal must be in an approved state, so no path through the workflow reaches disk without a recorded human decision. Each target file is re-hashed and compared against what the proposal was drafted from, so a file someone else edited in the meantime is refused rather than overwritten. And every file about to be modified is first copied into a timestamped backup that mirrors the repository's directory structure — mirrored rather than flattened, because two files named `util.cpp` in different directories are one proposal away from each other in any real tree, and a flat backup would keep only the second and restore both to it.

Files are written as raw bytes so a Windows tree's line endings survive verbatim. Rewriting them would turn a three-line change into a whole-file diff in the user's next commit.

### 3.8 Inference

**Responsibility.** Produce text, one call at a time, from a model whose identity has been verified.

The design is covered in Section 2.8. Two properties are worth restating: a single thread owns the context, so a non-thread-safe library is used correctly by construction rather than by discipline; and the model file is hashed and matched against an approved list before loading, which is how an air-gapped deployment knows the weights doing the reasoning are the weights that were reviewed.

The backend also serves as the system's tokeniser. This is not incidental — it is what allows the retrieval budget to be exact rather than estimated.

Every run records the model's path, digest, context size, seed and sampler settings alongside its trace. Two answers that differ can therefore be compared with certainty about whether the model or the retrieval was responsible.

### 3.9 Persistence

**Responsibility.** Hold everything, in one place, with a schema that can evolve.

Access is organised as repositories, one per subject area — files, symbols, references, documents, conversations, proposals, index runs, configuration, traces, repository records and profiles. Each owns its own tables and writes its own parameterised SQL. This is deliberately not an object-relational mapper. The queries here are shaped by what retrieval needs — full-text matching, relationship traversal, ranked joins — and expressing those through a general-purpose abstraction would obscure them without simplifying them.

The schema evolves through forward-only migrations applied in order at startup. The workflow's own suspended-state storage is kept in a *separate* file, so that a third-party library's schema evolution never becomes entangled with Cairn's own.

Connections are per-thread and the database runs in write-ahead-logging mode, which is what allows an indexing run to write while a query reads — the only real concurrency the system has. Writes go through an immediate-mode transaction with explicit rollback, so a failed multi-table write leaves nothing partial behind.

### 3.10 The supporting layers

**The domain vocabulary** is a set of immutable descriptions — a repository, a source file, a symbol, a conversation, a message, a pinned file, an index run, a change proposal — together with distinct identifier types and the intermediate representation the parsers emit. It imports nothing from the rest of the system, and that fact is what makes it safe for every other layer to depend on it. It is the shared language in which the layers talk to each other.

**Configuration** is typed and validated at startup, layered as environment over file over defaults. It also does one thing on the way up that is worth noting: it explicitly disables every telemetry and tracing switch its dependencies recognise. None are on by default and the main offender is not installed at all — but in a product whose entire premise is that proprietary code stays on the machine, "off by default" is worth converting into "off, explicitly, at startup".

**The error vocabulary** names the failures the system expects to encounter and maps them to categories. Because it is transport-neutral, the same failure reads the same way in the interface, on the command line and in a log.

**Observability** records what happened. Step names, timings and errors are always kept, because that is what the run inspector actually needs. The payloads of those steps — which contain excerpts of source code — are *not* stored by default, and turning them on is a conscious retention decision the user makes.

**The command line** exposes the same facade as the interface: check the installation, index a repository, ask a question, print the retrieved context, propose a change, query call hierarchies and references, show the repository profile, and purge retained data. It is a first-class interface rather than a debugging afterthought, and it is what makes the system scriptable in environments where a window is inconvenient.

---

## 4. Requirements & Dependencies

### 4.1 System requirements

| Item | Requirement | Notes |
|---|---|---|
| **Python** | 3.11 or later | 3.12 validated. The portable build ships an embeddable 3.12 runtime. |
| **Operating system — interface** | **Windows only** | The standalone build fails deliberately elsewhere: its shell uses the Win32 and Direct3D 11 backends. The panel code itself is backend-agnostic — see Section 7. |
| **Operating system — core and command line** | Windows, macOS or Linux | Application data follows each platform's own convention. |
| **C++ toolchain** | C++17, MSVC recommended | Built with warnings at level 4, conformance mode, UTF-8 sources and per-monitor DPI awareness. |
| **CMake** | 3.18 or later | Resource-compiler language enabled for the application icon. |
| **GPU** | **Not required** | GPU offload defaults to zero layers. CPU-only is the design target, and the reasoning workflow is tunable for slow machines. The standalone shell falls back to the software renderer when no hardware device exists, which is what makes it work over remote desktop. |
| **Memory** | Governed by context size and model choice | Validated with a 4.7 GB code-specialised model at an 8k context. |
| **Disk** | Roughly 5 GB for a portable install | Dominated by the model file. |
| **Network** | **None** | Not merely unused — structurally absent, and enforced by a build gate. |

### 4.2 Runtime dependencies

| Dependency | Role in the architecture |
|---|---|
| **Inference bindings** (exact pinned version) | In-process generation and tokenisation. Must be an approved prebuilt wheel — building from source is not part of the supported path. |
| **A workflow graph library and its checkpoint store** | Provides the fixed-topology workflow, the suspend-and-resume interrupt, and durable checkpointing of a run awaiting approval. |
| **Compiler bindings** | The compiler-exact parser backend. A required dependency, not an optional extra, because the default configuration uses it. Ships the compiler library as a wheel, so no system toolchain is needed at install time. |
| **A grammar-based parser and its C++ grammar** | The fallback backend for code without a compile database. |
| **A typed settings and validation library** | Domain models, request objects and layered configuration. |

**Deliberately excluded.** The framework layer that would normally accompany the workflow library is an optional extra rather than a requirement, because it pulls in a hosted tracing client.

### 4.3 Native dependencies

The immediate-mode interface toolkit is expected as a local checkout on its docking branch, located through a cache variable with sensible fallbacks. The build verifies the checkout is complete and warns if docking support is missing. A single-header JSON library is vendored into the tree. The Python embedding library and the Python development headers are found through the standard package mechanism. Direct3D and DXGI come from the Windows SDK and are used only by the standalone shell.

The build script contains no network-fetching machinery of any kind. The target machine sits behind a corporate proxy, so every dependency is either already on disk or is a header dropped in by hand.

### 4.4 Development dependencies

A test runner with async support, a linter, and a static type checker configured in strict mode. The interface build additionally needs the Python binding library's development package.

---

## 5. Security & Risk Analysis

### 5.1 Data handling

**Source code** is read during indexing and during retrieval. Both paths resolve every requested path against the repository root and refuse anything that escapes it, which defeats parent-directory traversal, absolute paths and drive-relative paths. Independently of that, the tool that reads files on the model's behalf refuses any path that is not already in the index. The index therefore acts as an allowlist: a model cannot talk the tool into opening a private key in the user's home directory, because that file was never scanned.

**Retention** is a designed feature rather than an accident. Some retention is unavoidable — a change proposal must hold the proposed text to render a diff — so the goal is that everything kept is documented and removable, not that nothing is kept. The defaults are the conservative end of each choice: step payloads containing source excerpts are off, checkpointed state holding retrieved code is discarded as soon as a run completes, and a purge command removes each category on demand. A verification script checks the retention claims empirically rather than trusting the documentation.

**Telemetry** is disabled explicitly at startup across every dependency that offers it.

**Model integrity** is enforced by hashing the model file and comparing it against a list of approved names and digests before loading. The hash is cached against the file's identity and modification time so a multi-gigabyte file is not rehashed on every call.

**Process isolation.** No socket is ever opened. The model context is owned by one thread. The native and Python halves share a process but communicate through one queue.

### 5.2 Findings

| # | Severity | Finding |
|---|---|---|
| **V1** | **High** | **Model integrity checking is off by default.** The approved-model list defaults to empty, and the check is skipped when the list is empty — so an unconfigured installation will load any model file it is pointed at. The packaging script writes the correct digest into the shipped configuration, so *packaged* builds are protected. Source installations and development machines are not. This is a security control that fails open, and the configuration in which it fails open is the one most people run first. |
| **V2** | **High** | **The project is not under version control.** There is no repository and no ignore file in the working tree. The tool takes meticulous care to back up the user's files before modifying them, while its own source has no recovery path at all. |
| **V3** | Medium | **A gap exists between verification and writing.** Every target file is re-hashed, and then, in a subsequent pass, every file is written. A file modified between those two passes is overwritten without detection. The window is small and the backup is taken first, so the change is recoverable — but the guarantee is "checked recently" rather than "checked atomically". |
| **V4** | Medium | **The interpreter lock is held for the duration of an entire request.** Because a request can be a complete multi-model reasoning run, the lock can be held for minutes. This is currently harmless — the inference library releases the lock internally, and nothing else touches Python — but it makes the boundary single-consumer by construction, and a second consumer added later would stall behind it without any obvious cause. See also Section 7. |
| **V5** | Medium | **Path sanitisation in the change parser is incidental rather than deliberate.** The normalisation applied to file paths the model produces happens to neutralise traversal sequences as a side effect of how the string operation works, not because traversal was checked for. The real guarantee is the containment check further down. A well-meant edit to the normalisation line could silently remove a layer without anyone noticing. |
| **V6** | Medium | **In-flight work cannot be cancelled from the interface.** The Python core supports cooperative cancellation, but the boundary does not expose it, and the boundary's destructor joins its worker thread. Closing the application during a long answer therefore blocks until that answer finishes. This matters most when embedding — see Section 7. |
| **V7** | Low | **Two queries build SQL by string interpolation.** One interpolates column names derived from internal call sites, the other a packaged migration filename. Neither is reachable from user or model input today. Everything else is correctly parameterised, and full-text queries are normalised — special characters stripped, terms quoted, count capped — before reaching the engine. |
| **V8** | Low | **Some failures are caught broadly and logged.** Intentional where the alternative is worse — an index should not fail because a README could not be parsed — but a systematic storage failure would surface only as a warning line. |
| **V9** | Low | **Text decoding never fails.** A file that cannot be decoded in any expected encoding is decoded with replacement characters rather than rejected, so a binary file that slipped past the filters is indexed as noise. Robustness bought with silence. |
| **V10** | Informational | **Static typing is disabled across the wiring layer**, so a wiring mistake becomes a runtime error rather than a build error, at precisely the point where the whole system is assembled. |

**Risks that are notably absent.** No network listener. No deserialisation of untrusted data. No shell invocation. No dynamic code evaluation. No credential handling. No third-party telemetry client in the required dependency set. The attack surface is genuinely small, and most of it is the filesystem boundary, which is the part that has been thought about hardest.

### 5.3 Hardening recommendations

1. **Make model verification fail closed.** Require an explicitly approved model unless an override is set, log loudly when the override is used, and assert the behaviour in the build gate.
2. **Put the project under version control**, with an ignore file covering build output and packaging artefacts, and move the model and packaging inputs out of the source tree entirely.
3. **Close the verify-then-write gap** by re-checking each file's hash immediately before writing that file, rather than in a preceding pass over all of them.
4. **Write applied files atomically** — to a temporary sibling, then rename — so an interrupted apply cannot leave a half-written translation unit on disk.
5. **Make path sanitisation explicit** in the change parser: reject anything containing a traversal sequence, a drive letter or a leading separator, rather than relying on a side effect.
6. **Expose cancellation across the boundary** and make shutdown non-blocking.
7. **Restore static typing across the dependency container.**
8. **Record a manifest of each backup** so a revert can distinguish a file that never existed from a backup that has been tampered with.
9. **Validate the configured context size against available memory** during the installation check, so an oversized configuration fails with a diagnosis rather than an allocator error.

---

## 6. Build, Deployment & Execution

### 6.1 What you need before starting

Python 3.11 or later, the approved prebuilt inference wheel, an approved model file, and — for the interface — a C++17 compiler, CMake, a docking-branch checkout of the interface toolkit, the vendored JSON header, and the Python binding library. The wheel and the model are external release inputs. They are not, and should not be, in the repository.

### 6.2 Setting up for development

```powershell
python -m venv .venv
.venv\Scripts\activate
pip install -e ".[dev]"
pip install <approved-inference-wheel>

$env:CAIRN_LLM__MODEL_PATH     = "C:\models\<approved-model>.gguf"
$env:CAIRN_LLM__ALLOWED_MODELS = '["<sha256-of-that-model>"]'

cairn doctor
```

The second environment variable is not optional in practice. Without it, model verification is inert — see finding V1.

`cairn doctor` checks the model, the database and the parser backends, and is the correct first command after any installation change. Configuration is layered: environment variables override a local configuration file, which overrides the defaults. Nested settings use a double underscore.

### 6.3 Day-to-day use

```powershell
cairn index C:\src\my-engine --name my-engine    # add --full to rebuild from scratch
cairn ask "how does the render queue handle device loss?"
cairn retrieve "render queue" --show-context      # print exactly what the model will see
cairn calls RenderQueue::Flush --outgoing
cairn refs RenderQueue::Flush
cairn profile
cairn propose src/render/queue.cpp "extract the flush loop into a helper"
cairn purge traces,checkpoints
```

`cairn retrieve --show-context` is the diagnostic command of record. When an answer is wrong, the question is nearly always *what did the model actually see*, and this prints it.

### 6.4 Building the interface

```powershell
git clone -b docking https://github.com/ocornut/imgui ui/imgui/third_party/imgui
# place the JSON single header at ui/imgui/third_party/nlohmann/json.hpp

cmake -B build -S ui/imgui -DIMGUI_DIR=<absolute-path> -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The build refuses to configure on a non-Windows platform, and fails with a specific, actionable message if the toolkit checkout is missing, incomplete, or pointed at a subfolder rather than the repository root.

### 6.5 Producing the portable deliverable

The packaging script assembles a self-contained folder from five external inputs: an embeddable Python runtime, the approved inference wheel, an offline wheelhouse containing every other dependency, the approved model, and the built executable.

```powershell
.\scripts\package_windows.ps1 `
  -PythonEmbedZip <python-embeddable.zip> `
  -LlamaWheel     <approved-wheel.whl> `
  -Wheelhouse     <wheelhouse-directory> `
  -ModelPath      <approved-model.gguf> `
  -GuiExe         build\Release\cairn_gui.exe
```

It expands the runtime, installs every dependency with the package index disabled so a missing wheel fails loudly rather than being silently downloaded, copies the executable, model and default layout, writes the runtime path file, and finally computes the model's digest and writes it into the environment file alongside the model path. That last step is what turns model verification on for shipped builds.

The result is a folder that runs by double-clicking the executable, with no installer, no registry keys, no services and no network access.

### 6.6 Verification

```powershell
python scripts\verify_offline.py      # the release gate
python -m pytest
python scripts\verify_no_retention.py
ruff check src tests
mypy
```

The offline gate is the important one. It is a structural check over the source tree rather than a behavioural test, and it asserts that layering holds, that nothing imports a network client, that the language boundary contains no application logic, that exactly one component owns the model context, that token counts come from the real tokeniser, that model verification is wired up, that migrations apply cleanly, and that the retention claims are true.

Four additional gates are manual because they need external inputs: a native build of the interface, an in-process model load and generation, assembly of the portable folder, and a launch of that folder on a machine with no development environment.

---

## 7. Embedding Cairn in Another Application

Cairn's interface was designed from the start to be liftable out of its own executable and dropped into a host application as a set of panels. This section describes what that costs and where the sharp edges are.

### 7.1 The shape of the seam

```mermaid
graph TB
    subgraph STANDALONE["Standalone — cairn_gui.exe"]
        SH["<b>Shell</b><br/>window, graphics device,<br/>frame loop, fonts, theme"]
        P1["<b>Panel component</b>"]
        BR1["<b>Boundary</b> and interpreter"]
        SH --> P1 --> BR1
    end

    subgraph EMBEDDED["Embedded in a host application"]
        HOST["<b>Host shell</b><br/>the host's own window,<br/>device, loop, dockspace, menus"]
        P2["<b>Panel component</b><br/><i>unchanged</i>"]
        BR2["<b>Boundary</b> and interpreter<br/><i>unchanged</i>"]
        HOST --> P2 --> BR2
    end

    SH -.->|"this is the part<br/>you delete"| HOST

    classDef del fill:#F6E9E6,stroke:#93463A,color:#5A2B23
    classDef keep fill:#DDE9E5,stroke:#2C6E5F,color:#12332C
    class SH del
    class P2,BR2,P1,BR1 keep
```

The standalone shell exists only to give the panel a window, a graphics device and a frame loop. Everything of value sits below it and is host-independent. The panel component states its contract explicitly: it assumes an interface context is current and that it is being called between the frame's begin and end. It creates no window, loads no font, touches no graphics device and runs no loop.

### 7.2 What integration actually requires

**Keep the panel, the boundary, the theme helpers, the shared widgets and the graph view. Delete the shell.** Construct one panel object that outlives the frame, and call its draw method once per frame from inside the host's existing loop.

Four host-awareness switches exist for exactly this purpose:

| Switch | Why it exists |
|---|---|
| **Dockspace ownership** | By default the panel creates a full-viewport dockspace so the standalone executable has somewhere to dock. A host that already has a dockspace turns this off, and the panels dock into whatever the host provides. |
| **Menu bar ownership** | The standalone build gets a main menu bar. A host has its own, so it turns this off and drives the same actions from its own menus. |
| **Quit request** | The panel cannot close a window it does not own, so its exit action raises a flag the host is expected to observe. |
| **Multi-viewport awareness** | If the host enables detachable viewports, it tells the panel, so that the style fixup for opaque detached windows is re-applied after every theme change rather than being silently undone. |

Theme and layout are also drivable from the host: the theme can be set and read, and the shipped arrangement can be restored, so a host can put both in its own menus.

### 7.3 The one thing that will bite you: interpreter ownership

This is the integration's real constraint, and it is not visible from the panel's interface.

The boundary spawns a worker thread that acquires the interpreter lock for every request. For that to work, three things must be true of the host:

1. **A Python interpreter must be initialised before the panel is constructed and must outlive it.** The standalone shell does this at the top of its run function and lets scope destruction handle teardown. A host must do the same, in the same order.
2. **The main thread must not hold the interpreter lock.** The standalone shell explicitly releases it immediately after initialising the interpreter. A host that skips this will see every request hang, with no error — the worker will simply never be scheduled.
3. **If the host already embeds Python, it must not create a second interpreter.** It should initialise once, release the lock, and let Cairn's boundary attach to the existing runtime.

Beyond that, the embedded module must be importable and the working directory must be where the configuration expects to find the model and environment file — the standalone shell sets the working directory to its own location for exactly this reason.

### 7.4 Portability beyond Windows

Worth noting, because it is not obvious: **the panel code is not Windows-specific.** The panel, the theme, the shared widgets, the animation helper and the graph view include only the interface toolkit's own headers and the C++ standard library. No platform headers, no graphics API. Everything Windows-specific lives in the shell that you delete, and the build's hard failure on non-Windows platforms is a property of the standalone executable target, not of the panel.

The practical consequence is that a host application on any platform, using any interface backend, can host these panels — provided it can embed CPython and supply the inference wheel for that platform. That has not been tested, and the packaging story is Windows-only, but there is no architectural obstacle.

### 7.5 Friction to plan for

**Shutdown can block.** The boundary's destructor joins its worker thread, and no cancellation is exposed across the seam (finding V6). If the host destroys the panel while a long answer is generating, the host will hang until that answer completes. In a standalone application this is a rare annoyance. In a host where a user closes a tab, it is a bug. **Exposing cancellation is the single change most worth making before embedding.**

**Style and fonts are global.** Applying Cairn's theme mutates the shared interface style object, which affects the entire host application, not just Cairn's panels. Two workable approaches exist: do not apply the theme at all, in which case the panels draw correctly in the host's own theme (they are written to tolerate this), or have the panel push and pop its style around its own drawing. The second does not exist yet and would need to be added.

Fonts have the same shape: the font loader adds faces to the shared atlas and must run before the backend builds it. A host that has already built its atlas will get its own fonts, which is acceptable but visually different from the standalone product.

**Window titles are the dock key.** The toolkit persists dock slots by window title, so a host with a window of the same name as one of Cairn's panels will produce a confusing layout. The project has already been bitten by this once — renaming a panel invalidated saved layouts — so the failure mode is known and worth checking for name collisions up front.

**Settings persistence.** The panel registers its own settings handler and captures its own layout state into the interface's settings file. A host owns that file, so Cairn's state will be written into the host's layout file rather than its own. This works, but it means the host's layout file becomes a shared artefact.

**Build system.** The build produces an executable, not a library. Embedding needs a static library target containing the panel and its collaborators, with the shell excluded and the platform guard relaxed. This is a small, mechanical change to the build script and the natural first step.

### 7.6 Assessment

**Cairn is unusually well prepared for this.** The seam was designed rather than discovered: the contract is documented in the panel's own header, the shell file states in its first lines that it is the file you delete, and the host-awareness switches already exist. Most applications with an embedded interpreter and a real-time loop have to be substantially rewritten before they can be hosted. This one needs a library target, an exposed cancellation call, and a decision about theme scoping.

The realistic order of work is: add the library target, exercise the panel inside a trivial host to prove the interpreter ordering, expose cancellation, then decide how the theme should behave. None of these is architectural. They are the last mile of a seam that was already cut.

---

*Prepared from the source tree: application core, native front end, tests, packaging scripts and build configuration.*
