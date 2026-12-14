# Control Protocol Hardening

- **Type:** Bug fix
- **Status:** Partially implemented
- **Priority:** High
- **Components:** control socket, `niuchaczctl`

## Problem

The control socket accepts bounded text commands, but it needs stronger protocol validation and lifecycle behavior before it is exposed to automation or SSH.

## Requirements

- reject unknown commands deterministically;
- reject duplicate or unsupported argument forms;
- reject overlong requests;
- reject embedded control characters;
- use a complete framing limit that includes newline and trailing data;
- reject multiple commands in one connection;
- close partial connections without leaving descriptors open;
- avoid blocking the main process for slow clients;
- validate peer credentials or group permissions where supported;
- define stable text protocol error codes;
- document protocol versioning.

## Recommended Responses

```text
OK
ERROR=UNKNOWN_COMMAND
ERROR=INVALID_ARGUMENT
ERROR=REQUEST_TOO_LONG
ERROR=PERMISSION_DENIED
ERROR=SERVICE_NOT_READY
ERROR=INTERNAL_ERROR
```

## Acceptance Criteria

- malformed input never changes application state;
- command parsing is allowlist-based;
- only `ping`, `status`, `workers`, `workers list`, and `workmgr` are accepted until additional commands are implemented;
- one connection cannot execute multiple commands;
- slow or disconnected clients do not block the daemon;
- all socket error paths close file descriptors;
- protocol behavior is covered by unit and integration tests.

## Tests

- unknown command;
- empty command;
- command without newline;
- overlong command;
- embedded newline;
- embedded NUL;
- trailing whitespace and carriage return;
- client disconnect;
- partial read;
- repeated connections;
- concurrent connections;
- peer permission denial.
