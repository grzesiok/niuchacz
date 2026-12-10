# ADR 0001: Remote and Local Service Control

- **Status:** Proposed
- **Date:** 2026-12-07
- **Related design:** [`docs/remote.md`](../remote.md)
- **Owners:** Niuchacz maintainers
- **Decision scope:** Local command transport and service lifecycle integration

## Context

Niuchacz is a Linux/POSIX system service that currently runs under systemd and has no dedicated command interface for querying or administering the daemon at runtime.

The project has several mechanisms that need to be visible or controllable:

- the Work Manager;
- the Process Manager;
- queue and ring-buffer state;
- registered work types;
- active and total worker processes;
- telemetry values;
- systemd service lifecycle;
- future runtime operations, such as worker scaling.

Administrators need a consistent interface that works both locally and over SSH. SSH is already a suitable transport for remote access and provides authentication and encryption. However, Niuchacz must not become an SSH server itself or expose an additional public TCP control service.

There are also architectural boundaries that should be preserved:

- systemd owns service start, stop, restart, and daemon lifecycle;
- the daemon owns runtime snapshots and isolated worker state;
- arbitrary shell command text must never be executed by the daemon;
- a control interface should be optional and should not delay or destabilize packet-processing work;
- telemetry should remain available for monitoring while control operations remain separately authorized.

## Decision

Niuchacz will use a Bash command-line client, a Unix control socket, an optional Unix telemetry socket, and systemd for service lifecycle operations.

### 1. CLI client

A Bash script named `niuchaczctl` will be installed at:

```text
/usr/bin/niuchaczctl
```

The script is the only public command interface expected by administrators and automation.

It will:

- validate command names and arguments;
- connect to local Unix sockets;
- format text or JSON responses;
- return documented exit codes;
- avoid executing user input as shell code;
- delegate service lifecycle operations to systemd;
- work transparently when invoked locally or through SSH.

A Bash script is preferred over a compiled C client because the initial protocol is simple, client formatting can evolve independently of daemon compilation, and Bash is suitable for SSH automation and wrappers.

### 2. Local control transport

Runtime control commands will use a Unix stream socket:

```text
/run/niuchacz/control.sock
```

The socket will be created and removed by the daemon or systemd runtime-directory infrastructure.

The control protocol will initially use newline-delimited text commands. A JSON response mode will be added when stable automation clients require it.

The control socket will support read-oriented commands such as:

```text
ping
status
workers
workmgr
telemetry
```

The daemon will parse these commands explicitly. Unknown commands, malformed arguments, oversized requests, and unsupported operations will be rejected.

The socket will not support arbitrary process execution or shell commands.

### 3. Main control loop integration

The control listener will be integrated into `main.c` or into a dedicated control module that is called by the main service loop.

The initial implementation may periodically call:

```c
control_periodic_check();
```

A later implementation should use `poll()` or a comparable mechanism so that control requests do not depend on `usleep(250000)` latency.

The control implementation must:

- limit request and response sizes;
- close client connections cleanly;
- avoid blocking indefinitely;
- avoid adding an unbounded number of threads;
- preserve socket state during daemon shutdown;
- serialize access to Work Manager and Process Manager snapshots.

### 4. Work and process snapshots

Status operations will not read child-process memory or rely on forked worker copies.

The Process Manager will expose an explicit snapshot API. The snapshot will contain:

- process slot;
- PID;
- process name;
- active state;
- active worker count;
- process table capacity.

The Work Manager will expose an explicit snapshot API containing:

- ring-buffer size;
- minimum consumer count;
- maximum consumer count;
- active consumer count;
- registered work count;
- queue status available for future implementation.

Snapshot APIs will be synchronized and will be callable from the main process without racing `waitpid()`, process creation, or worker teardown.

### 5. Telemetry transport

Telemetry will use a separate Unix socket:

```text
/run/niuchacz/telemetry.sock
```

The telemetry socket is a read-only monitoring endpoint. It will expose metric names and values in the existing JSON telemetry format.

The control socket is intended for a broader administration surface. Keeping telemetry separate allows:

- narrower permissions;
- independent read-only access;
- independent failure handling;
- a dedicated monitoring integration;
- future filtering and watch modes.

The current `/tmp/niuchacz-monitor.sock` endpoint is transitional and will be moved to the systemd runtime directory.

### 6. Remote access

SSH is the standard remote transport.

Example usage:

```bash
ssh host niuchaczctl status
ssh host niuchaczctl workers
ssh host niuchaczctl telemetry get psmgr.status
```

Niuchacz itself will not implement SSH or listen on a public TCP control port.

