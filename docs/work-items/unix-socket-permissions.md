# Unix Socket Permissions for `niuchaczctl`

- **Type:** Bug fix
- **Status:** Not implemented
- **Priority:** High
- **Components:** systemd, control socket, telemetry socket, `niuchaczctl`

## Problem

The control and telemetry sockets are currently owned by `root:root` with mode `0660`. Normal users cannot connect to them, and the runtime directory mode can prevent access before socket ownership is considered.

The following commands must work for authorized users without requiring every invocation to be run as root:

```bash
niuchaczctl ping
niuchaczctl status
niuchaczctl workers
niuchaczctl telemetry
```

## Proposed Solution

Create a dedicated administration or monitoring group, for example `niuchacz`.

Set runtime and socket ownership consistently:

```text
/run/niuchacz/                 root:niuchacz 0750
/run/niuchacz/control.sock     root:niuchacz 0660
/run/niuchacz/telemetry.sock   root:niuchacz 0660
```

Separate read-only telemetry access from privileged control operations if operational requirements require it.

The build/install process should create the group and add no users automatically. Distribution packaging may provide a post-install instruction for administrator enrollment.

## Requirements

- socket ownership must match the runtime directory model;
- normal authorized users must be able to use read-only commands;
- unauthorized users must receive a clear permission-denied result;
- socket permissions must be restored after daemon restart;
- stale sockets must not create permission or ownership ambiguity;
- systemd `RuntimeDirectory` and `RuntimeDirectoryMode` must be compatible with socket ownership;
- `chown` or `chmod` must happen after socket creation, not only in the unit file;
- test runs must not mutate the real `/run/niuchacz` directory.

## Acceptance Criteria

- a user in the administration group can run `niuchaczctl ping`;
- a user outside the group receives a controlled permission-denied CLI result;
- restarting the service recreates sockets with the same intended permissions;
- control and telemetry sockets have no world-readable or world-writable access;
- telemetry and control ownership can be configured independently if implemented separately;
- no root shell is required for read-only commands.

## Tests

- socket mode test;
- runtime directory mode test;
- authorized group connection test;
- unauthorized group connection test;
- daemon restart ownership test;
- stale socket removal test;
- root-user compatibility test;
- SSH forced-command user test.
