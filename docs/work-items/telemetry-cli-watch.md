# Telemetry CLI Filtering and Watch Mode

- **Type:** Feature
- **Status:** Partially implemented
- **Priority:** Medium
- **Components:** `niuchaczctl`, telemetry socket

## Problem

The telemetry socket and basic CLI filtering exist, but telemetry watch mode and full filtering behavior need hardening and validation.

## Requirements

- support full telemetry snapshot output;
- support `telemetry list`;
- support `telemetry get <list|key>`;
- support `telemetry watch <list|key>`;
- require `jq` only for list/get/watch filtering;
- handle missing metrics;
- handle invalid JSON;
- handle daemon and socket timeouts;
- exit cleanly on `SIGINT`;
- avoid shell-dependent watch loops in the daemon.

## Acceptance Criteria

- `telemetry list` lists metric lists and entry counts;
- `telemetry get psmgr.status` prints only that list;
- `telemetry get psmgr.active_count` prints only that key;
- unknown list/key returns a non-zero exit code;
- watch mode refreshes at a defined interval;
- Ctrl+C restores terminal state and exits without a stray process;
- raw telemetry JSON remains available where requested;
- missing `jq` produces a clear dependency error.

## Tests

- full snapshot;
- valid list filter;
- valid key filter;
- unknown list;
- unknown key;
- missing socket;
- invalid telemetry JSON;
- oversized telemetry snapshot;
- Ctrl+C watch mode;
- refresh interval;
- no `jq` installed.
