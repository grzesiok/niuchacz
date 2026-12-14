# SIGHUP and Reload Semantics

- **Type:** Bug fix / feature
- **Status:** Not implemented
- **Priority:** High
- **Components:** `main.c`, systemd unit, configuration

## Problem

The systemd unit contains:

```ini
ExecReload=/bin/kill -HUP $MAINPID
```

The daemon does not currently implement a `SIGHUP` reload handler. `SIGHUP` therefore has no documented safe reload behavior and may use process default behavior.

## Requirements

Choose and implement one lifecycle policy:

1. safe in-process configuration reload;
2. reload as restart through systemd;
3. remove reload support entirely.

If in-process reload is implemented:

- reload only fields proven safe for runtime mutation;
- do not change ring-buffer or queue state unsafely;
- do not replace workers without synchronized teardown;
- reparse configuration atomically;
- retain the old configuration if parsing or validation fails;
- log each reload decision;
- expose reload status through control or journal output.

## Acceptance Criteria

- `systemctl reload niuchacz` performs a documented and tested operation;
- unsupported reload parameters are rejected safely;
- failed reload does not stop the service unexpectedly;
- `SIGHUP` never exits the process without a deliberate shutdown policy;
- unit and CLI reload behavior match;
- worker, queue, and ring-buffer reload safety is documented.

## Tests

- valid configuration reload;
- invalid configuration reload;
- reload of unsupported fields;
- worker limit reload if supported;
- ring-buffer reload if supported;
- reload under active queue traffic;
- reload under active workers;
- repeated reload;
- `SIGHUP` without configuration change.
