# ADR 0005: Telemetry as Core Multiprocess Observability

- **Status:** Proposed
- **Date:** 2026-12-14
- **Deciders:** Niuchacz maintainers
- **Related architecture:**
  - [`docs/adr/0002-queue-centric-execution.md`](0002-queue-centric-execution.md)
  - [`docs/adr/0003-work-manager-central-message-processing.md`](0003-work-manager-central-message-processing.md)
  - [`docs/adr/0004-process-manager-central-process-control.md`](0004-process-manager-central-process-control.md)
  - [`docs/adr/0001-remote-control.md`](0001-remote-control.md)

## Context

Niuchacz is a multiprocess system. Work may execute simultaneously in workers created by PSMGR and dispatched by Work Manager. Its operational state is spread across multiple components:

- Work Manager work types and worker pools;
- PSMGR process counts and worker lifecycle;
- queue depth, memory usage, producers, consumers, and activity;
- database operations and timing;
- future packet-processing jobs;
- future administrative operations;
- future user-defined work handlers.

Telemetry must provide a common, low-overhead way to observe these components while they execute concurrently.

Several processes and threads may update metrics at the same time:

- queue producers and consumers;
- multiple worker processes;
- database operations;
- PSMGR process lifecycle events;
- Work Manager dispatch operations;
- packet-processing jobs;
- a telemetry HTTP, socket, or CLI reader;
- maintenance and retry jobs.

A monitoring model based on logs alone is insufficient for fast counters and gauges. Logging every metric update would create excessive I/O, lose ordering guarantees, and make snapshots inconsistent.

Telemetry is therefore a core observability subsystem, not an optional debugging helper.

## Decision

Niuchacz will maintain named telemetry metrics centrally and expose atomic snapshots through the existing Unix-socket telemetry endpoint.

Telemetry has the following responsibilities:

- register named metrics by component and work type;
- distinguish counters, gauges, and increment metrics;
- support high-frequency parallel updates;
- return a consistent point-in-time snapshot to readers;
- avoid blocking business work on expensive export operations;
- expose metrics through `/run/niuchacz/telemetry.sock`;
- remain independent from service lifecycle control.

The first implementation will support three metric behaviors:

| Behavior | Update semantics | Example use |
|---|---|---|
| Counter | Adds a supplied delta | bytes processed, database executions, work entries |
| Gauge | Stores the latest supplied value | active workers, queue depth, memory usage |
| Increment | Adds exactly one | total jobs, process starts, worker exits |

Counter updates must use atomic fetch-and-add operations. Gauge updates must use atomic stores. Increment updates must use atomic fetch-and-add operations with a delta of one.

The public implementation is:

```c
uint64_t telemetry_update(telemetry_entry_t *entry, uint64_t value);
uint64_t telemetry_get_value(const telemetry_entry_t *entry);
```

All reads and writes must use C11 atomic operations:

```c
atomic_fetch_add_explicit(&entry->value, delta, memory_order_relaxed);
atomic_store_explicit(&entry->value, value, memory_order_relaxed);
atomic_load_explicit(&entry->value, memory_order_relaxed);
```

Relaxed memory ordering is sufficient for independent counters and gauges because these metrics do not synchronize application correctness. Atomic operations prevent lost updates but do not replace the synchronization needed for application state transitions.

### 1. Telemetry is a core system component

Telemetry is a cross-cutting system resource used by:

- PSMGR;
- Work Manager;
- queue implementation;
- database subsystem;
- future packet processing;
- future job processors;
- remote status and monitoring commands;
- system health and capacity decisions.

It must not be implemented as a callback attached to only one component or as an application-specific logging format.

### 2. Metrics are isolated from metric payloads

A metric entry contains:

- metric behavior;
- an atomic value.

A metric list contains:

- a stable list name;
- named metric entries.

Examples:

```text
psmgr.status.psmgr.active_count
workmgr.status.workmgr.active_workers
queue.status.queue.entries_current
database.status.db_exec
job.status.jobs_completed
packet.status.packets_processed
```

Metric keys should be stable, lowercase where practical, and structured by component. Renaming an exported metric is an API and compatibility change.

### 3. Parallel updates are expected

