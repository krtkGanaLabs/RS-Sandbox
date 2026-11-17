---
source: RSCore/Common/RedSquirrelTaskHub.cpp
sha256: ecd01a623cb7a164af0b4e57f9bdb240f5c1a043e16ac84992bd196bd22dbb0e
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelTaskHub.cpp
**In one line:** The hub that runs and tracks RedSquirrel's background jobs, so the Activity drawer can show them and stop them.

## How it works
- `TaskHub::Submit` queues a job on a worker pool. Jobs with the same key are merged while still queued.
- Each job waits in a lane: Interactive, Normal or Background. `PickLocked` picks the best lane, and a Normal job that waits over `kNormalAgeSeconds` is taken like an Interactive one.
- `TaskHub::Register` and `ScopedTask` track work that keeps its own threads. The owner reports progress through `TaskContext`.
- `WorkerLoop` runs one job at a time with the hub's lock released. It records Done, Failed or Cancelled in `FinishLocked`, which moves the entry into history.
- `Cancel` sets the job's flag and then calls its cancel function. `Pause` and `WaitWhilePaused` hold the queue; `ParkScope` adds an extra worker while a job waits.
- `Snapshot` gives the UI a copy of the active and finished tasks.

## Who uses it
- `RSCore/Index/RedSquirrelIndexService.cpp` -> `Submit` for indexing jobs.
- `RSCore/Ado/RedSquirrelAdoSync.cpp` -> `Submit` and `ScopedTask` for Azure DevOps work.
- `RSCore/Flow/RedSquirrelFlowRun.cpp` -> `ScopedTask` for each flow run.
- `RSCore/Git/RedSquirrelGitStatus.cpp` -> `ScopedTask` for git fetch.
- `RSCore/Review/RedSquirrelStaticChecks.cpp` -> `Submit` with `TaskKind::Checks`.
- `RSCore/Llm/RedSquirrelLocalModelManager.cpp` -> `Submit` with `TaskKind::Model`.

## Watch out for
- Job functions run with no hub lock held. A job may call back into the hub, but a cancel function must not wait on the hub's own mutex.
- `Finish` waits on `cancelMutex`, so the owner of a cancel function is not destroyed while a cancel is running.
- Lane order decides what runs next. Changing `DefaultLane` or the rank logic in `PickLocked` changes which work the user waits for.
- The worker count is clamped to 1 to 4 in `Configure`.
