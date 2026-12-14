# Niuchacz

Niuchacz is a Linux/C multiprocess service framework for running isolated workers behind a shared work queue. It currently provides process supervision, dynamically sized process tracking, a shared ring-buffer queue, reusable data structures, telemetry, SQLite integration support, and systemd installation assets.

**Version:** 1.0.1  
**License:** GNU General Public License v3  
**Primary language:** C  
**Platforms:** Linux/POSIX

> The project is under active development. Some components are foundations for future network-processing features rather than fully connected end-user features.

## Overview

Niuchacz separates daemon lifecycle management, worker execution, telemetry, database access, and reusable algorithms:

```text
niuchacz.out
├── main process
│   ├── configuration loading
│   ├── service run loop
│   ├── signal handling
│   └── subsystem lifecycle management
├── Work Manager
│   ├── work registration
│   ├── named command dispatch
│   └── shared ring-buffer queue
├── Process Manager
│   ├── fork-based worker creation
│   ├── dynamically resized process table
│   └── worker lifecycle/reaping
├── Telemetry Manager
│   └── live JSON snapshots over a Unix socket
└── Database wrapper
    └── SQLite connection, execution, and transaction helpers
```

## Key Features

### Multiprocess work execution

The Work Manager:

- creates isolated queue-consumer processes with `fork()`;
- registers named work descriptors;
- transports framed work messages through a shared queue;
- dispatches registered handlers in worker processes;
- starts a configurable minimum worker pool;
- supports dynamic resizing of the Process Manager's worker table;
- includes a built-in `NO_OP` work descriptor.

### Shared queue

The queue implementation uses a shared ring buffer and supports multiple consumers. The ring buffer size is configurable and currently accepted limits are:

- minimum: 1 MiB;
- default: 512 MiB;
- maximum: 4 GiB.

The Work Manager enforces these limits in `main.c` before initialization.

### Process supervision

The Process Manager tracks worker PIDs and names, reaps exited processes with `waitpid()`, increases the process table when it reaches capacity, and performs graceful shutdown using `SIGTERM`, followed by `SIGKILL` for unresponsive workers.

### Telemetry

The telemetry subsystem provides:

- counters;
- gauges;
- incremental counters;
- named metric lists;
- live JSON snapshots;
- Unix socket export.

The default telemetry socket is currently:

```text
/run/niuchacz/telemetry.sock
```

The API is Unix-socket based. The telemetry socket thread accepts a connection and sends the current snapshot as JSON.

Example client-side access with a Unix-socket-capable tool:

```bash
nc -U /run/niuchacz/telemetry.sock
```

or:

```bash
socat - UNIX-CONNECT:/run/niuchacz/telemetry.sock
```

### Database support

The project embeds and builds its own SQLite source tree and exposes a small C database wrapper with:

- database opening and closing;
- prepared statement execution;
- bind parameters;
- result callbacks;
- transactions;
- error messages.

Database initialization is not currently part of the top-level `main.c` service flow.

### Reusable algorithm library

`libalgorithms` contains reusable C components:

- queue;
- binary search tree;
- doubly linked list;
- spinlock;
- timer;
- hash functions;
- HyperLogLog cardinality estimation;
- stream utilities;
- adaptive radix tree support;
- human-readable size parsing;
- telemetry.

## Repository Layout

```text
.
├── src/
│   ├── main.c                 # Main daemon entry point
│   ├── psmgr/                 # Process Supervisor Manager
│   ├── workmgr/               # Work Manager and work descriptors
│   ├── database/              # SQLite wrapper
│   └── tests/                 # Top-level unit tests
├── libalgorithms/
│   ├── src/                   # Shared algorithm implementations
│   ├── include/               # Public umbrella headers
│   └── tests/                 # Algorithm unit tests
├── sqlite/                    # Embedded SQLite source/build tree
├── scripts/
│   ├── release.sh             # SemVer release bump helper
│   ├── version.sh             # Snapshot version helper
│   └── bts_dataset_download.sh
├── sys/etc/
│   ├── niuchacz/              # System configuration
│   └── systemd/system/        # systemd service unit
├── docs/remote.md             # Remote-control implementation plan
├── Makefile.am
├── configure.ac
├── LICENSE
└── VERSION
```

## Requirements

A Linux/POSIX environment and the following build dependencies are required:

- C compiler with SSE4.2 support;
- GNU Autotools:
  - `autoconf`;
  - `automake`;
  - `libtool`;
  - `pkg-config`;
- POSIX threads;
- libpcap;
- OpenSSL/libcrypto;
- libconfig;
- Check unit-test framework;
- SQLite build dependencies;
- systemd for service installation.