The implementation must be safe under massive parallel updates.

This includes:

- simultaneous queue writes and reads;
- worker processes updating independent counters;
- database operations completing concurrently;
- PSMGR reaping multiple workers;
- Work Manager starting or stopping consumers;
- packet jobs completing out of order;
- telemetry readers generating snapshots;
- future job retry or scheduling workers.

Atomic operations provide update safety without a global lock for every metric.

A global lock may be acceptable for metric registration or list management, but not for each hot counter update. Snapshot export may have to traverse metric lists and should not mutate metric values.

### 4. Gauge updates require ownership rules

Counters and increment metrics are additive and are generally safe across workers.

Gauges represent current state. Parallel writers must have a clear source of truth.

Examples:

- queue depth is owned and calculated by the queue implementation;
- active worker count is owned by PSMGR or reconciled Work Manager state;
- database open state is owned by the database manager;
- packet processing state is owned by a job or worker coordinator;
- process counts must not be guessed by every worker.

A gauge must not be incremented by arbitrary components. The component that owns the state should set or update the gauge from synchronized lifecycle operations.

If multiple workers update the same gauge, the latest write is not guaranteed to represent a global derived state. The system should instead:

- update the gauge through the owning coordinator;
- export worker-local values under worker-specific names;
- aggregate worker values in PSMGR or Work Manager;
- or use counters and derive the gauge during snapshot generation.

### 5. Forked workers require process-shared storage

C11 atomics protect threads that operate on the same memory object. They do not automatically make ordinary telemetry entries visible across separate `fork()` processes.

Niuchacz workers are forked processes, so forked copies of telemetry entries may have copy-on-write memory until the memory is placed in a process-shared mapping.

The architecture must therefore distinguish:

- thread-local atomic telemetry;
- process-local telemetry inherited through fork;
- process-shared telemetry in anonymous mmap or another shared-memory mechanism;
- main-process aggregated telemetry.

At this stage, this distinction must be explicit. It is not safe to assume that a worker's `telemetry_update()` changes the parent daemon's metric value automatically.

The preferred long-term design is:

```text
Worker process
  -> update process-local or shared counter
  -> optionally send delta to main process

Work Manager / PSMGR
  -> aggregate worker and process state
  -> update authoritative system metrics

Telemetry exporter
  -> generate a snapshot from authoritative metrics
```

Process-shared metrics may be implemented with:

- `MAP_SHARED | MAP_ANONYMOUS` memory;
- POSIX shared memory;
- process-shared atomic variables;
- a telemetry-owned shared-memory layout;
- worker-to-main IPC delta reporting.

The implementation must test `fork()`, shared-memory visibility, and metric lifetime before treating worker telemetry as aggregate system data.

### 6. Snapshot export must be bounded

The telemetry exporter will return snapshots through a Unix socket. A snapshot must be bounded and not grow without limit.

The exporter must:

- copy metric values atomically;
- validate output buffer size;
- avoid holding registration locks for an entire socket send;
- avoid returning pointers to mutable metric values;
- encode metric names safely in JSON;
- close clients independently;
- remain alive if a client disconnects;
- report only an already-defined metric layout.

A reader is allowed to observe a mixed snapshot. It must not assume every metric is sampled by one global transaction unless the telemetry manager implements coordinated snapshot locking.

This is acceptable for operational counters and gauges. Availability-sensitive data should document snapshot consistency limits.

### 7. Metric registration happens by subsystem

Subsystems register metrics during initialization:

- PSMGR allocates process metrics;
- Work Manager allocates work and worker metrics;
- queue allocates queue metrics;
- database allocates database operation metrics;
- future packet processor allocates packet metrics;
- future jobs allocate job and retry metrics.

Registration rules:

- metric names must be stable;
- duplicate names must be rejected or detected;
- list names must be unique;
- metric entries must remain valid during process lifetime;
- metric values must not be moved or reallocated after registration;
- initialization must zero or reset all metrics explicitly;
- destruction must not leave dangling metric pointers.

Metric entries should not be allocated in temporary stack storage and then passed to a worker or exporter after the stack frame is gone.

### 8. Telemetry socket path

The system telemetry socket is:

```text
/run/niuchacz/telemetry.sock
```

The socket is managed by systemd runtime-directory configuration and is read-oriented.

The socket must:

- expose JSON snapshots;
- use controlled Unix socket permissions;
- avoid shell command execution;
- be independent from the control socket;
- stop cleanly during daemon shutdown.

An environment override may be used for tests or isolated deployments. It must not silently introduce a `/tmp` fallback in production.

### 9. High-update workloads

For hot paths, telemetry update functions should:

- perform one atomic operation for one metric;
- avoid allocation;
- avoid mutex acquisition;
- avoid JSON generation;
- avoid socket I/O;
- avoid logging per update;
- avoid read-modify-write sequences implemented with plain memory access;
- avoid calling `telemetry_get_value()` for additive counter updates when it is unnecessary.

For counters, the API may be used as:

```c
telemetry_update(&metric_packets_processed, packet_count);
```

For increments:

```c
telemetry_update(&metric_jobs_completed, 0);
```

The supplied value is ignored for `TELEMETRY_TYPE_INCREMENT`, as increment always adds exactly one.

If a batch of updates is available, adding the batch size at once is preferable to repeated individual updates.

### 10. Telemetry is not process synchronization

Atomic metrics must not be used as application locks or correctness signals.

Examples:

- do not use a counter as a worker shutdown handshake;
- do not use a gauge as queue ownership state;
- do not use telemetry to decide whether a worker may be destroyed;
- do not derive process existence from a gauge without PSMGR state;
- do not use snapshot export as process-state reconciliation.

Application state transitions must use their authoritative mechanism:

- process state through PSMGR;
- queue state through queue synchronization;
- work pool state through Work Manager;
- database state through database lifecycle code;
- job state through job ownership and queue result tracking.

## Consequences

### Positive

- multiple threads can update counters without a global update lock;
- counter and increment updates prevent lost writes within shared memory;
- gauges can store the latest owned state atomically;
- snapshot export can read values without a read-modify-write race;
- metrics can support queue, PSMGR, Work Manager, database, and future job modules;
- operational state can be observed without parsing logs;
- the telemetry API remains small and reusable;
- remote status and monitoring can share the same data source;
- hot update paths avoid JSON and socket work.

### Negative

- C11 atomic operations do not solve `fork()` copy-on-write visibility;
- gauge semantics require clear ownership;
- snapshot export is not necessarily a global transactional snapshot;
- process-shared metric layout adds complexity;
- registry and snapshot implementation still require bounded synchronization;
- workers may need delta reporting or shared-memory registration;
- resetting or destroying metrics can race with readers;
- atomics prevent data races but do not guarantee application-level consistency.

### Risks

| Risk | Mitigation |
|---|---|
| Counter updates race and lose increments | Use atomic fetch-add for counters and increments |
| Gauge writers disagree on state | Assign one owner or aggregate only in the main process |
| Worker updates are invisible to the parent | Use process-shared memory or worker-to-main aggregation |
| Telemetry adds overhead to every job | Use batching and relaxed atomics for independent metrics |
| Metric names are unstable | Define stable names and document API changes |
| Snapshot JSON grows too large | Bound list/entry counts and output buffer size |
| Metric entry lifetime expires | Allocate entries with subsystem lifetime and reject invalid registration |
| Snapshot reader assumes global consistency | Document point-in-time sampling behavior |
| Metric update is used as a lock | Restrict telemetry to observability and use subsystem synchronization |
| Atomic value breaks ABI | Allocate metric structures through the public API and rebuild dependent code together |

## Alternatives Considered

### Alternative: Plain mutex-protected integers

Rejected as the primary high-frequency mechanism.

Mutexes are expensive in hot work loops and require locking snapshot readers and writers. Atomics are sufficient for individual metric values and maintain a small API.

A mutex may still protect metric registration or complex derived metrics.

### Alternative: Plain `uint64_t` updates

Rejected.

Plain read-modify-write operations can lose updates across threads and are data races in C. This is not safe for counters updated by parallel queue, database, or worker code.

### Alternative: Logging every update

Rejected.

Logging is slow, expensive, asynchronous, and difficult to aggregate consistently. It may supplement telemetry for events but should not replace metric values.

