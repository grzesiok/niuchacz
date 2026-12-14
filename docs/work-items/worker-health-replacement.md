# Worker Health and Replacement

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Medium
- **Components:** PSMGR, Work Manager, telemetry

## Problem

PSMGR detects exited workers, but Work Manager does not implement an explicit desired-state replacement policy.

## Requirements

- distinguish normal worker exit from crash or shutdown;
- define whether an unexpected worker exit is replaced;
- set a minimum pool replacement policy;
- define retry limits and replacement delay;
- prevent replacement during daemon shutdown;
- update PSMGR and Work Manager telemetry consistently;
- expose worker exit reason where safe.

## Acceptance Criteria

- a crashed consumer is removed from PSMGR state;
- a replacement is created if desired pool policy requires one;
- repeated rapid crashes do not create an infinite restart loop;
- shutdown does not start replacement workers;
- normal worker exits are logged distinctly from crashes;
- telemetry reports active, spawned, exited, and replacement counts.

## Tests

- normal exit;
- SIGTERM exit;
- SIGKILL crash;
- repeated crash;
- crash during shutdown;
- replacement success;
- replacement failure;
- fork failure;
- minimum pool recovery;
- maximum pool behavior.
