# ADR 0002: Queue-Centric Work Execution

- **Status:** Proposed
- **Date:** 2026-12-10
- **Deciders:** Niuchacz maintainers
- **Related architecture:** [`docs/adr/0001-remote-control.md`](0001-remote-control.md)
- **Related design:** [`docs/remote.md`](../remote.md)

## Context

Niuchacz is designed as a multiprocess system in which work must be isolated from the main daemon process. The main process is responsible for configuration, service lifecycle, process supervision, telemetry, and coordination. Actual work should execute in independent worker processes.

The system needs a common execution mechanism that:

- decouples work producers from work consumers;
- supports multiple worker processes;
- provides framed command and payload transport;
- isolates failures in worker processes;
- allows work handlers to be registered by name;
- provides a basis for future packet processing and database operations;
- can be monitored and administered at runtime;
- avoids making the main process responsible for each work implementation.

The project already has a shared ring-buffer queue implementation and a Work Manager that consumes work entries and dispatches them to registered handlers.

The queue and Work Manager have separate responsibilities:

- the queue is the core transport and buffering mechanism;
- the Work Manager is the execution system that coordinates workers and dispatches work;
- the Process Manager creates and supervises isolated worker processes;
- work descriptors define named operations and their handlers.

## Decision

Niuchacz will use a queue-centric architecture in which work is represented as framed messages on a shared queue and executed by workers managed by the Work Manager.

The queue is a core system primitive. It is not merely an implementation detail of one subsystem.

The desired conceptual flow is:

```text
Producer
  |
  | work name + payload
  v
Work Manager enqueue API
  |
  v
Shared framed ring-buffer queue
  |
  +-- Queue Consumer Worker 1
  +-- Queue Consumer Worker 2
  +-- Queue Consumer Worker N
            |
            v
      Work Manager registry
            |
            v
      Registered work handler
```

The main data flow is:

```text
request or event
  -> validate and frame
  -> enqueue
  -> worker reads and validates entry
  -> resolve work type
  -> execute registered work handler
  -> report or record a result
```

### 1. The queue is the architectural center

All internal asynchronous work should enter the system through a queue-based API rather than invoking implementation callbacks directly.

A producer should use:

```c
workmgr_enqueue_work(work_type_name, payload, payload_size);
```

It should not need to know:

- which worker PID will execute the work;
- how many workers exist;
- whether a worker is busy or idle;
- how work is dispatched to a child process;
- how the ring buffer is allocated or synchronized.

This keeps queue behavior consistent across future sources of work:

- packet-capture components;
- telemetry events;
- database operations;
- administrative requests;
- scheduled jobs;
- external integrations;
- plugin or module implementations.

### 2. Work entries use a stable framed envelope

Every queued entry has a fixed header followed by an optional payload:

```c
typedef struct {
    uint32_t magic;
    uint32_t payload_size;
    char work_type_name[WORKMGR_WORK_NAME_MAX];
} WorkMessageHeader_t;
```

The envelope contains:

- a magic value for basic framing validation;
- a payload size;
- a bounded work name.

The consumer must validate:

- minimum entry size;
- magic value;
- payload size;
- work name termination;
- available handler registration;
- payload limits appropriate for the work type.

A malformed entry must not be passed to a work handler.

### 3. Work Manager owns dispatch

The Work Manager owns:

- the shared queue;
- work registration;
- work-name lookup;
- consumer context setup;
- worker pool configuration;
- work queueing APIs;
- worker registry coordination;
- telemetry related to work dispatch.

The queue implementation does not know about packet processing, SQLite, packet fields, or domain-specific work types.

The Work Manager does not execute work itself. It dispatches work into the queue and coordinates workers that consume it.

### 4. Workers execute registered work

A work handler is registered through:

```c
typedef int (*WorkProcess_fn)(const void *payload,
                              size_t payload_size);

typedef struct {
    const char *work_type_name;
    WorkProcess_fn work_process;
} WorkDescriptor_t;
```

The registration function should require:

- a non-empty work name;
- a bounded work name;
- a non-null handler;
- no duplicate work name;
- no unsafe modification of the registry after worker startup.

