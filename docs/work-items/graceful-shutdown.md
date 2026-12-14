# Graceful Worker and Service Shutdown

- **Type:** Bug fix
- **Status:** Implemented in source; live systemd validation pending
- **Priority:** High
- **Components:** systemd, main loop, Work Manager, PSMGR, queue, telemetry

## Problem

The service previously remained in `stop-sigterm` until systemd sent `SIGKILL`. Shutdown ordering must guarantee that the queue, workers, control sockets, telemetry sockets, and process supervisor stop deterministically.

## Requirements

- mark the queue inactive before destroying it;
- wake blocked queue consumer workers;
- stop process creation before worker teardown;
- send `SIGTERM` to active workers;
- wait for a bounded grace period;
- reap workers before process-table destruction;
- escalate only remaining workers to `SIGKILL`;
- stop control socket before process teardown;
- stop telemetry thread and join it safely;
- remove Unix socket files during shutdown;
- ensure `workmgr_destroy()` is called once.

## Acceptance Criteria

- `systemctl stop niuchacz` completes normally;
- main process never reaches systemd's `SIGKILL` timeout;
- no worker remains active after shutdown completion;
- no zombie worker process remains;
- control and telemetry sockets are removed;
- queue state is destroyed after worker teardown;
- shutdown works under idle and queue-active states;
- shutdown does not deadlock in socket or queue condition-variable waits.

## Tests

- stop while idle;
- stop while queue is active;
- stop with telemetry client connected;
- stop with control client connected;
- stop with worker ignored SIGTERM;
- stop with worker already exited;
- repeated restart;
- repeated start/stop cycle;
- systemd stop timeout test;
- socket stale-file cleanup test;
- process-table teardown test.
