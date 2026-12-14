# Telemetry Snapshot JSON Hardening

- **Type:** Bug fix
- **Status:** Partially implemented
- **Priority:** High
- **Components:** telemetry exporter

## Problem

The telemetry exporter writes JSON through fixed buffers and uses JSON formatting for metric names and keys. It needs bounded output, complete JSON escaping, and predictable behavior for malformed or oversized metric names.

## Requirements

- escape metric list names and metric keys as JSON strings;
- reject or escape control characters;
- validate output size at every formatting step;
- never write beyond fixed buffers;
- guarantee a valid JSON snapshot when no metrics exist;
- avoid unbounded `snprintf()` chains;
- handle list iteration while metrics are added or removed;
- define behavior for snapshot truncation;
- verify the emitted JSON with `jq` or a test JSON parser.

## Acceptance Criteria

- list names and keys with quotes or backslashes produce valid JSON;
- no output buffer overflow is possible;
- snapshot remains valid JSON under concurrent updates;
- metrics added or removed during export do not corrupt iteration;
- empty telemetry produces a valid empty metrics array;
- oversized snapshot behavior is documented and tested;
- socket response is bounded.

## Tests

- empty snapshot;
- quote in list name;
- quote in metric key;
- newline/control character;
- backslash;
- maximum list count;
- maximum entry count;
- concurrent metric updates;
- concurrent list registration;
- concurrent list destruction;
- output exactly at buffer limit;
- output over buffer limit.
