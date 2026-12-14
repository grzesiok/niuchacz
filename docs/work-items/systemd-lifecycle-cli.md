# Systemd Lifecycle CLI

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Medium
- **Components:** `niuchaczctl`, systemd unit

## Problem

`niuchaczctl` currently exposes read-only control commands only. Service lifecycle operations are not implemented.

## Commands

```bash
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
niuchaczctl is-active
niuchaczctl status-service
```

## Requirements

- lifecycle commands must delegate to absolute `/bin/systemctl` or its configured path;
- stop, restart, reload, and status operations must not be handled through the control socket;
- privileged operations must use a narrow authorization mechanism;
- `su root -c` must remain a manual workaround, not the permanent privilege model;
- lifecycle command output and exit codes must be predictable;
- `reload` must not be advertised until reload semantics are defined.

## Suggested Mapping

```text
stop           -> systemctl stop niuchacz
restart        -> systemctl restart niuchacz
reload         -> systemctl reload niuchacz
is-active      -> systemctl is-active niuchacz
status-service -> systemctl status --no-pager niuchacz
```

## Acceptance Criteria

- stop, restart, and reload use systemd rather than direct daemon signals;
- unauthorized users cannot stop or restart the service;
- status commands return a documented exit code;
- systemctl failures produce useful CLI errors;
- lifecycle operations are logged through systemd/journal and, optionally, `niuchaczctl` audit logging.

## Tests

- active status;
- inactive status;
- failed status;
- stop;
- restart;
- reload behavior once implemented;
- missing systemctl;
- permission denial;
- service name not found;
- timeout or failed start.
