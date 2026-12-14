# ADR 0004: Process Manager as the Central Process Lifecycle Unit

- **Status:** Proposed
- **Date:** 2026-12-10
- **Deciders:** Niuchacz maintainers
- **Related architecture:** [`docs/adr/0002-queue-centric-execution.md`](0002-queue-centric-execution.md)
- **Related architecture:** [`docs/adr/0003-work-manager-central-message-processing.md`](0003-work-manager-central-message-processing.md)
- **Related work items:** [`docs/work-items/`](../work-items/)

## Context

Niuchacz executes application work in isolated child processes. The main process must create, track, monitor, and terminate these processes without performing domain work itself.

The system requires one central owner for process lifecycle because process state is currently split across:

- `fork()`;
- the process table;
- `waitpid()`;
- signals;
- process count telemetry;
- dynamic process-table capacity;
- graceful and forceful shutdown.

Without a central process-management component:

- process tables could be duplicated;
- zombies could remain unreaped;
- worker PIDs could be killed inconsistently;
- process slots could be reused unsafely;
- telemetry could disagree with the real process state;
- modules could create workers without shutdown integration;
- worker crashes could affect the main process.

The Process Manager (`psmgr`) is that central owner.

## Decision

The Process Manager will be the central unit responsible for all child-process lifecycle within Niuchacz.

```text
Work Manager or approved subsystem
  |
  | worker name + entry function + context
  v
Process Manager
  |-- find or expand process slot
  |-- fork child
  |-- reset child signal configuration
  |-- execute worker entry function
  |-- record PID and name in process table
  |-- reap exited workers
  |-- terminate workers on shutdown
  |
  v
Tracked child process
```

The Process Manager is a process-lifecycle component, not a work-routing or payload-processing component.

It must not interpret queue entries or work payloads.

### 1. PSMGR owns the process table

PSMGR owns the active process registry:

- PID;
- worker name;
- active state;
- process-table slot;
- process-table capacity;
- active process count;
- total spawned process count.

The process table must remain authoritative for PSMGR in the main process.

The following rules apply:

- every active process has one slot;
- inactive slots may be reused;
- PIDs must be associated with names and states;
- table expansion must preserve existing entries;
- new capacity must be initialized to inactive state;
- integer overflow must be checked before expansion;
- allocation failure must not corrupt existing entries;
- process-table access must be synchronized or confined to the main process.

Forked children receive memory copies. PSMGR state in the child is not a shared live process table.

### 2. PSMGR owns worker creation

Worker creation will go through:

```c
pid_t psmgr_spawn_worker(const char *name,
                         psmgr_worker_fn entry_point,
                         void *ctx);
```

Before spawning, PSMGR must:

- validate the name;
- validate the entry function;
- find an inactive process slot;
- expand the process table if no slot is available;
- perform `fork()`;
- handle `fork()` failure;
- initialize child signal handlers;
- record the PID only in the parent process;
- update process telemetry after successful registration.

The parent and child must follow different paths explicitly.

The child process must:

- use a clean signal configuration;
- execute the assigned entry function;
- perform child cleanup appropriate to the entry function;
- exit with a documented status.

The parent process must not execute the worker entry function itself.

### 3. PSMGR owns worker reaping

PSMGR owns periodic child-state inspection:

```c
waitpid(pid, &status, WNOHANG);
```

Reaping rules:

- every active process slot is checked periodically;
- exited and signaled states are handled distinctly;
- reaped workers become inactive;
- active process count is decremented exactly once;
- telemetry is updated after state change;
- `ECHILD` handling is deterministic;
- unrelated signals and wait errors are logged.

The reaping function must remain non-blocking during normal periodic checks.

It must not call a work handler, inspect queue payloads, or restart workers by itself. Restart policy belongs to Work Manager or a dedicated supervisor policy.

### 4. PSMGR owns graceful shutdown

PSMGR owns the system-wide worker shutdown sequence:

```text
signal active workers with SIGTERM
  -> wait up to a bounded grace period
  -> reap exited workers with waitpid(WNOHANG)
  -> send SIGKILL to remaining workers
  -> wait for forced termination
  -> mark all process slots inactive
  -> reset process counters
```

The graceful period must be bounded and observable.

Shutdown must not:

- depend on worker output;
- wait forever;
- call queue destruction first;
- leave active process slots marked as running;
- permit duplicate reaping;
- exceed the package or system shutdown policy unintentionally.

If a worker exits normally, PSMGR records normal termination. If it exits by signal, PSMGR records the signal and reason.

### 5. PSMGR owns dynamic process-table capacity

The process table starts with a small configurable capacity and expands when no inactive slot exists.

The expansion policy must:

- prevent zero or negative capacity;
- prevent overflow;
- avoid integer division or size conversion truncation;
- allocate a complete new table before replacing the old one;
- preserve all existing entries;
- initialize new entries;
- clear the old table only after success;
- log expansion capacity;
- reject growth above a future hard limit.

Future limits may include:

- platform PID limits;
- systemd `TasksMax`;
- configured maximum worker count;
- memory limits;
- queue design limits.

Process-table capacity is not the same as the configured worker pool maximum. PSMGR capacity should be a dynamic resource table capacity, while Work Manager defines desired consumer count.

### 6. PSMGR does not decide work routing

PSMGR must not know:

- work names;
- queue payload layouts;
- work handler registries;
- ring-buffer sizes;
- packet processing types;
- database operations;
- telemetry entries belonging to Work Manager.

It receives only:

- a worker name;
- an entry function;
- an opaque context pointer;

The PSMGR API must not become a general-purpose message router.

Work routing belongs to Work Manager.

### 7. PSMGR provides process snapshots

Future status and remote-control operations must consume explicit PSMGR snapshots.

A snapshot may contain:

```c
typedef struct {
    pid_t pid;
    char name[64];
    bool is_active;
} ProcessSnapshot_t;

typedef struct {
    ProcessSnapshot_t *items;
    size_t item_count;
    size_t capacity;
} ProcessManagerSnapshot_t;
```

PSMGR must provide a copy of process state rather than exposing the live process table.

A snapshot call should:

- synchronize access to the process table;
- copy only active and inactive metadata required by status;
- return a capacity and item count;
- avoid exposing mutable internal pointers;
- release allocated memory through an explicit free API.

Snapshot output must represent a point-in-time view. It must not cause process creation or reaping by itself.

### 8. PSMGR owns process telemetry

The current PSMGR telemetry list is:

- `psmgr.active_count`;
- `psmgr.total_spawned`;
- `psmgr.workers_count`.

PSMGR telemetry should remain process-oriented:

- active process count;
- total spawned process count;
- worker slot count;
- process-table capacity;
- normal exits;
- signaled exits;
- reaper errors;
- forced shutdowns;
- process-table expansions;
- spawn failures;
- graceful shutdown remaining count.

Work routing telemetry belongs to Work Manager, and queue telemetry belongs to the queue or Work Manager queue integration.

### 9. PSMGR is synchronized with the Work Manager

Work Manager controls the desired pool policy, but PSMGR controls actual process state.

For this to remain consistent:

- Work Manager must update active consumer counts only after PSMGR spawn success;
- PSMGR reaping must update or notify the Work Manager or shared health model;
- worker context freeing must happen after PSMGR confirms process exit;
- pool size changes must pass through Work Manager pool policy;
- PSMGR must not silently run a worker outside Work Manager configuration;
- shutdown must stop PSMGR only after Work Manager queue workers have been instructed to exit.

A future worker replacement policy may be implemented only after the process snapshot and reaper behavior are synchronized.

### 10. PSMGR signal handling is centralized

Worker and daemon signal behavior must be explicit.

