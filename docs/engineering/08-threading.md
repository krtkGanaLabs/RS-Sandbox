# Threading in RSCore

RSCore does its work on worker threads, so the UI never waits on parsing, the database or a model. Five rules keep this safe and readable.

## 1. Callers queue, workers act

Other threads never change a worker's state directly. They queue a command, a plain struct, and the worker handles one command at a time:

| Worker | Commands | Thread |
|---|---|---|
| `FlowRun` | `FlowCmd::Start`, `Resume`, `Decide`, `Continue`, `Cancel` | one per run |
| `IndexService` | `Start`, `Cancel`, `Watch` (calls, not structs; each run is its own thread) | one per index run, one watcher per repository |
| Model calls (planned) | `LlmCmd::Complete` with a done callback, `void(const std::string& error)`, empty meaning success | the agent lane |

A worker publishes what readers may see as a copy under its mutex (`FlowRun::Publish`). Readers only ever get that copy.

## 2. Talking to work that is already running: the mailbox

To hand something to a worker in the middle of its work, for example a note to an agent that is already answering, use `Mailbox<Request, Reply>`:

- The worker opens it when the work starts and closes it with an RAII scope on every way out.
- A sender leaves one request and waits in real time. If the request is not taken in time it is withdrawn. If it is already being processed, the sender waits for the answer.
- Closing answers a pending request with the closing reply ("the run has just stopped"), so a sender never hangs.

## 3. A fixed lock order, and no lock across work

- No mutex is held while a node runs, a file is parsed or the database is written. Locks guard only the hand-over of state.
- `IndexService` never holds its mutex while it calls into a watcher, the pipeline or a store. The watcher's callback takes that mutex, so `StopAll` stops the watchers first and joins the runs outside the lock.
- When two locks are ever needed together, the outer service lock is taken before the worker's lock, never the other way round.

## 4. Cross-thread flags

- Cancel flags are `std::atomic<bool>`, written with `memory_order_release` and read with `memory_order_acquire`. Nodes and pipelines check them between steps.
- A worker never keeps a reference into data another thread may resize. Results gathered from several threads go into slots fixed in size before the threads start (the parallel parse writes only its own slot).

## 5. Databases and threads

`Database::ForThisThread()` gives every thread its own SQLite connection, with WAL so readers do not block the indexing writer. Transactions are short and never span a model call.

## Testing

Decision logic sits in plain functions and classes that tests call directly. Threaded behaviour is tested with real threads and repeated runs (`--gtest_repeat=30`). Model calls are tested with recorded replies instead of the network.