Typical Arch Linux packages:

```bash
sudo pacman -S --needed base-devel autoconf automake libtool pkgconf check libpcap openssl libconfig
```

Package names may differ on Debian, Ubuntu, Fedora, or other distributions.

## Build

The build uses GNU Autotools and Libtool. It also builds the embedded SQLite shared library and `libalgorithms` as dependencies.

### Generate build files

From the repository root:

```bash
autoreconf --install
```

or:

```bash
autoreconf -fi
```

### Development build

The debug configuration enables `-g3` and defines `DEBUG_MODE`:

```bash
./configure --enable-debug --prefix=/usr --sysconfdir=/etc --localstatedir=/var
make -j"$(nproc)"
```

### Optimized build

The production configuration enables `-O3`:

```bash
./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var
make -j"$(nproc)"
```

### Build and run tests

Run the complete test suite:

```bash
make check
```

For verbose test output:

```bash
make check VERBOSE=1
```

To run the tests again after rebuilding:

```bash
make clean
make -j"$(nproc)"
make check
```

The suite includes both top-level service tests and `libalgorithms` tests:

- process manager;
- work manager;
- queue;
- binary search tree;
- spinlock;
- doubly linked list;
- timer;
- HyperLogLog;
- telemetry;
- size parsing;
- `NO_OP` work descriptor.

## Running

The service executable accepts a libconfig configuration file:

```bash
./niuchacz.out ./test_niuchacz.conf
```

or, after installation:

```bash
/usr/bin/niuchacz.out /etc/niuchacz/niuchacz.conf
```

The installed example configuration is:

```conf
// sys/etc/niuchacz/niuchacz.conf

WORKERS =
{
    min_count = 2;
    max_count = 4;
};

niuchacz =
{
    ring_buffer = "512MB";
};
```

### Configuration fields

| Field | Required | Description |
|---|---:|---|
| `WORKERS.min_count` | Yes | Number of queue consumers started during initialization |
| `WORKERS.max_count` | Yes | Maximum process-table/worker pool size |
| `niuchacz.ring_buffer` | No | Ring-buffer size as text, for example `512MB` or `1G` |
| `niuchacz.ring_buffer_bytes` | No | Ring-buffer size as an integer number of bytes |
| `niuchacz.ring_buffer_mb` | No | Ring-buffer size as an integer number of MiB |

Human-readable ring-buffer values are clamped to the supported range:

- at least 1 MiB;
- at most 4 GiB.

### Signals

The daemon currently handles:

- `SIGINT` — graceful shutdown;
- `SIGTERM` — graceful shutdown.

`SIGHUP` is not currently implemented in `main.c`. It must not be configured as a reload mechanism until reload behavior is explicitly implemented.

## Installation

Configure production paths and install:

```bash
./configure --prefix=/usr --sysconfdir=/etc --localstatedir=/var
make
sudo make install
```

The installation creates:

```text
/usr/bin/niuchacz.out
/etc/niuchacz/niuchacz.conf
/usr/lib/systemd/system/niuchacz.service
/var/lib/niuchacz
```

The exact `systemd` unit directory may be `/usr/lib/systemd/system` or `/lib/systemd/system`, depending on the distribution and configure result.

## systemd

The service unit is in:

```text
sys/etc/systemd/system/niuchacz.service
```

It currently contains:

```ini
[Unit]
Description=Niuchacz Multiprocess Packet Sniffer Daemon
After=network.target

[Service]
Type=simple
ExecStart=/usr/bin/niuchacz.out /etc/niuchacz/niuchacz.conf
User=root
ExecReload=/bin/kill -HUP $MAINPID
Restart=on-failure
KillMode=control-group

StateDirectory=niuchacz
ConfigurationDirectory=niuchacz

[Install]
WantedBy=multi-user.target
```