### Alternative: One telemetry lock for all metrics

Rejected for hot updates.

A global lock is unnecessary for independent atomic metrics and can create contention between PSMGR, queue, workers, database, and packet-processing jobs.

A lock may protect registration, snapshots, or complex aggregate values.

### Alternative: Direct worker writes to the parent

Rejected without aggregation.

Forked worker memory is not a parent-visible shared metric store. Worker-to-parent reporting or process-shared memory is required.

### Alternative: Database-backed telemetry

Rejected for the live in-process implementation.

The database is too expensive and high-latency for every high-frequency counter. Database metrics should themselves be sampled by telemetry before database writes are used for historical reporting.

## Required Shared-Memory Work

Before claiming full cross-worker telemetry correctness, the implementation must add:

- a process-shared telemetry storage layout;
- process-shared metric allocation;
- atomic metric values in shared memory;
- stable metric registration before `fork()`;
- metric lifetime owned by the parent;
- worker access without reallocating or replacing metric entries;
- snapshot reads from process-shared values;
- tests proving visibility across forked processes.

This work can be implemented by placing telemetry storage in the existing shared queue mapping or in a separate telemetry mapping. The queue mapping is not a good permanent owner unless telemetry is formally part of that lifecycle.

A dedicated shared-memory telemetry manager is preferable.

## Testing Requirements

### Unit tests

- counter updates add deltas atomically;
- multiple concurrent counter updates preserve all increments;
- increment metric ignores supplied value and adds one;
- gauge stores the latest value;
- invalid entries return safely;
- invalid metric behavior returns the current value;
- initialization resets an entry;
- reads are atomic.

### Concurrent tests

- many threads increment one counter;
- many threads update one counter with mixed deltas;
- gauge stores multiple values without data races;
- incremental and gauge behavior remain separated;
- snapshot export reads while updates run;
- metric registration is not performed while iteration is active.

### Multiprocess tests

- forked process increments a shared counter;
- parent reads the shared counter;
- multiple forked workers update the same counter;
- worker gauge updates follow the documented ownership model;
- worker process exit does not corrupt metric storage;
- shared metric storage survives worker replacement;
- shared metric storage is destroyed during parent teardown.

### Queue tests

- queue write/read telemetry remains accurate under concurrent producers and consumers;
- entries_current never depends on a plain read-modify-write race;
- queue capacity gauges remain owned by queue state;
- producer and consumer counts are updated correctly;
- teardown resets active state safely.

### Export tests

- JSON remains valid while metrics update;
- names and values are escaped or bounded;
- output buffer overflow is prevented;
- clients disconnect without stopping the telemetry thread;
- metric snapshot is repeatable under concurrent updates;
- socket permissions and teardown remain correct.

## Implementation Guidance

The current implementation should maintain:

```c
telemetry_behavior_t flags;
atomic_uint_fast64_t value;
```

Metric initialization should use:

```c
atomic_init(&entry->value, 0);
```

Counter updates should use `atomic_fetch_add_explicit()`.

Gauge updates should use `atomic_store_explicit()`.

Increment updates should use `atomic_fetch_add_explicit(..., 1, ...)`.

Snapshot reads should use `atomic_load_explicit()`.

The implementation should use `memory_order_relaxed` for independent value updates, while stronger ordering should be added only if a metric participates in synchronization with application state.

## Documentation Requirements

Changes to telemetry behavior must update:

- `README.md`;
- telemetry API documentation;
- PSMGR metric documentation;
- Work Manager metric documentation;
- queue metric documentation;
- database metric documentation;
- remote-control telemetry commands;
- process-shared metric implementation notes;
- unit and multiprocess tests.

## Conclusion

Telemetry is a core observability subsystem for Niuchacz.

It must support massive parallel updates across threads and processes. Atomic operations are required for every metric value to prevent data races and lost counter updates.

Atomics alone are not sufficient across `fork()` boundaries. Niuchacz must implement process-shared metric storage or explicit worker-to-main aggregation before worker telemetry is treated as authoritative system-wide data.

The telemetry architecture should remain independent from queue execution, process supervision, and control sockets while becoming a common data source for all components that need operational visibility.
