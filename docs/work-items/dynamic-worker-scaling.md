# Dynamic Worker Scaling

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Medium
- **Components:** Work Manager, PSMGR, control socket, `niuchaczctl`

## Problem

Work Manager stores minimum and maximum consumer counts, but it does not expose a safe runtime operation for changing the active worker count.

## Commands

```bash
niuchaczctl workers set <count>
iuchaczctl workers start <count>
iuchaczctl workers stop <pid>
iuchaczctl workers restart <pid>
```

## Requirements

- worker changes are initiated in the main process;
- enforce configured minimum and maximum limits;
- synchronize pool state with PSMGR;
- stop workers with `SIGTERM` before escalation;
- never destroy queue state while workers are active;
- prevent concurrent scale operations from over-creating or duplicate-counting workers;
- return success and failure status through the control protocol;
- update active worker telemetry after PSMGR success.

## Acceptance Criteria

- target count within limits changes the active worker pool;
- target count below minimum is rejected;
- target count above maximum is rejected;
- stopping an unknown PID is rejected;
- stopping active work avoids active queue corruption;
- worker restart creates exactly one replacement;
- scaling during shutdown is rejected;
- snapshot and telemetry agree with PSMGR state.

## Tests

- scale up;
- scale down;
- duplicate scale request;
- concurrent scale requests;
- minimum boundary;
- maximum boundary;
- unknown PID;
- worker crash during scale;
- scale during shutdown;
- queue activity during scale;
- PSMGR slot expansion;
- telemetry consistency.
