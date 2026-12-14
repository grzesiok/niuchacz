# Control and Telemetry Audit Logging

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Low
- **Components:** control socket, `niuchaczctl`, journald

## Problem

Control socket and lifecycle operations do not currently provide a complete administrative audit trail.

## Requirements

- log mutating operations through journal/syslog;
- include operation name and result;
- include peer UID/GID when available;
- include socket request timestamp;
- include requested and resulting process state for worker operations;
- never log secrets or arbitrary payload contents;
- avoid logging every high-frequency telemetry read if it creates unacceptable noise;

## Acceptance Criteria

- successful and rejected mutating operations appear in journald;
- peer identity is available for Unix socket clients;
- read-only operations have an explicitly documented logging level;
- sensitive payload data is not written to logs;
- audit log write failure does not crash the daemon;
- lifecycle operations are attributable through systemd journal records.

## Tests

- successful control operation;
- rejected control operation;
- permission denial;
- malformed command;
- worker mutation;
- peer credential unavailable;
- journal unavailable;
- payload containing sensitive text;
- repeated telemetry reads.
