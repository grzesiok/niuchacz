# ADR 0003: Work Manager as the Central Message Processing Unit

- **Status:** Proposed
- **Date:** 2026-12-10
- **Deciders:** Niuchacz maintainers
- **Related architecture:** [`docs/adr/0002-queue-centric-execution.md`](0002-queue-centric-execution.md)
- **Related work items:** [`docs/work-items/`](../work-items/)

## Context

Niuchacz receives and produces work that must be decoded, routed, and executed in isolated worker processes. Producers need a stable API and must not depend on the internal implementation of every work type or worker process.

The queue provides reliable decoupling and framed transport, but queue entries require higher-level interpretation. The system needs one architectural owner for:

- work descriptor registration;
- work-name validation;
- frame construction and validation;
- queue producer/consumer setup;
- worker context creation;
- dispatch from queue entries to handlers;
- worker pool initialization and configuration;
- work-related telemetry;
- interaction with PSMGR for isolated execution;
- ordered Work Manager teardown.

The Work Manager must also provide a stable boundary for future components. Packet processing, database operations, control operations, and maintenance jobs should register work rather than placing implementation-specific conditions inside the queue consumer loop.

## Decision

The Work Manager (`workmgr`) will be the central message-processing unit of Niuchacz.

```text
External or internal producer
  |
  | named work and payload
  v
Work Manager
  |-- validates work name and payload
  |-- validates process-pool configuration
  |-- constructs the framed queue entry
  |-- writes to the shared queue
  |
  v
Queue consumer workers
  |-- read framed entries
  |-- validate envelope and payload size
  |-- ask Work Manager for a registered handler
  |-- execute work in a forked worker process
  |
  v
Registered Work Descriptor
```

The Work Manager is the central domain-routing component, while PSMGR is a subordinate process-lifecycle component and the queue is a subordinate transport component.

### 1. Work Manager owns the message contract

The Work Manager owns the public contract for queued work:

- `workmgr_enqueue_work()`;
- `WorkMessageHeader_t`;
- `WORKMGR_MESSAGE_MAGIC`;
- `WORKMGR_WORK_NAME_MAX`;
- work-name uniqueness;
- payload framing;
- payload size validation;
- registered work lookup;
- work handler dispatch;
- work-related telemetry.

The contract should remain separate from the generic queue API. Queue users should not construct `WorkMessageHeader_t` directly; they should use `workmgr_enqueue_work()`.

### 2. Work types are registered descriptors

Every work type must be represented by a `WorkDescriptor_t`:

```c
typedef int (*WorkProcess_fn)(const void *payload,
                              size_t payload_size);

typedef struct {
    const char *work_type_name;
    WorkProcess_fn work_process;
} WorkDescriptor_t;
```

Registration must be explicit:

```c
workmgr_register_work(&descriptor);
```

Registration rules:

- names must be non-empty;
- names must fit in `WORKMGR_WORK_NAME_MAX`;
- names must be unique;
- handlers must be non-null;
- registry capacity must be bounded;
- duplicate registration must be rejected;
- registration must be completed before normal queue production starts.

The built-in `NO_OP` work is a reference implementation and must not contain routing logic that belongs in `main.c` or PSMGR.

### 3. The queue consumer loop contains no domain routing

The Work Manager consumer loop is responsible for generic framing validation and handler lookup, but it must not grow a large switch statement or call modules by implementation name.

The required consumer behavior is:

```text
read queue entry
  -> validate entry size
  -> validate magic
  -> validate payload size
  -> validate work name
  -> find WorkDescriptor_t
  -> call work_process(payload, payload_size)
  -> free entry
```

Unknown work and malformed entries should be counted, logged, and rejected. They must not terminate the consumer process except under a severe or explicitly configured policy.

Domain behavior belongs to the registered handler, not to `i_workmgr_consumer_run_loop()`.

### 4. Work Manager owns worker contexts

Every queue consumer receives a `WorkContext_t` containing:

- the shared queue pointer;
- optional custom configuration;
- future work-specific context fields approved by the Work Manager.

Context instances must:

- outlive the worker process;
- be allocated and tracked by the Work Manager;
- be destroyed only after workers stop;
- not contain process-global pointers that are unsafe after `fork()`;
- not include client socket descriptors unless the protocol explicitly supports inherited descriptors;
- not expose mutable daemon state directly to untrusted work handlers.

Worker context ownership belongs to the Work Manager rather than PSMGR.

### 5. Work Manager owns pool policy

The Work Manager owns:

- minimum worker count;
- maximum worker count;
- active consumer count;
- initial pool start;
- future dynamic scaling decisions;
- worker count telemetry;
- policy around restarting missing consumers.

PSMGR owns process creation and cleanup but does not decide whether the desired worker count is 2 or 100.

A pool policy change must be atomic with respect to:

- worker spawning;
- worker termination;
- PSMGR process-table updates;
- queue lifecycle;
- Work Manager telemetry.

The initial implementation may support only fixed minimum and maximum values. Runtime scaling must be added after worker-state snapshots and synchronized PSMGR operations exist.

### 6. Work Manager owns queue lifecycle

The Work Manager creates and destroys the shared queue.

Its lifecycle order is:

```text
initialize PSMGR
  -> create queue
  -> register built-in work
  -> register configured work
  -> start minimum consumers
  -> begin queue production
```

Teardown order is:

```text
stop work production
  -> stop consumer workers through PSMGR
  -> wait for or force worker termination
  -> destroy the queue
  -> free worker contexts
  -> clear work registry
  -> reset counters
  -> destroy PSMGR
```

The queue must not be destroyed before workers are instructed to exit. A teardown operation should ensure that `QUEUE_RET_DESTROYING` is observed by remaining consumers.

### 7. Work Manager validates producers

Every call to `workmgr_enqueue_work()` must validate:

- queue availability;
- work name availability;
- work name length;
- payload pointer for non-zero payload;
- payload size limits;
- integer-width conversion;
- framed entry overflow;
- queue write completion;
- registered work existence.

The function must not silently accept an unknown work name or copy an overlong work name.

Current return values do not distinguish all queue states clearly. Future work should introduce stable public status codes or a separate result structure for:

- success;
- unknown work;
- invalid payload;
- payload too large;
- queue unavailable;
- queue timeout;
- queue full;
- queue destroying.

### 8. Work Manager owns work-result policy

The current API is fire-and-forget. It enqueues work but does not return handler result or completion status to the producer.

The initial implementation may remain asynchronous, but future implementations may add:

- request IDs;
- result envelopes;
- completion callbacks;
- response queues;
- timeout information;
- per-request status;
- retry counters.

Result correlation must not pass PSMGR process objects or live Unix socket descriptors as queue payload pointers.

Asynchronous work and synchronous control operations must remain separate concepts.

### 9. Work Manager is the integration boundary for modules

Future modules should integrate by registering a work descriptor rather than being embedded in `main.c`.

Examples:

```text
PACKET_CAPTURE
DATABASE_WRITE
DATABASE_QUERY
TELEMETRY_EXPORT
HEALTH_CHECK
CONTROL_STATUS
WORKER_SCALE
```

A module should provide:

- a work name;
- a handler;
- payload definition;
- validation rules;
- registration lifecycle;
- telemetry;
- shutdown behavior;
- tests.

It should not modify PSMGR directly unless PSMGR lifecycle is the only relevant operation. Even worker scaling is better represented as Work Manager policy that invokes PSMGR, rather than as a module directly manipulating PSMGR internals.

### 10. Work Manager telemetry is domain health

The Work Manager should expose:

- registered work type count;
- active consumer count;
- total spawned consumers;
- minimum and maximum worker limits;
- queue depth;
- entries enqueued;
- entries consumed;
- unknown work entries;
- malformed entries;
- handler success and failure;
- queue write failures;
- queue read failures;
- worker restart count.

PSMGR telemetry should remain process-health telemetry. Work Manager telemetry should remain work-routing and queue-health telemetry.

## Consequences

### Positive

- centralizes queue framing and work dispatch;
- gives all modules a common registration mechanism;
- avoids domain switches in the generic consumer loop;
- decouples producers from PIDs and worker internals;
- provides a stable place for work-related validation;
- makes module integration predictable;
- supports future asynchronous result handling;
- separates work health from process health;
- simplifies shutdown and pool lifecycle management.

### Negative

- Work Manager becomes a broad central dependency;
- work descriptors and global registry synchronization require design discipline;
- PSMGR and queue APIs can be bypassed accidentally;
- fire-and-forget work offers no completion response yet;
- `g_active_consumers` can diverge from PSMGR state if worker death handling is incomplete;
- dynamic worker scaling requires additional synchronization;
- module registration during runtime can race existing consumers;
- every work type adds payload validation and telemetry requirements.

### Risks