The child path resets signal configuration before invoking the worker entry function. The parent retains main-daemon signal handling.

The PSMGR rules are:

- `SIGTERM` requests orderly worker termination;
- `SIGINT` may be handled consistently for tests and foreground execution;
- `SIGKILL` is the forceful escalation only;
- `SIGHUP` behavior is not owned by PSMGR unless a future reload design explicitly delegates it;
- signal masks and dispositions must not inherit unexpected daemon state;
- signal handlers must not perform unsafe heap allocation or unbounded logging.

Workers should terminate their queue consumer loop cleanly rather than waiting only for PSMGR to send `SIGKILL`.

## Consequences

### Positive

- process lifecycle has one central implementation;
- zombies are reaped through a consistent API;
- graceful and forceful shutdown is centralized;
- process-table expansion is isolated from work modules;
- process counts and PIDs can be exposed safely;
- worker failures do not reach the main process as random callbacks;
- Work Manager can focus on work routing;
- telemetry can distinguish process health from queue health;
- future worker scaling is built on a stable process lifecycle API;
- process-table state can be audited and tested.

### Negative

- PSMGR becomes a required dependency for every isolated worker;
- process spawning is more expensive than thread creation;
- PSMGR snapshots require synchronization;
- dynamic worker replacement policy is absent;
- process count can change faster than telemetry in a concurrent implementation;
- `fork()` copies the full address space and requires careful fork/exit cleanup;
- process-table expansion is manual and must be carefully tested;
- process health alone does not indicate work handler health;
- shutdown depends on bounded waiting and process reaping correctness.

### Risks

| Risk | Mitigation |
|---|---|
| Process slot is reused before reaping | Mark slot inactive only after successful wait/reaping and clear PID state |
| Duplicate `waitpid()` reaps a process | Centralize reaping in PSMGR and periodicize only in main process |
| `fork()` fails after table expansion | Do not record the process, preserve table capacity, and return PSMGR error |
| Process table overflow is not checked | Validate old capacity, doubling limits, and `realloc` size |
| Worker ignores `SIGTERM` | Wait a bounded period and escalate to `SIGKILL` |
| Worker PID is reused before status check | Reaping and process-table checks should occur only in PSMGR |
| PSMGR is called concurrently | Synchronize process-table mutations or confine them to main loop |
| Child inherits unsafe resources | Reset signal dispositions and review open descriptors after fork |
| Work Manager count differs from PSMGR | Reconcile snapshots and update counts from PSMGR lifecycle events |
| Table is destroyed while workers are active | Require `psmgr_stop_all_workers()` before `psmgr_destroy()` |
| Child does not exit through entry function | Keep child exit handling explicit and bounded |

## Alternatives Considered

### Alternative: Direct `fork()` by Work Manager

Rejected.

Work Manager would duplicate PID tracking, reaping, signals, telemetry, and shutdown logic. PSMGR centralizes these concerns and keeps Work Manager focused on messages.

### Alternative: Thread workers instead of processes

Rejected for the initial architecture.

Threads provide less isolation and require shared address-space synchronization for queue, database, telemetry, and signals. Niuchacz explicitly uses process isolation through `fork()`.

Threads may be used inside an individual worker later, but PSMGR remains the owner of the worker process.

### Alternative: Let systemd manage every worker

Rejected.

The Work Manager needs workers with shared queue and process context. systemd is the service lifecycle owner, not the in-daemon worker pool manager.

systemd may manage separate worker services later, but that is a deployment architecture change rather than PSMGR worker supervision.

### Alternative: External PID file registry

Rejected.

PID files add stale state, locking, and synchronization complexity. PSMGR already tracks children created by the main process.

### Alternative: Recreate the process table on every poll

Rejected.

A stable in-memory process table allows bounded scans, slot reuse, efficient reaping, and dynamic snapshotting. Reallocation is needed only for capacity growth.

### Alternative: Automatic restart by PSMGR

Deferred.