For restricted SSH administrators, `authorized_keys` may use a forced command that invokes only `niuchaczctl`:

```text
restrict,command="/usr/bin/niuchaczctl" ssh-ed25519 AAAA... niuchacz-admin
```

The Bash client will perform its own validation even when SSH has restricted the forced command.

### 7. Service lifecycle ownership

The following operations belong to systemd:

```bash
niuchaczctl stop
niuchaczctl restart
niuchaczctl reload
niuchaczctl is-active
niuchaczctl status-service
```

Their Bash wrappers must delegate to `systemctl`:

```text
niuchaczctl stop          -> systemctl stop niuchacz
niuchaczctl restart       -> systemctl restart niuchacz
niuchaczctl reload        -> systemctl reload niuchacz
niuchaczctl is-active     -> systemctl is-active niuchacz
niuchaczctl status-service -> systemctl status niuchacz
```

The daemon control socket will not expose `stop`, `restart`, or `shutdown` operations.

Privileged lifecycle operations may use a narrow `sudo` or polkit policy. Administrators must not receive unrestricted root shell access as a consequence of using the CLI.

### 8. Reload semantics

The current systemd unit contains:

```ini
ExecReload=/bin/kill -HUP $MAINPID
```

The current `main.c` does not handle `SIGHUP` explicitly.

Therefore, `niuchaczctl reload` is not considered implemented until reload semantics are chosen and verified.

The accepted reload options are:

1. Implement a safe in-process configuration reload for fields that are explicitly supported at runtime.
2. Map `reload` to a documented restart through systemd.
3. Remove the reload command and `ExecReload` entry while configuration reload is unsupported.

Option 1 is preferred only for fields that can be changed without restarting or corrupting existing subprocess and queue state.

### 9. Permissions

The runtime directory and sockets should use controlled ownership and permissions.

Recommended initial values:

```text
/run/niuchacz/          0750 root:<administrators>
control.sock            0660 root:<administrators>
telemetry.sock          0660 root:<monitoring-or-administrators>
```

The exact group names must be configurable or documented during packaging.

Socket permissions must complement, not replace, protocol validation and application authorization. If peer credential validation is needed, Linux `SO_PEERCRED` may be used to check UID and GID.

### 10. Protocol and exit behavior

The initial control response will begin with a status code:

```text
OK
PONG
```

or:

```text
ERROR=INVALID_ARGUMENT
MESSAGE=worker count must be positive
```

Future JSON mode may return:

```json
{
  "ok": true,
  "command": "status",
  "result": {}
}
```

Recommended Bash exit codes:

| Code | Meaning |
|---:|---|
| 0 | Success |
| 1 | Operational failure |
| 2 | Invalid CLI syntax or arguments |
| 3 | Socket, daemon, or resource unavailable |
| 4 | Permission denied |
| 5 | Invalid daemon response |

### 11. Incremental implementation

The implementation will proceed in independent stages:

1. Add Unix control socket and `ping`.
2. Add `status`, `workers`, and `workmgr` snapshots.
3. Add the read-only telemetry socket and telemetry commands.
4. Configure SSH restrictions and socket permissions.
5. Add systemd wrapper commands for lifecycle operations.
6. Add JSON output and automation-oriented filtering.
7. Add runtime worker scaling and mutating operations.
8. Add audit logging only after read and lifecycle operations are stable.

Worker scaling is not part of the initial decision and must be implemented only after snapshot synchronization and PSMGR lifecycle behavior are proven.

## Alternatives Considered

### Alternative: TCP control socket

A TCP socket was rejected for the initial implementation.

Reasons:

- a public TCP listener increases the attack surface;
- authentication and TLS would add protocol and dependency requirements;
- SSH already provides encrypted remote transport;
- Unix sockets provide suitable local permissions and peer credentials.

A TCP API may be reconsidered in a future major revision if genuinely remote applications need direct access without SSH.

### Alternative: Implement SSH inside the daemon

Rejected.

Reasons:

- incompatible with the daemon's narrow process responsibility;
- duplicate SSH authentication and key management;
- larger attack and code surface;
- unnecessary because the host already has an SSH daemon in the supported deployment model.

### Alternative: Direct signals without systemd

Rejected.

Reasons:

- bypasses systemd dependency and restart policy;
- provides weaker operational consistency;
- makes service lifecycle behavior harder to audit;
- reintroduces PID discovery and signal handling concerns in Bash.

### Alternative: REST API

Rejected for the initial implementation.

Reasons:

- requires HTTP server and routing infrastructure;
- requires authentication and TLS or reverse-proxy configuration;
- is not necessary for SSH-based administration;
- adds API versioning and request-state complexity.

A REST API may be reconsidered for external monitoring or non-SSH automation later.

### Alternative: D-Bus

Rejected for the initial implementation.

Reasons:

- system bus authorization is often more complex for headless deployments;
- it introduces D-Bus dependency and polkit integration;
- it does not offer a significant advantage for a Bash control client;
- Unix sockets and systemd already cover the primary use cases.

### Alternative: Compile a C control client

Rejected for the initial CLI.

Reasons:

- a compiled client is more difficult to adapt during early protocol changes;
- the Unix socket exchange can be handled by existing utilities or a small library;
- Bash is sufficient for validation, formatting, and systemd delegation;
- protocol complexity belongs in the daemon rather than in a separate binary.

### Alternative: A Bash script that directly connects to the application

The script is allowed to connect to Unix sockets, but it must not serve as the implementation of authentication or daemon protocol validation.

The daemon will enforce command limits and the script will enforce user-friendly argument handling and output formatting.

## Consequences

### Positive

- remote access can use existing SSH infrastructure;
- no public TCP control port is required;
- local and remote administration use the same CLI;
- telemetry can be separated from control operations;
- systemd remains responsible for service lifecycle;
- arbitrary shell execution is avoided;
- the protocol can evolve without changing a compiled C client;
- read-only operations can be implemented before runtime mutations;
- automation can later receive JSON responses.

### Negative

- Unix socket support must be implemented in C;
- a socket client dependency such as `socat` or `nc -U` is required by the Bash script;
- separate permissions and runtime directories must be installed;
- SSH key restrictions must be configured and documented;
- text protocol compatibility must be maintained if JSON is added;
- live process snapshots require synchronization with PSMGR;
- lifecycle wrappers require elevated systemd access or policy exceptions;
- reload cannot be implemented safely until configuration reload semantics are designed.

### Risks

| Risk | Mitigation |
|---|---|
| An attacker sends malformed or oversized commands | Limit input length, validate names and arguments, and close invalid connections |
| Control socket creation fails | Make startup fail explicitly or degrade to telemetry-only behavior; log the reason |
| Socket permissions are too permissive | Use `0750` runtime directories and `0660` socket modes with a dedicated group |
| Stale socket blocks restart | Use `unlink()` only during controlled initialization/shutdown and validate socket state |
| Worker snapshot races process reaping | Add synchronized snapshot APIs used only by the main process |
| `SIGHUP` accidentally terminates the daemon | Do not define reload support until `SIGHUP` is explicitly handled |
| Shell injection enters the CLI | Quote arguments, avoid `eval`, never pass client text to `sh -c` |
| Control operations block packet processing | Use non-blocking poll, bounded requests, and no expensive synchronous operations |
| systemd wrappers are over-privileged | Use narrow sudoers/polkit rules and restricted SSH keys |

## Security Requirements

The implementation must enforce:

- no shell command execution from socket input;
- command allowlists rather than general command dispatch;
- bounded request and response lengths;
- no plaintext secret transmission in command logs;
- controlled ownership and permissions for `/run/niuchacz`;
- authentication through SSH or a future socket authorization mechanism;
- narrow privileged sudoers or polkit rules for systemctl operations;
- documented privilege boundaries;
- audit logs for mutating operations;
- code that treats socket name and file permissions as untrusted surfaces.

## Testing Requirements

At minimum, implementation must cover:

- socket start and shutdown;
- stale socket recovery;
- `ping` command;
- status snapshot consistency;
- worker snapshot consistency;
- missing and malformed worker data;
- telemetry socket availability;
- unknown command rejection;
- oversized and malformed command rejection;
- concurrent clients;
- client disconnect during response;
- permission denial;
- SSH forced-command restrictions;
- systemctl wrapper exit codes;
- graceful stop while control clients are connected;
- no descriptor or memory leaks after repeated connections.

## Documentation Requirements

Implementation work must keep the following documentation synchronized:

- `README.md`;
- `docs/remote.md`;
- systemd unit comments or unit documentation;
- CLI `--help` output;
- protocol documentation;
- sudo/polkit configuration examples;
- socket permission setup;
- test instructions.

## Future Revisions

This ADR should be amended if the project adds:

- runtime worker scaling;
- a mutating control protocol;
- TCP or HTTP transport;
- built-in authentication;
- TLS or mTLS;
- dynamic configuration reload;
- REST or GraphQL APIs;
- protocol version negotiation;
- separate control-plane and data-plane permissions;
- external monitoring integrations.