| Risk | Mitigation |
|---|---|
| Unknown work reaches a consumer | Validate at enqueue and reject unknown handlers at consume time |
| Malformed entry reaches a handler | Validate magic, size, work name, and payload boundaries |
| Work registry is modified unsafely | Register work during initialization or synchronize mutations |
| Registry name is overlong | Enforce `WORKMGR_WORK_NAME_MAX` and null termination |
| Handler crashes a worker | PSMGR detects and reaps the child; Work Manager records health policy |
| Worker count becomes inconsistent | Maintain synchronized pool snapshots and reconcile with PSMGR |
| Queue destruction happens too early | Stop workers and wait for them before queue destruction |
| Context is freed before worker teardown | Track contexts and destroy them only after worker completion |
| Queue entry payload is invalid | Require work-specific validation before handler invocation |
| A module bypasses Work Manager | Document Work Manager as the public queued-work boundary |

## Alternatives Considered

### Alternative: Main process directly calls handlers

Rejected.

Direct handler calls would remove process isolation and defeat the queue and worker pool model. It could still be used for cheap synchronous operations that are explicitly not queue work.

### Alternative: Each module creates its own worker pool

Rejected.

Separate pools would duplicate queue, context, PSMGR, telemetry, and teardown logic. The Work Manager is a better integration boundary.

### Alternative: Consumer loop receives raw work name and switches by string

Rejected as the long-term model.

A switch or a large `if` chain does not scale and couples the generic consumer loop to implementation modules. Descriptor registration provides a stable routing table.

### Alternative: Store function pointers in queue payloads

Rejected.

Function pointers are process-address assumptions and are unsafe across `fork()`. The queue should carry data and a work name, while the main process and consumers resolve registered handlers locally.

### Alternative: Execute arbitrary text as shell commands

Rejected.

Work names and payloads must identify bounded operations. Shell execution introduces injection, privilege, and process-control concerns that are incompatible with a worker framework.

### Alternative: Add HTTP routing directly to Work Manager

Rejected.

HTTP, SSH, and Unix socket transports belong in external interfaces. They should create framed work entries or synchronous snapshots; they should not become the Work Manager's routing registry.

## Testing Requirements

### Initialization tests

- invalid ring size is rejected;
- invalid worker limits are rejected;
- PSMGR initialization failure is handled;
- queue creation failure cleans up PSMGR;
- built-in work registration success is validated;
- worker pool startup failure cleans up queue and PSMGR.

### Registration tests

- valid work registration succeeds;
- duplicate work registration fails;
- null work is rejected;
- empty work name is rejected;
- null handler is rejected;
- name overflow is rejected;
- registry capacity is enforced.

### Dispatch tests

- valid entry invokes the correct handler;
- unknown work does not invoke a handler;
- malformed magic is rejected;
- invalid payload size is rejected;
- `NO_OP` executes successfully;
- payload pointer and payload size are correct;
- entry memory is freed after dispatch;
- consumer stays alive after malformed work.

### Pool tests

- minimum consumers are started;
- active consumer count is correct;
- spawn failure does not leave partial contexts unseen;
- maximum worker policy is enforced;
- worker context remains valid;
- worker exits do not corrupt queue state;
- Work Manager teardown stops all consumers.

### Integration tests

- main process enqueues work and a worker consumes it;
- process crash does not crash the main process;
- queue destruction wakes consumer workers;
- unknown work increments telemetry;
- malformed work increments telemetry;
- queue write failure has a deterministic status;
- Work Manager and PSMGR snapshots remain consistent.

## Implementation Guidance

The central dispatch logic should remain small and explicit.

Recommended implementation order:

1. Stabilize `WorkMessageHeader_t` validation.
2. Define work-specific payload contracts.
3. Synchronize work registry access.
4. Separate pool snapshot data from PSMGR details.
5. Add work enqueue status codes.
6. Add handler success/failure telemetry.
7. Add request/result correlation for synchronous work.
8. Add runtime descriptor registration only if synchronization is proven.
9. Add dynamic worker scaling only after PSMGR state snapshots exist.

## Documentation Requirements

Changes to Work Manager behavior must update:

- `src/workmgr/workmgr.h`;
- `src/workmgr/workmgr.c`;
- `README.md`;
- queue API documentation;
- work descriptor examples;
- telemetry names;
- remote-control status output;
- unit and integration tests.

## Conclusion

The Work Manager is the central message-processing unit of Niuchacz.

Its responsibilities are to:

- define and validate the queued work contract;
- register named work descriptors;
- route framed entries to handlers;
- create and maintain worker contexts;
- configure queue consumer pool policy;
- coordinate PSMGR for worker execution;
- expose work and queue health telemetry;
- ensure ordered teardown.

The queue transports work, PSMGR isolates and supervises processes, and work handlers implement domain behavior. The Work Manager binds these layers together.