Automatic restart is a policy choice. PSMGR can detect crashes, but Work Manager or a future health policy should decide:

- whether to restart;
- desired pool size;
- restart delay;
- retry limit;
- queue state;
- shutdown state.

PSMGR should not silently restart every exited process without a desired-state policy.

## Required PSMGR API Contract

The PSMGR public API should define:

- initialization requirements;
- maximum initial process slots;
- dynamic expansion behavior;
- worker name limits;
- valid entry function requirements;
- context ownership;
- `fork()` failure semantics;
- spawn success and failure return values;
- periodic reaping behavior;
- normal and signaled exit behavior;
- shutdown phases and grace period;
- forceful termination behavior;
- snapshot ownership;
- destroy preconditions.

No public API should permit callers to:

- signal an arbitrary PID outside PSMGR;
- modify process-table entries directly;
- access internal process capacity without synchronization;
- free PSMGR context objects while workers are active.

## Testing Requirements

### Lifecycle tests

- initialize with positive capacity;
- reject invalid initial capacity;
- spawn a valid worker;
- reject null entry function;
- reject null name;
- handle `fork()` failure safely;
- detect a normal child exit;
- detect a signaled child exit;
- handle `ECHILD` correctly;
- reap only active workers;
- clear slots after exit;
- reuse inactive slots;
- stop all workers gracefully;
- force kill an unresponsive worker;
- destroy PSMGR only after teardown.

### Process-table tests

- initial capacity is correct;
- inactive slot reuse does not corrupt active entries;
- capacity doubles without losing entries;
- new slots are initialized inactive;
- expansion on allocation failure preserves existing capacity;
- integer overflow is rejected;
- maximum future capacity is rejected when defined;
- concurrent snapshot access is safe.

### Telemetry tests

- active count starts at zero;
- spawn increments active count;
- exit decrements active count exactly once;
- total spawned is updated correctly;
- worker count matches active count;
- table expansion updates capacity metric when added;
- shutdown resets active metrics;
- snapshot and telemetry agree for stable state.

### Integration tests

- Work Manager starts minimum PSMGR workers;
- Work Manager active count matches PSMGR active count;
- child queue consumer exits on queue destruction;
- PSMGR reaps a crashed queue consumer;
- PSMGR shutdown stops every Work Manager worker;
- PSMGR remains usable after a child crash;
- snapshot output matches process-table state;
- worker shutdown is complete before queue destruction.

## Implementation Guidance

Recommended next steps:

1. Synchronize process-table mutations with a mutex or main-loop confinement.
2. Add a process snapshot API and snapshot-free API.
3. Distinguish normal exit, signal exit, and reaper failure.
4. Add spawn-failure and table-expansion telemetry.
5. Store process slot and PID cleanup state explicitly.
6. Add a hard process-table capacity or systemd `TasksMax` policy.
7. Ensure Work Manager reconciles PSMGR process exits.
8. Add worker restart policy only after desired-state semantics exist.
9. Define graceful and forceful shutdown timeout configuration.
10. Add remote-control status and worker snapshot support.

## Documentation Requirements

Changes to PSMGR behavior must update:

- `src/psmgr/psmgr.h`;
- `src/psmgr/psmgr.c`;
- `README.md`;
- Work Manager lifecycle documentation;
- process telemetry documentation;
- remote-control worker status output;
- unit and integration test descriptions;
- systemd `TasksMax` or resource-limit guidance.

## Conclusion

PSMGR is the central process lifecycle unit in Niuchacz.

It is responsible for:

- forked worker creation;
- process table ownership;
- dynamic process-table capacity;
- PID and worker-name tracking;
- non-blocking worker reaping;
- graceful and forceful shutdown;
- process health telemetry;
- process state snapshots;
- synchronization with Work Manager desired process state.

Work Manager decides what work and how many workers are needed. PSMGR decides how to create and supervise the actual child processes that perform isolated execution.
