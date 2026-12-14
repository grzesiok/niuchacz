# Process-Shared Telemetry

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** High
- **Components:** telemetry, PSMGR, Work Manager, queue, workers

## Problem

Telemetry atomics protect threads sharing the same memory but do not make metrics visible across forked worker processes. Worker copies use copy-on-write memory until telemetry storage is placed in process-shared memory.

## Requirements

- allocate telemetry metrics in process-shared memory before workers are forked;
- ensure metric registration lifetime is owned by the main process;
- initialize atomic values in shared memory;
- preserve stable metric names and entry pointers after fork;
- support multiple forked processes updating the same counter;
- add worker-to-main aggregation if process-shared memory is not suitable for a metric;
- document gauge ownership for every process-shared gauge.

## Acceptance Criteria

- a forked process increment is visible to the parent process;
- multiple forked processes adding to one counter preserve every update;
- shared gauges follow a documented ownership rule;
- worker shutdown does not corrupt shared telemetry memory;
- telemetry teardown destroys shared storage only after all workers stop;
- snapshot export reads live process-shared values.

## Tests

- parent/child counter visibility;
- two or more workers update the same counter;
- gauge state in shared memory;
- worker crash during metric update;
- worker shutdown and cleanup;
- telemetry socket snapshot during worker updates;
- shared memory allocation failure;
- teardown before worker stop;
- teardown after worker stop.
