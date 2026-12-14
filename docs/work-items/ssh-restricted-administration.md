# SSH Restricted Administration

- **Type:** Feature
- **Status:** Not implemented
- **Priority:** Medium
- **Components:** SSH, `niuchaczctl`, Unix sockets, systemd

## Problem

The current CLI works locally and through root-only socket access. It does not yet provide a documented restricted SSH user or forced-command access model.

## Requirements

- add a dedicated Niuchacz administration account or use a dedicated key-based account;
- restrict SSH keys to `/usr/bin/niuchaczctl` through `authorized_keys`;
- disable shell, forwarding, agent forwarding, X11 forwarding, and PTY where appropriate;
- validate arguments in `niuchaczctl` even under forced-command SSH;
- support read-only commands over SSH;
- isolate lifecycle operations behind explicit systemd authorization;
- document key creation and account setup.

Example policy:

```text
restrict,command="/usr/bin/niuchaczctl",no-port-forwarding ssh-ed25519 AAAA... niuchacz-admin
```

## Acceptance Criteria

- SSH can run `niuchaczctl status` and `niuchaczctl workers`;
- the restricted account cannot open an interactive shell;
- forwarding options are disabled for the administrative key;
- shell metacharacters cannot escape CLI validation;
- socket permissions allow the intended SSH account or group;
- lifecycle operations require separate authorized systemd access.

## Tests

- SSH read-only command;
- interactive shell rejection;
- forwarding rejection;
- unknown command rejection;
- argument injection rejection;
- missing socket handling;
- missing SSH key handling;
- reverse/port forwarding rejection.