### Enable and start

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now niuchacz
```

### Service management

```bash
sudo systemctl status niuchacz
sudo systemctl stop niuchacz
sudo systemctl restart niuchacz
sudo journalctl -u niuchacz -f
```

Do not use `systemctl reload niuchacz` until `SIGHUP` reload behavior is implemented. At present, `HUP` handling is absent from `main.c` and must not be assumed to perform an in-process reload.

## Telemetry

The telemetry manager starts during daemon initialization and exposes a live JSON snapshot at:

```text
/run/niuchacz/telemetry.sock
```

The API is Unix-socket based. The telemetry socket thread accepts a connection and sends the current snapshot as JSON.

Example client-side access with a Unix-socket-capable tool:

```bash
nc -U /run/niuchacz/telemetry.sock
```

or:

```bash
socat - UNIX-CONNECT:/run/niuchacz/telemetry.sock
```

## Remote Control

Remote and local control is described in detail in:

```text
docs/remote.md
```

The proposed design uses:

- a Bash `/usr/bin/niuchaczctl` client;
- Unix sockets for local daemon communication;
- SSH for remote transport;
- systemd for service lifecycle operations;
- dedicated read-only telemetry access;
- optional text and JSON responses.

The remote-control interface is a design proposal and is not yet included in the current executable unless implemented in the source.

## Work Manager API

Core public operations are in `src/workmgr/workmgr.h`:

```c
int workmgr_init(size_t ring_buffer_bytes, int min_count, int max_count);
int workmgr_register_work(const WorkDescriptor_t *work);
int workmgr_start_consumers(void);
void workmgr_periodic_check(void);
int workmgr_enqueue_work(const char *work_type_name,
                         const void *payload,
                         size_t payload_size);
void workmgr_destroy(void);
```

Work handlers use:

```c
typedef int (*WorkProcess_fn)(const void *payload,
                              size_t payload_size);
```

A work descriptor contains:

```c
typedef struct {
    const char *work_type_name;
    WorkProcess_fn work_process;
} WorkDescriptor_t;
```

## Process Manager API

Core public operations are in `src/psmgr/psmgr.h`:

```c
int psmgr_init(int max_process_slots);
pid_t psmgr_spawn_worker(const char *name,
                         psmgr_worker_fn entry_point,
                         void *ctx);
void psmgr_periodic_check(void);
void psmgr_stop_all_workers(void);
void psmgr_destroy(void);
```

The process table can expand automatically when all existing slots are occupied.

## Development

### Autoreconf workflow

After modifying `configure.ac` or `Makefile.am`:

```bash
autoreconf -fi
./configure --enable-debug --prefix=/usr --sysconfdir=/etc --localstatedir=/var
make -j"$(nproc)"
make check
```

### Clean build

```bash
make distclean
./configure --enable-debug --prefix=/usr --sysconfdir=/etc --localstatedir=/var
make -j"$(nproc)"
make check
```

### Source formatting

No enforced formatter or lint configuration is present at the moment. New C code should follow the existing style:

- clear `i_<component>_<action>()` static helper names;
- explicit success/error constants;
- POSIX error checking;
- cleanup labels or centralized teardown;
- no unbounded string operations;
- allocation checks for every heap resource;
- no shell command execution for daemon control;
- telemetry updates after state changes.

## Versioning

The project version is stored in `VERSION`.

The release helper derives a SemVer bump from commit subjects:

- `feat!:` or breaking-change subjects: major;
- `feat:`: minor;
- `fix:` or `perf:`: patch;
- no matching commits: patch fallback.

Run:

```bash
./scripts/release.sh
```

The snapshot helper produces a date-qualified development version:

```bash
./scripts/version.sh
```

For example:

```text
1.0.1+20261207-SNAPSHOT
```

## Security Notes

- The daemon is currently designed to run as `root` in the example systemd unit.
- The current service has no dedicated control authentication layer.
- Telemetry uses `/run/niuchacz/telemetry.sock`, managed by the systemd runtime directory.
- Remote access should be implemented through SSH and Unix sockets rather than a public TCP control port.
- Shell command text must never be executed from a control socket.
- Service stop/restart/reload operations should be delegated to systemd.
- Unix sockets intended for administration should use controlled ownership, permissions, and optionally peer credential checks.

## Current Status

Implemented:

- Autotools/Libtool build;
- embedded SQLite build;
- process supervisor;
- dynamically resized process table;
- shared ring-buffer work queue;
- named work registration;
- `NO_OP` work handler;
- telemetry metric lists and Unix-socket snapshots;
- database API wrapper;
- unit tests;
- systemd installation assets;
- SemVer/release helpers.

Planned or partially implemented:

- administrative control socket;
- `/usr/bin/niuchaczctl` Bash client;
- local/SSH status and worker commands;
- worker and telemetry snapshots;
- dynamic worker scaling;
- proper `SIGHUP` reload behavior;
- complete packet-capture integration;
- JSON control API.

The remote-control design is documented separately in `docs/remote.md`.

## Contributing

Before submitting changes:

1. add or update unit tests;
2. run `make check`;
3. verify debug and optimized builds;
4. test systemd behavior in an isolated environment;
5. document new configuration fields and public APIs;
6. avoid introducing direct shell execution from daemon code;
7. keep process and queue lifecycle changes race-safe.

## License

Niuchacz is distributed under the GNU General Public License v3. See `LICENSE` for the complete text.