The built-in `NO_OP` work is the basic lifecycle example:

```text
NO_OP
  -> no payload required
  -> handler returns success
```

New work types should be implemented as descriptors rather than by adding conditions to the Work Manager consumer loop.

This keeps dispatch open for extension while maintaining a central registry.

### 5. Process Manager owns isolation and lifecycle

The Process Manager owns worker process lifecycle:

- `fork()` creation;
- PID and name tracking;
- slot allocation;
- dynamic process-table expansion;
- non-blocking process reaping;
- graceful shutdown;
- forceful escalation for unresponsive processes;
- process count telemetry.

The Work Manager decides how many workers to start and what context to provide.

The Process Manager does not interpret work payloads or queue entries.

This separation is required because:

- queue failures are transport or framing concerns;
- worker failures are process lifecycle concerns;
- work failures are handler concerns;
- PSMGR state is not shared automatically with forked workers.

### 6. Worker pool sizing is separate from queue capacity

Queue capacity and worker count solve different problems:

- ring-buffer size limits how much work or how many entries can be buffered;
- minimum worker count defines the normal consumer pool;
- maximum worker count defines the upper execution capacity;
- active worker count describes the current pool state.

They must not be conflated:

- a larger queue does not create workers;
- more workers do not expand queue capacity;
- worker restart does not recreate the queue;
- queue destruction should stop workers before destroying the queue.

Queue capacity and worker pool limits should be exposed in separate configuration and telemetry fields.

### 7. Queue shutdown is an ordered lifecycle

Subsystem shutdown must follow this order:

```text
stop process creation
  -> mark queue as destroying
  -> signal/stop consumer workers
  -> reap workers
  -> wait for consumer loops to stop
  -> destroy queue
  -> free contexts
  -> destroy process supervisor
  -> clear registry and telemetry state
```

The current top-level teardown order is conceptually similar, but future control operations must enforce the same discipline.

Workers must not be destroyed while their queue consumer is reading or while an entry is being freed.

### 8. Producers and consumers maintain bounded ownership

A producer should:

- validate its payload;
- copy the payload into the framed entry;
- write the entry once;
- release its local buffer.

A consumer should:

- receive an allocated entry buffer;
- validate the complete entry;
- dispatch a payload pointer for the handler;
- free the entry after dispatch returns;
- report or record handler failure.

The current queue API allocates an entry for `queue_read()` and requires the consumer to free it. This ownership model must remain documented and tested.

### 9. Payloads are work-specific data, not executable code

Payloads should contain serialized work parameters, binary structures, or bounded text.

Payloads must never contain shell commands or executable code that Niuchacz automatically passes to a shell.

Future work types should define:

- payload layout;
- expected minimum and maximum size;
- endianness or native-layout rules;
- validation rules;
- resource ownership;
- result reporting.

### 10. The queue is asynchronous by default

The queue should be used for asynchronous work that can outlive the request that created it.

It is not suitable for every operation:

- control snapshot reads should be synchronous and local;
- process scaling decisions should execute in the main/authorized process;
- configuration changes must synchronize with subsystem state;
- service shutdown should not be represented as ordinary queued work.

Future queued jobs may be synchronous only if the caller explicitly waits for a result through a separate request/result mechanism.

The current Work Manager API does not provide result correlation. It may be added later using:

- a unique request ID;
- a result queue;
- a callback or response slot;
- a request timeout;
- a status and error code.

No result correlation should be added by placing a client socket descriptor or process-global pointer in a queue payload.

### 11. Multiple specialized queues may exist later

The initial queue is a general shared work pipeline. Future specialization may use separate queues for:

- packet capture;
- database writes;
- database reads;
- telemetry export;
- administrative jobs;
- scheduled maintenance;
- high- and low-priority work.

Even if specialized queues are introduced, they should share the following principles:

- a framed entry format;
- a bounded payload;
- explicit ownership rules;
- Work Manager or dedicated scheduler dispatch;
- monitored depth and throughput;
- graceful teardown;
- testable registration and error paths.

The initial implementation should not create several unrelated queue APIs. It should first stabilize the common queue contract.

## Consequences

### Positive

- producers do not need to manage worker PIDs or execution details;
- work handlers can be added through descriptors;
- workers are isolated from the main process;
- queue state is common to all work producers;
- process supervision is independent from work implementation;
- future packet, database, and telemetry jobs can use the same mechanism;
- work throughput can be measured and improved independently;
- queue depth and worker count can be monitored separately;
- process failures are contained by PSMGR;
- queue consumers can be restarted or scaled in a controlled manner.

### Negative

- every work entry requires copying and framing;
- queueing without a result mechanism is unsuitable for synchronous RPC;
- payload validation is repeated for every work type;
- worker handlers execute in forked processes and may have process-local state only;
- queue capacity and worker count can become incorrectly tuned;
- shutdown and queue destruction require careful ordering;
- dynamic worker changes require synchronization with PSMGR and the ring buffer;
- a malformed payload or a panicking handler can affect an isolated consumer;
- a missing result mechanism makes completion tracking more complex.

### Risks

| Risk | Mitigation |
|---|---|
| Queue entry is malformed | Validate magic, payload size, work name, and entry length before dispatch |
| Work name is unknown | Reject it at enqueue time and report unknown work during consumer recovery |
| Worker crashes during work | PSMGR reaps the process and updates active worker telemetry |
| Queue fills under load | Return bounded queue status, tune ring size, and add backpressure or metrics |
| Queue is destroyed before workers stop | Introduce an ordered teardown sequence and use `QUEUE_RET_DESTROYING` |
| Work handler blocks forever | Add handler timeout or worker restart policy in a later phase |
| Payload contains unsafe or invalid data | Define payload validation per work type and enforce size limits |
| Consumer count exceeds PSMGR capacity | Validate pool limits before spawning and expand PSMGR intentionally |
| Registry is modified unsafely | Register work types during initialization or synchronize registry access |
| Producer and consumer disagree on memory ownership | Document and test allocation/free ownership in queue APIs |
| Request waits forever for a result | Add a request ID and timeout before introducing synchronous queue RPC |

## Alternatives Considered

### Alternative: Direct function calls

Rejected as the core architecture.

Direct callback execution would couple producers to implementations and would not naturally provide worker isolation or backpressure.

It may still be used inside a work handler or for small synchronous operations.

### Alternative: One OS thread per work item

Rejected.

Threads would share the daemon address space and would not provide the same isolation as worker processes. They would also require careful synchronization of queues, SQLite handles, signal state, and telemetry.

Forked workers are preferred in the current architecture because process isolation is already a project requirement.

### Alternative: One queue per work type

Rejected for the initial implementation.

Separate queues could simplify routing but would increase lifecycle, telemetry, memory, and scheduling complexity. A single framed queue with a work-name registry is simpler and provides a stable base.

Specialized queues may be introduced later if one work type dominates capacity or requires different quality-of-service properties.

### Alternative: Worker processes polling a directory or database

Rejected.

Polling would add latency and external storage dependencies. The shared in-process ring buffer is faster and provides explicit framing and queue lifecycle.

A database or filesystem can be used for durable work later, but not as the primary live execution queue.

### Alternative: Zero-copy queue payload pointers

Rejected for the initial implementation.

Pointer-only payloads would not be safe across process boundaries and allocation lifetimes. Copying framed entries is more robust and matches the current queue API.

Future shared-memory or zero-copy mechanisms must define ownership, alignment, lifetime, and cleanup explicitly.

### Alternative: Dynamic thread/worker pool with no queue

Rejected.

Without a queue, producers would need to find an available worker or maintain their own scheduling state. The queue already provides buffering and decoupling.

### Alternative: JSON or text as every queue payload

Rejected.

JSON or text should be used at external interfaces. Internal queue payloads should use a work-specific binary or structure format that is bounded and validated.

JSON parsing on every queue entry would add unnecessary overhead and error paths.

## Required Queue Contract

The queue contract should document:

- entry framing;
- maximum entry size;
- producer ownership;
- consumer ownership;
- timeout behavior;
- `QUEUE_RET_ERROR` behavior;
- `QUEUE_RET_TIMEOUT` behavior;
- `QUEUE_RET_DESTROYING` behavior;
- producer and consumer registration;
- behavior when the queue is full or full status is not returned immediately;
- behavior during destruction;
- free and allocation responsibilities;
- thread or process usage restrictions.

This contract should be enforced in unit and integration tests.

## Required Work Descriptor Contract

Every work descriptor should define:

- unique work name;
- maximum work-name length;
- handler function;
- minimum payload size;
- maximum payload size;
- whether payload is optional;
- return status semantics;
- whether the work is idempotent;
- whether it is safe to retry;
- whether it can run concurrently;
- whether it requires a database or network resource;
- shutdown behavior.

## Telemetry

The queue-centric implementation should expose telemetry for:

- active workers;
- total spawned workers;
- registered work types;
- work entries enqueued;
- work entries consumed;
- unknown work names;
- malformed entries;
- queue depth;
- queue write failures;
- queue read failures;
- work handler success;
- work handler failures;
- worker crashes;
- worker restarts;
- queue teardown state.

Telemetry should distinguish queue throughput from worker health. A queue may be healthy while all workers are busy or failed.

## Testing Requirements

### Queue tests

- create and destroy a queue;
- write and read one framed entry;
- write and read a payload larger than the ring size;
- read under timeout;
- read during destruction;
- simultaneous producers and consumers;
- malformed framing;
- consumer registration and teardown;
- producer registration and teardown;
- repeated allocation and free cycles;
- no memory or descriptor leaks.

### Work Manager tests

- initialize and destroy the Work Manager;
- register a work descriptor;
- reject duplicate names;
- reject invalid descriptors;
- reject payload null or invalid length combinations;
- enqueue valid work;
- reject unknown work;
- reject oversized work names;
- dispatch `NO_OP`;
- dispatch a custom test handler;
- start the minimum worker count;
- preserve registry state until teardown;
- destroy workers before destroying the queue.

### Process Manager tests

- initialize process table;
- spawn worker;
- reap exited worker;
- detect signaled worker;
- expand process table;
- avoid slot reuse bugs;
- terminate workers gracefully;
- force kill unresponsive workers;
- stop all workers during shutdown.

### Integration tests

- producer enqueues work, worker consumes it, and status is observed;
- queue destruction wakes consumers;
- worker crashes without crashing the daemon;
- worker is reaped and telemetry is updated;
- ring-buffer size changes are applied safely;
- worker pool restart preserves queue lifecycle;
- malformed work entry cannot execute a handler;
- no work entry is lost during worker shutdown unless explicit policy allows rejection.

## Implementation Notes

### Initial implementation

The initial implementation should:

- maintain one shared ring-buffer queue;
- maintain a fixed work descriptor registry;
- start configurable minimum workers;
- preserve dynamic PSMGR table expansion;
- keep `NO_OP` as a built-in work;
- frame work entries with `WorkMessageHeader_t`;
- validate all fields before dispatch;
- expose queue and work state through telemetry;
- implement ordered teardown.

### Future implementation

Future work may add:

- asynchronous result correlation;
- queue priority levels;
- multiple specialized queues;
- dynamic worker scaling;
- work retry policy;
- dead-letter entries;
- queue backpressure;
- bounded work deadlines;
- durable queue storage;
- metrics for latency and wait time;
- health-based worker replacement.

These features must preserve queue framing and ownership rules rather than bypassing the Work Manager.

## Documentation Updates

Changes to queue or work behavior must update:

- `README.md`;
- `docs/remote.md`;
- `src/workmgr/workmgr.h`;
- `src/psmgr/psmgr.h`;
- queue API documentation;
- work descriptor examples;
- telemetry documentation;
- shutdown and failure tests.

## Conclusion

Niuchacz should be designed as a queue-centric system:

- the queue owns buffering and decoupling;
- the Work Manager owns named work registration and dispatch;
- the Process Manager owns worker process isolation and lifecycle;
- work handlers own work-specific behavior;
- the main process owns configuration and coordinated shutdown.

This division allows Niuchacz to scale work execution independently of the daemon control flow while preserving a small, explicit set of system responsibilities.
